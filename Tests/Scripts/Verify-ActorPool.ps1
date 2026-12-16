[CmdletBinding()]
param(
	[Parameter(Mandatory)]
	[string] $EngineRoot,

	[string] $Project,
	[string] $EditorTarget,
	[string] $PluginSource,
	[ValidatePattern('^[A-Za-z0-9_]+$')]
	[string[]] $Companion = @(),
	[ValidateRange(1, 3600)]
	[int] $EditorTimeoutSeconds = 600,
	[ValidateRange(1, 3600)]
	[int] $StressSeconds = 3,
	[ValidatePattern('^[A-Za-z0-9._]+$')]
	[string] $Filter = 'ActorPool',

	[string] $OutputRoot = (Join-Path ([System.IO.Path]::GetTempPath()) 'ActorPoolVerification'),
	[switch] $Package,
	[switch] $VerifyExamples,
	[switch] $VerifyWorldTransitions,
	[ValidateRange(0, 1000)]
	[int] $TravelSoakCycles = 0,
	[ValidateRange(0, 7200)]
	[int] $TravelSoakSeconds = 0,
	[switch] $VerifyShippingHandles,
	[switch] $NoUnity,
	[switch] $SkipAutomation,
	[switch] $KeepFixture
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$VerifyTravelSoak = $TravelSoakCycles -gt 0 -or $TravelSoakSeconds -gt 0
$VerifyWorldTransitions = $VerifyWorldTransitions -or $VerifyTravelSoak
if (($VerifyExamples -or $VerifyWorldTransitions -or $VerifyShippingHandles) -and (-not $Package -or $Project)) {
	throw 'Packaged runtime probes require the isolated temporary host.'
}

$PluginRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $PluginSource) {
	$PluginSource = $PluginRoot
}
$PluginSource = (Resolve-Path -LiteralPath $PluginSource).Path
$Build = Join-Path $EngineRoot 'Engine/Build/BatchFiles/Build.bat'
$Editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$AutomationTool = Join-Path $EngineRoot 'Engine/Build/BatchFiles/RunUAT.bat'

foreach ($Tool in @($Build, $Editor)) {
	if (-not (Test-Path -LiteralPath $Tool -PathType Leaf)) {
		throw "Missing Unreal Engine tool $Tool"
	}
}

function Invoke-Unreal {
	param([string] $Executable, [string[]] $Arguments)

	Write-Host "Running $Executable $($Arguments -join ' ')"
	$StartInfo = [System.Diagnostics.ProcessStartInfo]::new()
	$SystemDirectory = [System.Environment]::SystemDirectory
	$StartInfo.FileName = Join-Path $SystemDirectory 'cmd.exe'
	$StartInfo.UseShellExecute = $false
	$StartInfo.CreateNoWindow = $true
	if (-not $StartInfo.EnvironmentVariables['ComSpec']) {
		$StartInfo.EnvironmentVariables['ComSpec'] = $StartInfo.FileName
	}
	if (-not $StartInfo.EnvironmentVariables['SystemRoot']) {
		$StartInfo.EnvironmentVariables['SystemRoot'] = Split-Path -Parent $SystemDirectory
	}
	$StartInfo.EnvironmentVariables['Path'] = $SystemDirectory + ';' + $StartInfo.EnvironmentVariables['Path']
	$QuotedArguments = ($Arguments | ForEach-Object { '"' + ($_ -replace '(\\*)"', '$1$1\"') + '"' }) -join ' '
	$StartInfo.Arguments = '/d /v:off /s /c ""' + $Executable + '" ' + $QuotedArguments + '"'
	$Process = [System.Diagnostics.Process]::Start($StartInfo)
	try {
		$Process.WaitForExit()
		if ($Process.ExitCode -ne 0) {
			throw "$Executable exited with code $($Process.ExitCode)"
		}
	}
	finally {
		$Process.Dispose()
	}
}

