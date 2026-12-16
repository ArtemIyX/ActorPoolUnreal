// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class ActorPool : ModuleRules
{
	public ActorPool(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		
		CppStandard = CppStandardVersion.Cpp20;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "DeveloperSettings" });
		PrivateDependencyModuleNames.AddRange(new[] { "NetCore", "PhysicsCore" });
	}
}
