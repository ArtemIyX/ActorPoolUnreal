#pragma once

#include "CoreMinimal.h"

class UActorPoolSubsystem;

namespace ActorPool::Net
{
	ACTORPOOLNET_API FName GetAwakeAdapterName();
	ACTORPOOLNET_API bool RegisterAwakeAdapter(UActorPoolSubsystem& Subsystem);
	ACTORPOOLNET_API bool UnregisterAwakeAdapter(UActorPoolSubsystem& Subsystem);
}
