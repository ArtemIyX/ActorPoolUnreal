[CmdletBinding()]
param(
	[Parameter(Mandatory)]
	[string] $EngineRoot,
	[Parameter(Mandatory)]
	[string] $Project,
	[ValidateRange(1, 12)]
	[int] $Repetitions = 3,
	[ValidateRange(1024, 65000)]
	[int] $BasePort = 19215,
	[ValidateRange(10, 300)]
	[int] $TimeoutSeconds = 60,
	[string] $OutputRoot = (Join-Path ([System.IO.Path]::GetTempPath()) 'ActorPoolNetCost')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Project = (Resolve-Path -LiteralPath $Project).ProviderPath
$Editor = (Resolve-Path -LiteralPath (Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe')).ProviderPath
$Run = Join-Path ([System.IO.Path]::GetFullPath($OutputRoot)) ([guid]::NewGuid().ToString('N').Substring(0, 10))
$null = New-Item -ItemType Directory -Path $Run
Write-Host "Network cost results: $Run"

function Start-CostPeer {
	param([string[]] $Options, [string] $Log)
	$Info = [System.Diagnostics.ProcessStartInfo]::new()
	$Info.FileName = $Editor
	$Info.UseShellExecute = $false
	$Info.CreateNoWindow = $true
	$Arguments = @($Project) + $Options + @('-Unattended', '-NoP4', '-NullRHI', '-NoSound', '-NoSplash',
		'-notraceserver', '-UseIrisReplication=0', '-ExecCmds=t.MaxFPS 40', "-AbsLog=$Log")
	$Info.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$Peer = [System.Diagnostics.Process]::Start($Info)
	if ($null -eq $Peer) {
		throw "Process launch failed for $Log"
	}
	return $Peer
}

function Stop-CostPeer {
	param([System.Diagnostics.Process] $Peer)
	if ($null -ne $Peer) {
		if (!$Peer.HasExited) {
			$Peer.Kill()
			$Peer.WaitForExit()
		}
		$Peer.Dispose()
	}
}

function Wait-CostServer {
	param([System.Diagnostics.Process] $Server, [string] $Log)
	$Wait = [System.Diagnostics.Stopwatch]::StartNew()
	while ($Wait.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
		if ($Server.HasExited) {
			throw "Server exited before ready with code $($Server.ExitCode). See $Log"
		}
		if ((Test-Path -LiteralPath $Log -PathType Leaf) -and
			(Select-String -LiteralPath $Log -Pattern 'ActorPool network cost ready' -SimpleMatch -Quiet)) {
			return
		}
		Start-Sleep -Milliseconds 250
	}
	throw "Server readiness timed out. See $Log"
}

$Modes = @('native', 'pooled', 'server-only')
$Summaries = [System.Collections.Generic.List[object]]::new()
for ($Repetition = 0; $Repetition -lt $Repetitions; $Repetition++) {
	for ($Order = 0; $Order -lt $Modes.Count; $Order++) {
		$Mode = $Modes[($Order + $Repetition) % $Modes.Count]
		$Port = $BasePort + $Repetition * $Modes.Count + $Order
		$Case = Join-Path $Run "$Repetition-$Mode"
		$null = New-Item -ItemType Directory -Path $Case
		$ServerLog = Join-Path $Case 'server.log'
		$ClientLog = Join-Path $Case 'client.log'
		$Report = Join-Path $Case 'cost.csv'
		$Server = $null
		$Client = $null
		try {
			$Server = Start-CostPeer -Log $ServerLog -Options @(
				'/Engine/Maps/Entry?game=/Script/ActorPoolNetTests.ActorPoolNetCostGameMode',
				'-server', '-MULTIHOME=127.0.0.1', "-Port=$Port", "-ActorPoolNetCostMode=$Mode", "-ActorPoolNetCostOut=$Report")
			Wait-CostServer $Server $ServerLog
			$Client = Start-CostPeer -Log $ClientLog -Options @("127.0.0.1:${Port}", '-game')
			if (!$Server.WaitForExit(1000 * $TimeoutSeconds)) {
				throw "Server run timed out. See $ServerLog"
			}
			if ($Server.ExitCode -ne 0 -or !(Test-Path -LiteralPath $Report -PathType Leaf)) {
				throw "Server run failed with code $($Server.ExitCode). See $ServerLog"
			}
			$Summary = @(Import-Csv -LiteralPath $Report)
			$Steps = @(Import-Csv -LiteralPath (Join-Path $Case 'cost.steps.csv'))
			if ($Summary.Count -ne 1 -or $Summary[0].mode -ne $Mode -or $Summary[0].confirmed_steps -ne '32' -or $Steps.Count -ne 32) {
				throw "Incomplete network cost report. See $Report"
			}
			$Row = [ordered]@{ repetition = $Repetition; order = $Order }
			foreach ($Property in $Summary[0].PSObject.Properties) {
				$Row[$Property.Name] = $Property.Value
			}
			$Summaries.Add([pscustomobject]$Row)
		}
		finally {
			Stop-CostPeer $Client
			Stop-CostPeer $Server
		}
	}
	$Summaries | Export-Csv -LiteralPath (Join-Path $Run 'summary.csv') -NoTypeInformation
}
