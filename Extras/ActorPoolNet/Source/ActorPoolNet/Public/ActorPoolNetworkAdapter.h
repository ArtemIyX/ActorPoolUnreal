#pragma once

#include "CoreMinimal.h"

class UActorPoolSubsystem;

namespace ActorPool::Net
{
	ACTORPOOLNET_API FName GetAwakeAdapterName();
	ACTORPOOLNET_API bool RegisterAwakeAdapter(UActorPoolSubsystem& Subsystem);
	ACTORPOOLNET_API bool UnregisterAwakeAdapter(UActorPoolSubsystem& Subsystem);

	// Opt-in for the generic replication driver and always-relevant, stable actors.
	ACTORPOOLNET_API FName GetDormantAdapterName();
	ACTORPOOLNET_API bool RegisterDormantAdapter(UActorPoolSubsystem& Subsystem);
	ACTORPOOLNET_API bool UnregisterDormantAdapter(UActorPoolSubsystem& Subsystem);
} // namespace ActorPool::Net
