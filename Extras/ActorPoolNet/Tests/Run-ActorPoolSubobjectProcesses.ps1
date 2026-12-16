[CmdletBinding()]
param(
	[Parameter(Mandatory)]
	[string] $EngineRoot,
	[ValidateSet('Listen', 'Dedicated')]
	[string[]] $Mode = @('Listen', 'Dedicated'),
	[ValidateRange(0, 1000)]
	[int] $PacketLagMs = 60,
	[ValidateRange(0, 25)]
	[int] $PacketLossPercent = 5,
	[ValidateRange(1, 600)]
	[int] $StageTimeoutSeconds = 75,
	[string] $OutputRoot = (Join-Path ([System.IO.Path]::GetTempPath()) 'APSubobject')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$PluginRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$Verifier = Join-Path $PluginRoot 'Tests/Scripts/Verify-ActorPool.ps1'
$Editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$Run = Join-Path ([System.IO.Path]::GetFullPath($OutputRoot)) ([guid]::NewGuid().ToString('N').Substring(0, 10))
$null = New-Item -ItemType Directory -Path $Run
$Run = (Resolve-Path -LiteralPath $Run).ProviderPath
$Prefix = $Run.TrimEnd([System.IO.Path]::DirectorySeparatorChar) + [System.IO.Path]::DirectorySeparatorChar

function Start-PoolPeer {
	param([string[]] $Arguments, [string] $Log)
	$Info = [System.Diagnostics.ProcessStartInfo]::new()
	$Info.FileName = $Editor
	$Info.UseShellExecute = $false
	$Info.CreateNoWindow = $true
	$Info.WorkingDirectory = Split-Path -Parent $Editor
	$Options = @($Project) + $Arguments + @('-Unattended', '-NoP4', '-NullRHI', '-NoSound', '-NoSplash',
		'-ExecCmds=t.MaxFPS 40', "-AbsLog=$Log", "-PktLag=$PacketLagMs", "-PktLoss=$PacketLossPercent")
	$Info.Arguments = ($Options | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$Peer = [System.Diagnostics.Process]::Start($Info)
	if ($null -eq $Peer) {
		throw "Process launch failed for $Log"
	}
	$Peers.Add($Peer)
}

function Wait-PoolMarker {
	param([string] $Marker, [string] $Log)
	$Deadline = [System.Diagnostics.Stopwatch]::StartNew()
	while ($Deadline.Elapsed.TotalSeconds -lt $StageTimeoutSeconds) {
		if (Test-Path -LiteralPath $Log -PathType Leaf) {
			if (Select-String -LiteralPath $Log -Pattern 'ActorPoolSubobjectProcess FAIL:' -SimpleMatch -Quiet) {
				throw "Server fixture reported failure. See $Log"
			}
			if (Select-String -LiteralPath $Log -Pattern "ActorPoolSubobjectProcess $Marker" -SimpleMatch -Quiet) {
				return
			}
		}
		foreach ($Peer in $Peers) {
			if ($Peer.HasExited) {
				throw "Peer $($Peer.Id) exited unexpectedly with code $($Peer.ExitCode). See $Log"
			}
		}
		Start-Sleep -Milliseconds 250
	}
	throw "Timed out waiting for $Marker. See $Log"
}

try {
	& $Verifier -EngineRoot $EngineRoot -Companion ActorPoolNet -OutputRoot $Run -SkipAutomation -KeepFixture -NoUnity
	$Children = @(Get-ChildItem -LiteralPath $Run -Directory)
	if ($Children.Count -ne 1) {
		throw "Expected one synthesized build directory under $Run"
	}
	$Project = Join-Path $Children[0].FullName 'ActorPoolHost/ActorPoolHost.uproject'
	if (-not (Test-Path -LiteralPath $Project -PathType Leaf)) {
		throw "Missing synthesized project $Project"
	}

	foreach ($ServerMode in ($Mode | Select-Object -Unique)) {
		$PortProbe = [System.Net.Sockets.UdpClient]::new(0)
		try {
			$Port = $PortProbe.Client.LocalEndPoint.Port
		}
		finally {
			$PortProbe.Dispose()
		}

		$Peers = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()
		$Logs = Join-Path $Run $ServerMode
		$null = New-Item -ItemType Directory -Path $Logs
		$ServerLog = Join-Path $Logs 'server.log'
		$InitialLog = Join-Path $Logs 'initial-client.log'
		$LateLog = Join-Path $Logs 'late-client.log'
		$ClientUrl = "127.0.0.1:$Port"
		$Game = '/Engine/Maps/Entry?game=/Script/ActorPoolNetTests.ActorPoolSubobjectProcessGameMode'
		try {
			if ($ServerMode -eq 'Listen') {
				Start-PoolPeer -Arguments @("${Game}?listen", '-game', "-port=$Port") -Log $ServerLog
			}
			else {
				Start-PoolPeer -Arguments @($Game, '-server', "-port=$Port") -Log $ServerLog
			}
			Wait-PoolMarker -Marker READY -Log $ServerLog
			Start-PoolPeer -Arguments @($ClientUrl, '-game') -Log $InitialLog
			Wait-PoolMarker -Marker REUSE_OBSERVED -Log $ServerLog
			Start-PoolPeer -Arguments @($ClientUrl, '-game') -Log $LateLog
			Wait-PoolMarker -Marker PASS -Log $ServerLog
			foreach ($Marker in @('PARENT_FIRST_GATE', 'LATE_JOIN_MATCH')) {
				if (-not (Select-String -LiteralPath $ServerLog -Pattern "ActorPoolSubobjectProcess $Marker" -SimpleMatch -Quiet)) {
					throw "Required checkpoint $Marker missing in $ServerLog"
				}
			}
			foreach ($Log in @($ServerLog, $InitialLog, $LateLog)) {
				if ($PacketLagMs -gt 0 -and -not (Select-String -LiteralPath $Log -Pattern "PktLag set to $PacketLagMs" -SimpleMatch -Quiet)) {
					throw "Packet lag configuration unverified in $Log"
				}
				if ($PacketLossPercent -gt 0 -and -not (Select-String -LiteralPath $Log -Pattern "PktLoss set to $PacketLossPercent" -SimpleMatch -Quiet)) {
					throw "Packet loss configuration unverified in $Log"
				}
			}
			Write-Host "$ServerMode registered-subobject replication passed. Logs: $Logs"
		}
		finally {
			foreach ($Peer in $Peers) {
				try {
					if (-not $Peer.HasExited) {
						$Peer.Kill()
						$Peer.WaitForExit()
					}
				}
				finally {
					$Peer.Dispose()
				}
			}
		}
	}
}
finally {
	foreach ($Child in (Get-ChildItem -LiteralPath $Run -Directory)) {
		$HostPath = Join-Path $Child.FullName 'ActorPoolHost'
		if (Test-Path -LiteralPath $HostPath -PathType Container) {
			$Resolved = (Resolve-Path -LiteralPath $HostPath).ProviderPath
			if (-not $Resolved.StartsWith($Prefix, [StringComparison]::OrdinalIgnoreCase) -or
					((Get-Item -LiteralPath $Resolved).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
					($Child.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
				throw "Unexpected synthesized host location $Resolved"
			}
			Remove-Item -LiteralPath $Resolved -Recurse -Force
		}
	}
}
