using UnrealBuildTool;

public class ActorPoolEditorTests : ModuleRules
{
	public ActorPoolEditorTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(new[] { "ActorPool", "ActorPoolEditor", "Core", "CoreUObject",
													  "Engine", "InputCore", "Slate", "SlateCore",
													  "UnrealEd" });
	}
}
