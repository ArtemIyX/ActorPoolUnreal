using UnrealBuildTool;

public class ActorPoolAITests : ModuleRules
{
	public ActorPoolAITests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "AIModule",
													  "NavigationSystem", "ActorPool", "ActorPoolAI" });
	}
}