function Invoke-HeadlessUnreal {
	param([string] $Executable, [string[]] $Arguments, [string] $Log, [int] $TimeoutSeconds = $EditorTimeoutSeconds)

	Write-Host "Running $Executable $($Arguments -join ' ')"
	$StartInfo = [System.Diagnostics.ProcessStartInfo]::new()
	$StartInfo.FileName = $Executable
	$StartInfo.WorkingDirectory = Split-Path -Parent $Executable
	$StartInfo.UseShellExecute = $false
	$StartInfo.CreateNoWindow = $true
	$StartInfo.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
	$Process = [System.Diagnostics.Process]::Start($StartInfo)
	try {
		if (-not $Process.WaitForExit($TimeoutSeconds * 1000)) {
			$Process.Kill()
			$Process.WaitForExit()
			throw "$Executable exceeded $TimeoutSeconds seconds. Log: $Log"
		}
		if ($Process.ExitCode -ne 0) {
			throw "$Executable exited with code $($Process.ExitCode). Log: $Log"
		}
	}
	finally {
		$Process.Dispose()
	}
}

function Get-CookedModuleExclusions {
	param([string[]] $DescriptorPaths)

	foreach ($DescriptorPath in $DescriptorPaths) {
		$Plugin = Get-Content -LiteralPath $DescriptorPath -Raw | ConvertFrom-Json
		$Modules = $Plugin.PSObject.Properties['Modules']
		if ($null -eq $Modules) {
			continue
		}
		foreach ($Module in $Modules.Value) {
			if ($Module.Type -in @('Editor', 'EditorNoCommandlet', 'EditorAndProgram', 'UncookedOnly')) {
				[PSCustomObject]@{ Name = $Module.Name; Type = $Module.Type; Descriptor = $DescriptorPath }
			}
		}
	}
}

function Find-ModuleBinary {
	param([string] $Path, [string[]] $Modules, [switch] $LinkerInput)

	$Extension = [System.IO.Path]::GetExtension($Path)
	if ($Extension -notin @('.dll', '.exe', '.obj', '.res', '.lib', '.pdb', '.exp')) {
		return
	}
	$Stem = [System.IO.Path]::GetFileNameWithoutExtension($Path)
	$Parent = [System.IO.Path]::GetFileName([System.IO.Path]::GetDirectoryName($Path))
	foreach ($Module in $Modules) {
		$Token = '(?:^|[.-])' + [regex]::Escape($Module) + '(?:$|[.-])'
		if ($Stem -match $Token -or ($LinkerInput -and $Parent -eq $Module)) {
			return $Module
		}
	}
}

