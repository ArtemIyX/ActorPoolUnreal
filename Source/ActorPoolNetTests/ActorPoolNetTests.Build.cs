using UnrealBuildTool;

public class ActorPoolNetTests : ModuleRules
{
	public ActorPoolNetTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(
			new[] { "Core", "CoreUObject", "Engine", "ActorPool", "ActorPoolNet" });
	}
}
