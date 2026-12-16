#pragma once

#include "AIController.h"
#include "ActorPoolAIController.generated.h"

UCLASS(Blueprintable)
class ACTORPOOLAI_API AActorPoolAIController : public AAIController
{
	GENERATED_BODY()

protected:
	// Cancel project-owned tasks, timers and references. Return false to retire the pair.
	UFUNCTION(BlueprintNativeEvent, Category = "Actor Pool|AI")
	bool ResetPooledController();
	virtual bool ResetPooledController_Implementation();

private:
	friend class AActorPoolAIPawn;

	bool SupportsPoolReuse() const;
	bool ResetForPool();
};
