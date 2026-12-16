[CmdletBinding()]
param(
	[Parameter(Mandatory)]
	[string] $EngineRoot,
	[string] $OutputRoot = (Join-Path ([System.IO.Path]::GetTempPath()) 'APL'),
	[string] $Csv,
	[string] $GritPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$BaselineCommit = 'f74efd1fcde7d982ae86de53cb996dc5e71743d3'
$PluginRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$Verifier = Join-Path $PluginRoot 'Tests/Scripts/Verify-ActorPool.ps1'
$Run = Join-Path ([System.IO.Path]::GetFullPath($OutputRoot)) ([guid]::NewGuid().ToString('N').Substring(0, 10))
$Worktree = Join-Path $Run 'baseline'
$PluginStage = Join-Path $Run 'plugin'
$Results = Join-Path $Run 'logs'
$Grit = if ($GritPath) { (Resolve-Path -LiteralPath $GritPath).ProviderPath } else { (Get-Command grit -CommandType Application).Source }
$null = New-Item -ItemType Directory -Path $Run
$null = New-Item -ItemType Directory -Path $PluginStage
$AddedWorktree = $false
if (-not $Csv) {
	$Csv = Join-Path $Run 'LegacyActorLifecycle.csv'
}
$Csv = [System.IO.Path]::GetFullPath($Csv)

function Invoke-BaselineGrit {
	param([string[]] $Arguments)
	$Info = [System.Diagnostics.ProcessStartInfo]::new()
	$Info.FileName = $Grit
	$Info.WorkingDirectory = $PluginRoot
	$Info.UseShellExecute = $false
	$Info.CreateNoWindow = $true
	$Info.RedirectStandardOutput = $true
	$Info.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$Process = [System.Diagnostics.Process]::Start($Info)
	try {
		$Output = $Process.StandardOutput.ReadToEnd()
		$Process.WaitForExit()
		if ($Process.ExitCode -ne 0) {
			throw "grit $($Arguments -join ' ') exited with code $($Process.ExitCode): $Output"
		}
		return $Output
	}
	finally {
		$Process.Dispose()
	}
}

Write-Host "Baseline output: $Run"
try {
	$Checkout = Invoke-BaselineGrit -Arguments @('worktree', 'add', '--json', '--detach', $Worktree, $BaselineCommit)
	$AddedWorktree = $true
	if (($Checkout | ConvertFrom-Json).head -ne $BaselineCommit) {
		throw "Baseline checkout did not resolve to $BaselineCommit"
	}

	foreach ($Component in @('ActorPool.uplugin', 'Source', 'Config', 'Content', 'Resources', 'LICENSE')) {
		$InputPath = Join-Path $Worktree $Component
		if (Test-Path -LiteralPath $InputPath) {
			Copy-Item -LiteralPath $InputPath -Destination $PluginStage -Recurse
		}
	}
	Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Source/ActorPoolLegacyBench') -Destination (Join-Path $PluginStage 'Source') -Recurse
	$DescriptorPath = Join-Path $PluginStage 'ActorPool.uplugin'
	$Descriptor = Get-Content -LiteralPath $DescriptorPath -Raw | ConvertFrom-Json
	$Descriptor.Modules = @($Descriptor.Modules) + [PSCustomObject]@{
		Name = 'ActorPoolLegacyBench'
		Type = 'UncookedOnly'
		LoadingPhase = 'Default'
	}
	$Descriptor | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $DescriptorPath -Encoding ASCII

	& $Verifier -EngineRoot $EngineRoot -PluginSource $PluginStage -OutputRoot $Results -Filter PerfPooling.LegacyActorLifecycle
	$Children = @(Get-ChildItem -LiteralPath $Results -Directory)
	if ($Children.Count -ne 1) {
		throw "Expected one headless benchmark report directory under $Results"
	}
	$ReportPath = Join-Path $Children[0].FullName 'automation/index.json'
	$Report = Get-Content -LiteralPath $ReportPath -Raw | ConvertFrom-Json
	$Tests = @($Report.tests | Where-Object { $_.fullTestPath -eq 'PerfPooling.LegacyActorLifecycle' -and $_.state -eq 'Success' })
	if ($Tests.Count -ne 1) {
		throw "Legacy actor lifecycle benchmark did not complete successfully. See $ReportPath"
	}

	$Rows = @($Tests[0].entries | ForEach-Object {
		if ($_.event.message -match 'ActorPoolBenchmarkSample,(legacy_[a-z_]+),(\d+),(\d+),(\d+\.\d+)') {
			'{0},{1},{2},{3}' -f $Matches[1], $Matches[2], $Matches[3], $Matches[4]
		}
	})
	foreach ($Expected in @(
			@{ Mode = 'legacy_native_spawn_destroy'; Count = 128; Operations = 64 },
			@{ Mode = 'legacy_warm_acquire_release'; Count = 128; Operations = 64 },
			@{ Mode = 'legacy_cold_prewarm'; Count = 8; Operations = 32 }
		)) {
		$ModeRows = @($Rows | Where-Object { $_.StartsWith($Expected.Mode + ',', [StringComparison]::Ordinal) })
		if ($ModeRows.Count -ne $Expected.Count) {
			throw "Unexpected sample count for $($Expected.Mode) in $ReportPath"
		}
		for ($Index = 0; $Index -lt $ModeRows.Count; ++$Index) {
			if (-not $ModeRows[$Index].StartsWith("$($Expected.Mode),$Index,$($Expected.Operations),", [StringComparison]::Ordinal)) {
				throw "Unexpected sample sequence for $($Expected.Mode) in $ReportPath"
			}
		}
	}
	@('mode,sample,operations,microseconds_per_operation') + $Rows |
		Set-Content -LiteralPath $Csv -Encoding ASCII
	Write-Host "Legacy lifecycle samples: $Csv"
}
finally {
	try {
		if ($AddedWorktree) {
			$null = Invoke-BaselineGrit -Arguments @('worktree', 'remove', '--json', $Worktree)
		}
	}
	finally {
		if (Test-Path -LiteralPath $PluginStage -PathType Container) {
			$ResolvedStage = (Resolve-Path -LiteralPath $PluginStage).ProviderPath
			$RunPrefix = [System.IO.Path]::GetFullPath($Run).TrimEnd([System.IO.Path]::DirectorySeparatorChar) +
				[System.IO.Path]::DirectorySeparatorChar
			if (-not $ResolvedStage.StartsWith($RunPrefix, [StringComparison]::OrdinalIgnoreCase)) {
				throw "Unexpected legacy staging location $ResolvedStage"
			}
			Remove-Item -LiteralPath $ResolvedStage -Recurse -Force
		}
	}
}
