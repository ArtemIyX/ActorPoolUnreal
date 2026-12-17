#pragma once

#include "GameFramework/Pawn.h"
#include "ActorPoolAIPawn.generated.h"

class AActorPoolAIController;
class FActorPoolAIAuthorityAdapter;
class UGameplayTasksComponent;

UCLASS(Blueprintable)
class ACTORPOOLAI_API AActorPoolAIPawn : public APawn
{
	GENERATED_BODY()

public:
	AActorPoolAIPawn();

protected:
	void PreInitializeComponents() override;
	void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend class FActorPoolAIAuthorityAdapter;

	bool SupportsPoolReuse() const;
	bool EnablePooledAI();
	bool QuiescePooledAI();
	bool ResetPooledAI();

	UPROPERTY()
	TObjectPtr<UGameplayTasksComponent> PoolTasks;

	// The world owns the controller. This pawn exclusively leases it across incarnations.
	TWeakObjectPtr<AActorPoolAIController> RetainedController;
	bool bInvalidAutoPossession = false;
};
