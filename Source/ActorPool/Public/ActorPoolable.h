#pragma once

#include "ActorPoolTypes.h"
#include "UObject/Interface.h"
#include "ActorPoolable.generated.h"

UINTERFACE(BlueprintType, Blueprintable)
class ACTORPOOL_API UActorPoolable : public UInterface
{
	GENERATED_BODY()
};

class ACTORPOOL_API IActorPoolable
{
	GENERATED_BODY()

public:
	// Once per physical actor, after the factory establishes the activation plan.
	UFUNCTION(BlueprintImplementableEvent, Category = "Actor Pool")
	void OnPoolCreated();

	// With interaction gated. Returning false aborts the acquisition.
	UFUNCTION(BlueprintNativeEvent, Category = "Actor Pool")
	bool PrepareForAcquire(const FActorPoolBlueprintContext& Context);
	virtual bool PrepareForAcquire_Implementation(const FActorPoolBlueprintContext& Context);

	// After activation. The subsystem revalidates the lease after this hook.
	UFUNCTION(BlueprintImplementableEvent, Category = "Actor Pool")
	void OnPoolAcquired(const FActorPoolBlueprintContext& Context);

	// Once the old lease has stopped resolving. A false result prevents reuse.
	UFUNCTION(BlueprintNativeEvent, Category = "Actor Pool")
	bool ResetForRelease(const FActorPoolBlueprintContext& Context);
	virtual bool ResetForRelease_Implementation(const FActorPoolBlueprintContext& Context);

	// Intentional physical removal while the actor still supports callbacks.
	UFUNCTION(BlueprintImplementableEvent, Category = "Actor Pool")
	void OnPoolRetired(EActorPoolReleaseReason Reason);
};
