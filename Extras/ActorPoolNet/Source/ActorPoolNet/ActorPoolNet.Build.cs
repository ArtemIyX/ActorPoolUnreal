using UnrealBuildTool;

public class ActorPoolNet : ModuleRules
{
	public ActorPoolNet(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "ActorPool" });
	}
}
