#include "Lifecycle/ActorFactory.h"

#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

AActor* ActorPool::Lifecycle::Spawn(UWorld& World, UClass& Class, ULevel* Level, const FTransform& Anchor)
{
	if (!World.HasBegunPlay() || World.bIsTearingDown || Anchor.ContainsNaN()
		|| !Class.IsChildOf<AActor>() || Class.HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
	{
		return nullptr;
	}

	ULevel* SpawnLevel = Level ? Level : World.PersistentLevel.Get();
	if (!IsValid(SpawnLevel) || SpawnLevel->GetWorld() != &World)
	{
		return nullptr;
	}

	FActorSpawnParameters Parameters;
	Parameters.OverrideLevel = SpawnLevel;
	Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Parameters.bDeferConstruction = true;
	AActor* Actor = World.SpawnActor<AActor>(&Class, Anchor, Parameters);
	if (IsValid(Actor) && !Actor->IsActorBeingDestroyed())
	{
		Actor->FinishSpawning(Anchor);
	}

	// The caller accounts for any surviving physical actor, including one that fails plan creation.
	return IsValid(Actor) && !Actor->IsActorBeingDestroyed() ? Actor : nullptr;
}
