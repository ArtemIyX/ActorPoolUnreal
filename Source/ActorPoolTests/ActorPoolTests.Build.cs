using UnrealBuildTool;

public class ActorPoolTests : ModuleRules
{
	public ActorPoolTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(
			new[] { "Core", "CoreUObject", "Engine", "DeveloperSettings", "ActorPool" });

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new[] { "BlueprintGraph", "UnrealEd" });
		}
	}
}
