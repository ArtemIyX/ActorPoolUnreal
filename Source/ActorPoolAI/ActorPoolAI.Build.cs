using UnrealBuildTool;

public class ActorPoolAI : ModuleRules
{
	public ActorPoolAI(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "AIModule" });
		PrivateDependencyModuleNames.AddRange(new[] { "ActorPool", "GameplayTasks" });
	}
}
