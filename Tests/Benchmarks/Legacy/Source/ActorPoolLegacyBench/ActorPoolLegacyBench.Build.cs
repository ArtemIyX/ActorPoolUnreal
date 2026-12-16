using UnrealBuildTool;

public class ActorPoolLegacyBench : ModuleRules
{
	public ActorPoolLegacyBench(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "ActorPool" });
	}
}
