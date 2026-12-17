using UnrealBuildTool;

public class ActorPoolNiagaraTests : ModuleRules
{
	public ActorPoolNiagaraTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateDependencyModuleNames.AddRange(
			new[] { "Core", "CoreUObject", "Engine", "ActorPool", "ActorPoolNiagara", "Niagara", "RHI" });
	}
}
