[CmdletBinding()]
param(
	[Parameter(Mandatory)]
	[string] $EngineRoot,
	[ValidateSet('Listen', 'Dedicated')]
	[string[]] $Mode = @('Listen', 'Dedicated'),
	[ValidateSet('Generic', 'Iris', 'ReplicationGraph')]
	[string] $Backend = 'Generic',
	[switch] $Relevancy,
	[switch] $DormantIdle,
	[switch] $VersionedMotion,
	[ValidateRange(0, 1000)]
	[int] $PacketLagMs = 0,
	[ValidateRange(0, 1000)]
	[int] $PacketLagVarianceMs = 0,
	[ValidateRange(0, 25)]
	[int] $PacketLossPercent = 0,
	[ValidateRange(1, 600)]
	[int] $StageTimeoutSeconds = 75,
	[string] $OutputRoot = (Join-Path ([System.IO.Path]::GetTempPath()) 'APNet')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($Backend -ne 'Generic' -and ($DormantIdle -or $Relevancy)) {
	throw 'DormantIdle and the actor-level Relevancy fixture require the Generic backend.'
}
if ($PacketLagVarianceMs -gt 0 -and $PacketLagMs -eq 0) {
	throw 'PacketLagVarianceMs requires nonzero PacketLagMs.'
}

$PluginRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$Verifier = Join-Path $PluginRoot 'Tests/Scripts/Verify-ActorPool.ps1'
$Editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$Run = Join-Path ([System.IO.Path]::GetFullPath($OutputRoot)) ([guid]::NewGuid().ToString('N').Substring(0, 10))
$Prefix = [System.IO.Path]::GetFullPath($Run).TrimEnd([System.IO.Path]::DirectorySeparatorChar) +
	[System.IO.Path]::DirectorySeparatorChar
$null = New-Item -ItemType Directory -Path $Run

function Start-PoolPeer {
	param([string[]] $Arguments, [string] $Log)
	$Info = [System.Diagnostics.ProcessStartInfo]::new()
	$Info.FileName = $Editor
	$Info.UseShellExecute = $false
	$Info.CreateNoWindow = $true
	$Options = @($Project) + $Arguments + @('-Unattended', '-NoP4', '-NullRHI', '-NoSound', '-NoSplash',
		'-ExecCmds=t.MaxFPS 40', "-AbsLog=$Log", "-ActorPoolExpectedBackend=$Backend")
	if ($Backend -eq 'Iris') {
		$Options += @('-EnablePlugins=Iris', '-UseIrisReplication=1')
	}
	else {
		$Options += '-UseIrisReplication=0'
		if ($Backend -eq 'ReplicationGraph') {
			$Options += '-EnablePlugins=ReplicationGraph'
		}
	}
	if ($Relevancy) {
		$Options += '-ActorPoolTestRelevancy'
	}
	if ($DormantIdle) {
		$Options += '-ActorPoolTestDormant'
	}
	if ($VersionedMotion) {
		$Options += '-ActorPoolTestVersionedMotion'
	}
	if ($PacketLagMs -gt 0) {
		$Options += "-PktLag=$PacketLagMs"
	}
	if ($PacketLagVarianceMs -gt 0) {
		$Options += "-PktLagVariance=$PacketLagVarianceMs"
	}
	if ($PacketLossPercent -gt 0) {
		$Options += "-PktLoss=$PacketLossPercent"
	}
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
			if (Select-String -LiteralPath $Log -Pattern 'ActorPoolNetProcess FAIL:' -SimpleMatch -Quiet) {
				throw "Server fixture reported failure. See $Log"
			}
			if (Select-String -LiteralPath $Log -Pattern "ActorPoolNetProcess $Marker" -SimpleMatch -Quiet) {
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
	& $Verifier -EngineRoot $EngineRoot -Companion ActorPoolNet -OutputRoot $Run -SkipAutomation -KeepFixture
	$Children = @(Get-ChildItem -LiteralPath $Run -Directory)
	if ($Children.Count -ne 1) {
		throw "Expected one synthesized build directory under $Run"
	}
	$Project = Join-Path $Children[0].FullName 'ActorPoolHost/ActorPoolHost.uproject'
	if (-not (Test-Path -LiteralPath $Project -PathType Leaf)) {
		throw "Missing synthesized project $Project"
	}
	if ($Backend -ne 'Generic') {
		$Config = Join-Path (Split-Path -Parent $Project) 'Config'
		$null = New-Item -ItemType Directory -Path $Config -Force
		$Settings = if ($Backend -eq 'Iris') {
			@('', '[SystemSettings]', 'net.SubObjects.DefaultUseSubObjectReplicationList=1')
		}
		else {
			@('', '[/Script/OnlineSubsystemUtils.IpNetDriver]',
				'ReplicationDriverClassName=/Script/ReplicationGraph.BasicReplicationGraph')
		}
		$Settings | Add-Content -LiteralPath (Join-Path $Config 'DefaultEngine.ini') -Encoding ASCII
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
		$ClientUrl = "127.0.0.1:$Port"
		$Game = '/Engine/Maps/Entry?game=/Script/ActorPoolNetTests.ActorPoolNetworkTestGameMode'
		try {
			if ($ServerMode -eq 'Listen') {
				Start-PoolPeer -Arguments @("${Game}?listen", '-game', "-port=$Port") -Log $ServerLog
			}
			else {
				Start-PoolPeer -Arguments @($Game, '-server', "-port=$Port") -Log $ServerLog
			}
			Wait-PoolMarker -Marker READY -Log $ServerLog
			Start-PoolPeer -Arguments @($ClientUrl, '-game', '-ActorPoolPeer=Initial') -Log (Join-Path $Logs 'initial-client.log')
			Wait-PoolMarker -Marker REUSE_OBSERVED -Log $ServerLog
			Start-PoolPeer -Arguments @($ClientUrl, '-game', '-ActorPoolPeer=Late') -Log (Join-Path $Logs 'late-client.log')
			Wait-PoolMarker -Marker INACTIVE_READY -Log $ServerLog
			Start-PoolPeer -Arguments @($ClientUrl, '-game', '-ActorPoolPeer=Inactive') -Log (Join-Path $Logs 'inactive-client.log')
			Wait-PoolMarker -Marker PASS -Log $ServerLog
			$Checkpoints = @('INACTIVE_JOIN_OBSERVED', 'TRANSFER_OBSERVED', 'FREE_TRIM_REQUESTED',
				'FREE_REPLICA_TRIMMED', 'OWNER_DISCONNECTED', 'SERVER_ONLY_ABSENT', 'DRAIN_OBSERVED')
			if ($DormantIdle) {
				$Checkpoints += @('IMMEDIATE_WAKE_OBSERVED', 'DORMANT_OBSERVED', 'WAKE_OBSERVED')
			}
			if ($VersionedMotion) {
				$Checkpoints += @('MOTION_OBSERVED', 'STALE_MOTION_REJECTED')
			}
			foreach ($Checkpoint in $Checkpoints) {
				if (-not (Select-String -LiteralPath $ServerLog -Pattern "ActorPoolNetProcess $Checkpoint" -SimpleMatch -Quiet)) {
					throw "Required checkpoint $Checkpoint missing in $ServerLog"
				}
			}
			if ($Relevancy -and -not (Select-String -LiteralPath $ServerLog -Pattern 'ActorPoolNetProcess RELEVANCY_OBSERVED' -SimpleMatch -Quiet)) {
				throw "Relevancy checkpoint missing in $ServerLog"
			}
			if (-not (Select-String -LiteralPath $ServerLog -Pattern "ActorPoolNetProcess POOL_MODES $ServerMode LocalAccepted ServerOnlyAccepted\s*$" -Quiet)) {
				throw "Authoritative Local and ServerOnly admission was not verified in $ServerLog"
			}
			$ExpectedClientBackend = if ($Backend -eq 'ReplicationGraph') { 'Generic' } else { $Backend }
			$PeerLogs = @(
				@{ Path = $ServerLog; Marker = "ActorPoolNetProcess BACKEND Server $Backend" },
				@{ Path = (Join-Path $Logs 'initial-client.log'); Marker = "ActorPoolNetProcess BACKEND Client $ExpectedClientBackend" },
				@{ Path = (Join-Path $Logs 'late-client.log'); Marker = "ActorPoolNetProcess BACKEND Client $ExpectedClientBackend" },
				@{ Path = (Join-Path $Logs 'inactive-client.log'); Marker = "ActorPoolNetProcess BACKEND Client $ExpectedClientBackend" }
			)
			foreach ($PeerLog in $PeerLogs) {
				$LogPath = $PeerLog.Path
				if (-not (Select-String -LiteralPath $LogPath -Pattern ($PeerLog.Marker + '\s*$') -Quiet)) {
					throw "Actual backend identity was not verified in $LogPath"
				}
				if ($LogPath -ne $ServerLog -and -not (Select-String -LiteralPath $LogPath -Pattern 'ActorPoolNetProcess POOL_MODES Client LocalAccepted ServerOnlyRejected\s*$' -Quiet)) {
					throw "Remote Local admission and ServerOnly rejection were not verified in $LogPath"
				}
				if ($PacketLagMs -gt 0 -and -not (Select-String -LiteralPath $LogPath -Pattern "PktLag set to $PacketLagMs" -SimpleMatch -Quiet)) {
					throw "Packet lag configuration unverified in $LogPath"
				}
				if ($PacketLagVarianceMs -gt 0 -and -not (Select-String -LiteralPath $LogPath -Pattern "PktLagVariance set to $PacketLagVarianceMs\s*$" -Quiet)) {
					throw "Packet lag variance configuration unverified in $LogPath"
				}
				if ($PacketLossPercent -gt 0 -and -not (Select-String -LiteralPath $LogPath -Pattern "PktLoss set to $PacketLossPercent" -SimpleMatch -Quiet)) {
					throw "Packet loss configuration unverified in $LogPath"
				}
			}
			Write-Host "$ServerMode $Backend separate-process replication passed. Logs: $Logs"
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
		$HostPath = [System.IO.Path]::GetFullPath((Join-Path $Child.FullName 'ActorPoolHost'))
		if (-not $HostPath.StartsWith($Prefix, [StringComparison]::OrdinalIgnoreCase)) {
			throw "Unexpected synthesized host location $HostPath"
		}
		if (Test-Path -LiteralPath $HostPath -PathType Container) {
			Remove-Item -LiteralPath $HostPath -Recurse -Force
		}
	}
}