function Confirm-CookedModuleExclusion {
	param([string] $FixtureRoot, [string] $Archive, [string] $Configuration,
		[PSCustomObject[]] $ExcludedModules, [string] $EvidenceRoot)

	$ExcludedNames = @($ExcludedModules | ForEach-Object Name | Sort-Object -Unique)

	$ReceiptCandidates = @(Get-ChildItem -LiteralPath (Join-Path $FixtureRoot 'Binaries/Win64') -File -Filter '*.target' | ForEach-Object {
			$Candidate = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json
			if ($Candidate.TargetType -eq 'Game' -and $Candidate.TargetName -eq 'ActorPoolHost' -and
				$Candidate.Platform -eq 'Win64' -and $Candidate.Configuration -eq $Configuration) {
				[PSCustomObject]@{ File = $_; Data = $Candidate }
			}
		})
	if ($ReceiptCandidates.Count -ne 1) {
		throw "Expected one ActorPoolHost Win64 $Configuration game receipt, found $($ReceiptCandidates.Count)."
	}

	$Receipt = $ReceiptCandidates[0]
	$Artifacts = @($Receipt.Data.BuildProducts)
	$RuntimeDependencies = $Receipt.Data.PSObject.Properties['RuntimeDependencies']
	if ($null -ne $RuntimeDependencies) {
		$Artifacts += @($RuntimeDependencies.Value)
	}
	foreach ($Artifact in $Artifacts) {
		if ($null -eq $Artifact) {
			continue
		}
		$Module = Find-ModuleBinary -Path $Artifact.Path -Modules $ExcludedNames
		if ($Module) {
			throw "Excluded module '$Module' has a binary artifact '$($Artifact.Path)' in the Win64 $Configuration game receipt $($Receipt.File.FullName)."
		}
	}

	$GameProducts = @($Receipt.Data.BuildProducts | Where-Object { $_.Type -eq 'Executable' -and $_.Path -like '*.exe' })
	if ($GameProducts.Count -ne 1) {
		throw "Expected one executable build product for Win64 $Configuration in $($Receipt.File.FullName)."
	}
	$ResponseName = [System.IO.Path]::GetFileName($GameProducts[0].Path) + '.rsp'
	$Intermediate = Join-Path $FixtureRoot 'Intermediate/Build/Win64'
	$Responses = @(Get-ChildItem -LiteralPath $Intermediate -Recurse -File -Filter $ResponseName)
	if ($Responses.Count -ne 1) {
		throw "Expected one Win64 $Configuration game linker response '$ResponseName' under $Intermediate, found $($Responses.Count)."
	}
	$Response = $Responses[0]
	$IncludesCore = $false
	foreach ($Line in (Get-Content -LiteralPath $Response.FullName)) {
		$InputPath = $Line.Trim()
		if ($InputPath -match '^/(?:WHOLEARCHIVE|DEFAULTLIB):(.+)$') {
			$InputPath = $Matches[1]
		}
		elseif ($InputPath -match '^[-/@]') {
			continue
		}
		$InputPath = $InputPath.Trim('"')
		$Module = Find-ModuleBinary -Path $InputPath -Modules $ExcludedNames -LinkerInput
		if ($Module) {
			throw "Excluded module '$Module' was linked into the Win64 $Configuration game via '$InputPath' in $($Response.FullName)."
		}
		if (Find-ModuleBinary -Path $InputPath -Modules @('ActorPool') -LinkerInput) {
			$IncludesCore = $true
		}
	}
	if (-not $IncludesCore) {
		throw "The Win64 $Configuration linker response $($Response.FullName) did not expose a linked ActorPool runtime input."
	}

	foreach ($File in (Get-ChildItem -LiteralPath $Archive -Recurse -File)) {
		$Module = Find-ModuleBinary -Path $File.Name -Modules $ExcludedNames
		if ($Module) {
			throw "Excluded module '$Module' has a binary artifact in the Win64 $Configuration archive at $($File.FullName)."
		}
	}

	$Evidence = Join-Path $EvidenceRoot "receipts-$Configuration"
	$null = New-Item -ItemType Directory -Path $Evidence
	Copy-Item -LiteralPath $Receipt.File.FullName, $Response.FullName -Destination $Evidence
	Write-Host "Win64 $Configuration excludes $($ExcludedNames -join ', ') from the game receipt, game linker inputs, and staged binaries. Receipt and linker response: $Evidence"
}

