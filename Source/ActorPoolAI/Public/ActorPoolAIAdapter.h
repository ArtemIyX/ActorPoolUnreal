#pragma once

#include "UObject/NameTypes.h"

class UActorPoolSubsystem;

namespace ActorPoolAI
{
	ACTORPOOLAI_API FName GetAdapterName();
	[[nodiscard]] ACTORPOOLAI_API bool RegisterAdapter(UActorPoolSubsystem& Subsystem);
	[[nodiscard]] ACTORPOOLAI_API bool UnregisterAdapter(UActorPoolSubsystem& Subsystem);
}
