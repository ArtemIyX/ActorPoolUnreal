#pragma once

#include "UObject/NameTypes.h"

class UActorPoolSubsystem;

namespace ActorPoolNiagara
{
	ACTORPOOLNIAGARA_API FName GetAdapterName();
	[[nodiscard]] ACTORPOOLNIAGARA_API bool RegisterAdapter(UActorPoolSubsystem& Subsystem);
	[[nodiscard]] ACTORPOOLNIAGARA_API bool UnregisterAdapter(UActorPoolSubsystem& Subsystem);
}
