#include "ActorPoolable.h"

bool IActorPoolable::PrepareForAcquire_Implementation(const FActorPoolBlueprintContext&)
{
	return true;
}

bool IActorPoolable::ResetForRelease_Implementation(const FActorPoolBlueprintContext&)
{
	return true;
}