$Run = Join-Path ([System.IO.Path]::GetFullPath($OutputRoot)) ([guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $Run
Write-Host "Verification output: $Run"

$Fixture = $null
try {
	if ($Project) {
		if ($Package -or $Companion.Count -gt 0) {
			throw 'Packaging and companion staging require the isolated ActorPoolHost fixture.'
		}
		$Project = (Resolve-Path -LiteralPath $Project).Path
		if (-not $EditorTarget) {
			$EditorTarget = [System.IO.Path]::GetFileNameWithoutExtension($Project) + 'Editor'
		}
	}
	else {
		$Fixture = Join-Path $Run 'ActorPoolHost'
		$null = New-Item -ItemType Directory -Path (Join-Path $Fixture 'Source/ActorPoolHost')
		@'
{
	"FileVersion": 3,
	"EngineAssociation": "5.7",
	"Modules": [
		{
			"Name": "ActorPoolHost",
			"Type": "Runtime",
			"LoadingPhase": "Default"
		}
	],
	"Plugins": [
		{
			"Name": "ActorPool",
			"Enabled": true
		}
	]
}
'@ | Set-Content -LiteralPath (Join-Path $Fixture 'ActorPoolHost.uproject') -Encoding ASCII

		@'
using UnrealBuildTool;

public class ActorPoolHostTarget : TargetRules
{
	public ActorPoolHostTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V6;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_7;
		ExtraModuleNames.Add("ActorPoolHost");
	}
}
'@ | Set-Content -LiteralPath (Join-Path $Fixture 'Source/ActorPoolHost.Target.cs') -Encoding ASCII

		@'
using UnrealBuildTool;

public class ActorPoolHost : ModuleRules
{
	public ActorPoolHost(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.Add("Core");
	}
}
'@ | Set-Content -LiteralPath (Join-Path $Fixture 'Source/ActorPoolHost/ActorPoolHost.Build.cs') -Encoding ASCII

		@'
#include "Modules/ModuleManager.h"

IMPLEMENT_PRIMARY_GAME_MODULE(FDefaultGameModuleImpl, ActorPoolHost, "ActorPoolHost")
'@ | Set-Content -LiteralPath (Join-Path $Fixture 'Source/ActorPoolHost/ActorPoolHost.cpp') -Encoding ASCII

		@'
using UnrealBuildTool;

public class ActorPoolHostEditorTarget : TargetRules
{
	public ActorPoolHostEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V6;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_7;
		ExtraModuleNames.Add("ActorPoolHost");
	}
}
'@ | Set-Content -LiteralPath (Join-Path $Fixture 'Source/ActorPoolHostEditor.Target.cs') -Encoding ASCII
		$InstalledPlugin = Join-Path $Fixture 'Plugins/ActorPool'
		$null = New-Item -ItemType Directory -Path $InstalledPlugin
		foreach ($Component in @('ActorPool.uplugin', 'Source', 'Config', 'Content', 'Resources', 'LICENSE')) {
			$Source = Join-Path $PluginSource $Component
			if (Test-Path -LiteralPath $Source) {
				Copy-Item -LiteralPath $Source -Destination $InstalledPlugin -Recurse
			}
		}
		$FixtureModule = Join-Path $Fixture 'Source/ActorPoolHost'
		if ($VerifyExamples) {
			foreach ($Asset in @('BP_PooledTrigger', 'DA_PooledTrigger_Local', 'DA_PooledTrigger_ServerOnly')) {
				if (-not (Test-Path -LiteralPath (Join-Path $InstalledPlugin "Content/Examples/$Asset.uasset") -PathType Leaf)) {
					throw "Missing ActorPool sample package $Asset.uasset"
				}
			}
			Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Fixtures/ActorPoolExampleProbe.cpp.in') -Destination (Join-Path $FixtureModule 'ActorPoolExampleProbe.cpp')
		}
		if ($VerifyWorldTransitions) {
			foreach ($SourceFile in @('ActorPoolTransitionGameMode.h', 'ActorPoolTransitionGameMode.cpp')) {
				Copy-Item -LiteralPath (Join-Path $PSScriptRoot "Fixtures/$SourceFile.in") -Destination (Join-Path $FixtureModule $SourceFile)
			}
		}
		if ($VerifyShippingHandles) {
			foreach ($SourceFile in @('ActorPoolShippingHandleGameMode.h', 'ActorPoolShippingHandleGameMode.cpp')) {
				Copy-Item -LiteralPath (Join-Path $PSScriptRoot "Fixtures/$SourceFile.in") -Destination (Join-Path $FixtureModule $SourceFile)
			}
			$FixtureConfig = Join-Path $Fixture 'Config'
			$null = New-Item -ItemType Directory -Path $FixtureConfig
			@'
[/Script/EngineSettings.GameMapsSettings]
GameDefaultMap=/Engine/Maps/Entry
GlobalDefaultGameMode=/Script/ActorPoolHost.ActorPoolShippingHandleGameMode
'@ | Set-Content -LiteralPath (Join-Path $FixtureConfig 'DefaultEngine.ini') -Encoding ASCII
		}
		if ($VerifyExamples -or $VerifyWorldTransitions -or $VerifyShippingHandles) {
			$BuildRulesPath = Join-Path $FixtureModule 'ActorPoolHost.Build.cs'
			$BuildRules = Get-Content -LiteralPath $BuildRulesPath -Raw
			$BuildRules = $BuildRules.Replace('PrivateDependencyModuleNames.Add("Core");',
				'PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "ActorPool" });')
			Set-Content -LiteralPath $BuildRulesPath -Value $BuildRules -Encoding ASCII
		}
		$Project = Join-Path $Fixture 'ActorPoolHost.uproject'
		$EditorTarget = 'ActorPoolHostEditor'
		if ($Companion.Count -gt 0 -or $VerifyWorldTransitions) {
			$Descriptor = Get-Content -LiteralPath $Project -Raw | ConvertFrom-Json
			if ($VerifyWorldTransitions) {
				$Descriptor.Plugins += [ordered]@{ Name = 'PythonScriptPlugin'; Enabled = $true }
			}
			foreach ($Name in ($Companion | Select-Object -Unique)) {
				$CompanionRoot = Join-Path $PluginSource "Extras/$Name"
				$CompanionDescriptor = Join-Path $CompanionRoot "$Name.uplugin"
				if (-not (Test-Path -LiteralPath $CompanionDescriptor -PathType Leaf)) {
					throw "Missing companion descriptor $CompanionDescriptor"
				}
				$InstalledCompanion = Join-Path $Fixture "Plugins/$Name"
				$null = New-Item -ItemType Directory -Path $InstalledCompanion
				foreach ($Component in @("$Name.uplugin", 'Source', 'Config', 'Content', 'Resources', 'LICENSE')) {
					$Source = Join-Path $CompanionRoot $Component
					if (Test-Path -LiteralPath $Source) {
						Copy-Item -LiteralPath $Source -Destination $InstalledCompanion -Recurse
					}
				}
				$Descriptor.Plugins += [ordered]@{ Name = $Name; Enabled = $true }
			}
			$DescriptorJson = $Descriptor | ConvertTo-Json -Depth 10
			$IndentWidth = [regex]::Match($DescriptorJson, '(?m)^ +(?=")').Length
			if ($IndentWidth -gt 0) {
				$DescriptorJson = [regex]::Replace($DescriptorJson, '(?m)^ +', {
					param($Indent)
					return ("`t" * [int]($Indent.Length / $IndentWidth))
				})
			}
			[System.IO.File]::WriteAllText($Project, $DescriptorJson + [Environment]::NewLine)
		}
	}

	$BuildOptions = @('-Unattended', '-NoHotReloadFromIDE', '-WaitMutex')
	if ($NoUnity) {
		$BuildOptions += '-DisableUnity'
	}
	$BuildLog = Join-Path $Run 'build.log'
	Invoke-Unreal $Build (@($EditorTarget, 'Win64', 'Development', "-Project=$Project", "-Log=$BuildLog") + $BuildOptions)

	if ($VerifyWorldTransitions -or -not $SkipAutomation) {
		$TargetInfo = Join-Path (Split-Path -Parent $Project) 'Intermediate/TargetInfo.json'
		$TargetInfoLog = Join-Path $Run 'query-targets.log'
		Invoke-Unreal $Build @('-Mode=QueryTargets', "-Project=$Project", "-Output=$TargetInfo",
			'-IncludeAllTargets', '-DontIncludeParentAssembly', '-WaitMutex', "-Log=$TargetInfoLog")
	}
	if ($VerifyWorldTransitions) {
		$MapGenerator = Join-Path $PSScriptRoot 'Fixtures/Create-ActorPoolTransitionMaps.py'
		$MapGenerationLog = Join-Path $Run 'transition-map-generation.log'
		Invoke-HeadlessUnreal $Editor @($Project, '-Unattended', '-NoP4', '-NullRHI', '-NoSound', '-NoSplash',
			'-run=pythonscript', "-script=$MapGenerator", "-AbsLog=$MapGenerationLog") $MapGenerationLog
		foreach ($Map in @('APTravelOrigin', 'APTravelDestination', 'APTravelSublevel')) {
			if (-not (Test-Path -LiteralPath (Join-Path $Fixture "Content/$Map.umap") -PathType Leaf)) {
				throw "Missing generated fixture map $Map.umap. Log: $MapGenerationLog"
			}
		}
	}
	if ($SkipAutomation -and -not $Package) {
		return
	}

	if (-not $SkipAutomation) {
		$ReportDirectory = Join-Path $Run 'automation'
		$EditorLog = Join-Path $Run 'editor.log'
		$EditorArguments = @($Project, '-Unattended', '-NoP4', '-NullRHI', '-NoSound', '-NoSplash',
			"-ExecCmds=Automation RunTests $Filter", '-TestExit=Automation Test Queue Empty',
			"-ReportExportPath=$ReportDirectory", "-AbsLog=$EditorLog", "-ActorPoolStressSeconds=$StressSeconds")
		Invoke-HeadlessUnreal $Editor $EditorArguments $EditorLog

		$ReportPath = Join-Path $ReportDirectory 'index.json'
		if (-not (Test-Path -LiteralPath $ReportPath -PathType Leaf)) {
			throw "Automation report missing: $ReportPath"
		}

		$Report = Get-Content -LiteralPath $ReportPath -Raw | ConvertFrom-Json
		$Executed = [int]$Report.succeeded + [int]$Report.succeededWithWarnings + [int]$Report.failed
		if ($Executed -eq 0 -or $Report.failed -ne 0 -or $Report.notRun -ne 0 -or $Report.inProcess -ne 0) {
			throw "Automation gate failed. Executed=$Executed Failed=$($Report.failed) NotRun=$($Report.notRun) InProcess=$($Report.inProcess)"
		}
		if ($Filter -in @('ActorPool', 'ActorPool.Unit', 'ActorPool.Unit.Smoke') -and
			'ActorPool.Unit.Smoke' -notin @($Report.tests | ForEach-Object { $_.fullTestPath })) {
			throw 'ActorPool.Unit.Smoke missing from automation report.'
		}
		Write-Host "Executed $Executed automation tests successfully. Report: $ReportPath"
	}

	if ($Package) {
		$DescriptorPaths = @((Join-Path $InstalledPlugin 'ActorPool.uplugin'))
		foreach ($Name in ($Companion | Select-Object -Unique)) {
			$DescriptorPaths += Join-Path $Fixture "Plugins/$Name/$Name.uplugin"
		}
		$ExcludedModules = @(Get-CookedModuleExclusions -DescriptorPaths $DescriptorPaths)
		foreach ($Configuration in @('Development', 'Shipping')) {
			$Stage = Join-Path $Run "package-$Configuration"
			$GameBuildLog = Join-Path $Run "build-$Configuration.log"
			Invoke-Unreal $Build (@('ActorPoolHost', 'Win64', $Configuration, "-Project=$Project", "-Log=$GameBuildLog") + $BuildOptions)
			$CookArguments = @('BuildCookRun', "-project=$Project", '-platform=Win64',
				"-clientconfig=$Configuration", '-skipbuild', '-nocompileeditor', '-cook', '-stage', '-pak', '-archive',
				"-archivedirectory=$Stage", '-map=/Engine/Maps/Entry', '-unattended', '-nop4', '-nullrhi', '-WaitForUATMutex')
			if ($VerifyExamples) {
				$CookDirectory = (Join-Path $InstalledPlugin 'Content/Examples').Replace('\', '/')
				if ($CookDirectory -match '\s') {
					$CookDirectory = '"' + $CookDirectory + '"'
				}
				$CookArguments += "-AdditionalCookerOptions=-CookDir=$CookDirectory -Unattended"
			}
			if ($VerifyWorldTransitions) {
				$CookArguments += '-MapsToCook=/Game/APTravelOrigin+/Game/APTravelDestination+/Game/APTravelSublevel'
			}
			Invoke-Unreal $AutomationTool $CookArguments
			Confirm-CookedModuleExclusion -FixtureRoot $Fixture -Archive $Stage -Configuration $Configuration `
				-ExcludedModules $ExcludedModules -EvidenceRoot $Run
			if ($Configuration -eq 'Development') {
				$Executables = @(Get-ChildItem -LiteralPath $Stage -Recurse -Filter 'ActorPoolHost.exe' |
					Where-Object { $_.DirectoryName -like '*\Binaries\Win64' })
				if ($Executables.Count -ne 1) {
					throw 'Expected one packaged Development game binary.'
				}
				$SmokeLog = Join-Path $Run 'packaged-development.log'
				$InitMessage = 'Engine is initialized. Leaving FEngineLoop::Init()'
				Invoke-HeadlessUnreal $Executables[0].FullName @('-Unattended', '-NullRHI', '-NoSound',
					'-NoSplash', "-TestExit=$InitMessage", "-AbsLog=$SmokeLog") $SmokeLog
				if (-not (Select-String -LiteralPath $SmokeLog -Quiet -SimpleMatch "TestExit: $InitMessage") -or
					-not (Select-String -LiteralPath $SmokeLog -Quiet -SimpleMatch 'Mounting Project plugin ActorPool')) {
					throw "Packaged game did not confirm startup with ActorPool. Log: $SmokeLog"
				}
				if ($VerifyWorldTransitions) {
					$TransitionLog = Join-Path $Run 'packaged-world-transitions.log'
					$TransitionArguments = @('/Game/APTravelOrigin?game=/Script/ActorPoolHost.ActorPoolTransitionGameMode',
						'-Unattended', '-NullRHI', '-NoSound', '-NoSplash',
						'-APTravelOrigin=/Game/APTravelOrigin', '-APTravelDestination=/Game/APTravelDestination',
						'-APTravelSublevel=/Game/APTravelSublevel', '-TestExit=ActorPool world transition verification finished',
						"-AbsLog=$TransitionLog")
					if ($TravelSoakCycles -gt 0) {
						$TransitionArguments += "-APTravelCycles=$TravelSoakCycles"
					}
					if ($TravelSoakSeconds -gt 0) {
						$TransitionArguments += "-APTravelSoakSeconds=$TravelSoakSeconds"
					}
					if ($VerifyTravelSoak) {
						$TransitionResult = Join-Path $Run 'packaged-world-soak.txt'
						$TransitionArguments += "-APTravelSoakResult=$TransitionResult"
					}
					$TransitionTimeout = $EditorTimeoutSeconds
					if ($TravelSoakSeconds -gt 0) {
						$TransitionTimeout = [Math]::Max($EditorTimeoutSeconds, $TravelSoakSeconds + 180)
					}
					Invoke-HeadlessUnreal $Executables[0].FullName $TransitionArguments $TransitionLog $TransitionTimeout
					if ($VerifyTravelSoak) {
						$SoakSummaryPattern = '^ActorPool cooked transition soak verified cycles=(\d+) worlds=(\d+) collections=(\d+) acquired=(\d+) released=(\d+) elapsed=(\d+\.\d+)s$'
						if (-not (Test-Path -LiteralPath $TransitionResult -PathType Leaf)) {
							throw "Missing cooked travel soak result $TransitionResult. Log: $TransitionLog"
						}
						$Summary = [regex]::Match((Get-Content -LiteralPath $TransitionResult -Raw).Trim(), $SoakSummaryPattern)
						if (-not $Summary.Success) {
							throw "Invalid cooked travel soak summary in $TransitionResult."
						}
						$Metrics = $Summary.Groups
						$Cycles = [long] $Metrics[1].Value
						$Worlds = [long] $Metrics[2].Value
						$Collections = [long] $Metrics[3].Value
						$Acquired = [long] $Metrics[4].Value
						$Released = [long] $Metrics[5].Value
						$Elapsed = [double]::Parse($Metrics[6].Value, [Globalization.CultureInfo]::InvariantCulture)
						if ($Cycles -lt [Math]::Max(1, $TravelSoakCycles) -or $Elapsed -lt $TravelSoakSeconds -or
							$Worlds -ne ($Cycles + 1) -or $Collections -ne $Cycles -or $Acquired -le 0 -or $Acquired -ne $Released) {
							throw "Cooked travel soak missed its requested duration or failed cycle accounting. Log: $TransitionLog"
						}
						Write-Host $Summary.Value
					} elseif (-not (Select-String -LiteralPath $TransitionLog -Quiet -SimpleMatch 'ActorPool cooked streamed unload and seamless travel verified')) {
						throw "Cooked world-transition probe failed. Log: $TransitionLog"
					}
				}
				if ($VerifyExamples) {
					$ExampleLog = Join-Path $Run 'packaged-examples.log'
					$ExampleArgs = @(
						'/ActorPool/Examples/BP_PooledTrigger.BP_PooledTrigger_C',
						'/ActorPool/Examples/DA_PooledTrigger_Local.DA_PooledTrigger_Local',
						'/ActorPool/Examples/DA_PooledTrigger_ServerOnly.DA_PooledTrigger_ServerOnly'
					)
					Invoke-HeadlessUnreal $Executables[0].FullName @('-Unattended', '-NullRHI', '-NoSound', '-NoSplash',
						"-ExecCmds=ActorPool.VerifyExamples $($ExampleArgs -join ' ')",
						'-TestExit=ActorPool sample verification finished', "-AbsLog=$ExampleLog") $ExampleLog
					if (-not (Select-String -LiteralPath $ExampleLog -Quiet -SimpleMatch 'ActorPool sample assets and lifecycle verified')) {
						throw "Packaged game failed to load and exercise sample assets. Log: $ExampleLog"
					}
				}
			}
			if ($Configuration -eq 'Shipping' -and $VerifyShippingHandles) {
				$ShippingGames = @(Get-ChildItem -LiteralPath $Stage -Recurse -Filter 'ActorPoolHost-Win64-Shipping.exe' |
					Where-Object { $_.DirectoryName -like '*\Binaries\Win64' })
				if ($ShippingGames.Count -ne 1) {
					throw 'Expected one packaged Shipping game binary.'
				}

				$ShippingResult = Join-Path $Run 'packaged-shipping-handles.txt'
				$ShippingLog = Join-Path $Run 'packaged-shipping-handles.log'
				$EncodedResultPath = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($ShippingResult))
				$Nonce = [guid]::NewGuid().ToString('N')
				$ExpectedMarker = "ActorPoolShippingHandlesV1 PASS $Nonce Shipping wrong-world unknown-pool outside-slot-range unset-slot zero-generation stale-generation replayed-inactive-lease live-lease-preserved"
				Invoke-HeadlessUnreal $ShippingGames[0].FullName @('-Unattended', '-NullRHI', '-NoSound', '-NoSplash',
					'-APRunShippingHandles', "-APShippingHandlesResult=$EncodedResultPath", "-APShippingHandlesNonce=$Nonce",
					"-AbsLog=$ShippingLog") $ShippingLog
				if (-not (Test-Path -LiteralPath $ShippingResult -PathType Leaf) -or
					(Get-Content -LiteralPath $ShippingResult -Raw).Trim() -cne $ExpectedMarker) {
					throw "Packaged Shipping game did not confirm malformed lease rejection. Result: $ShippingResult"
				}
				Write-Host "Packaged Shipping malformed lease probe passed. Result: $ShippingResult"
			}
		}
	}
}
finally {
	if ($Fixture -and -not $KeepFixture -and (Test-Path -LiteralPath $Fixture -PathType Container)) {
		$VerifiedFixture = (Resolve-Path -LiteralPath $Fixture).Path
		$ExpectedFixture = Join-Path (Resolve-Path -LiteralPath $Run).Path 'ActorPoolHost'
		if ($VerifiedFixture -ne $ExpectedFixture) {
			throw "Unexpected fixture path: $VerifiedFixture"
		}
		Remove-Item -LiteralPath $VerifiedFixture -Recurse -Force
	}
}

