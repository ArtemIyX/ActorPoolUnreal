using UnrealBuildTool;

public class ActorPoolNiagara : ModuleRules
{
	public ActorPoolNiagara(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "Niagara" });
		PrivateDependencyModuleNames.Add("ActorPool");
	}
}
