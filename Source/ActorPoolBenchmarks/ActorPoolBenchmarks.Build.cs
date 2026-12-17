using UnrealBuildTool;

public class ActorPoolBenchmarks : ModuleRules
{
	public ActorPoolBenchmarks(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(
			new[] { "Core", "CoreUObject", "Engine", "ActorPool", "Json", "RenderCore", "RHI", "TraceLog" });
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.Add("TraceServices");
		}
	}
}
