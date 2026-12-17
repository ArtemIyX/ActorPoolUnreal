using UnrealBuildTool;

public class ActorPoolEditor : ModuleRules
{
	public ActorPoolEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(new[] { "ActorPool", "Core", "CoreUObject", "DataValidation",
													  "Engine", "InputCore", "Slate", "SlateCore",
													  "WorkspaceMenuStructure" });
	}
}
