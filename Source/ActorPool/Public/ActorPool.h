// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FActorPoolModule : public IModuleInterface
{
public:

	bool SupportsDynamicReloading() override { return false; }
};
