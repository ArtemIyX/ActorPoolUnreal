#pragma once

#include "ActorPoolAIController.h"
#include "ActorPoolAIPawn.h"
#include "ActorPoolAITestActors.generated.h"

UCLASS()
class AActorPoolAITestController : public AActorPoolAIController
{
	GENERATED_BODY()

public:
	bool bPawnWasGated = false;
	bool bStoppedBeforeUnpossess = false;
	bool bResetUnpossessed = false;
	bool bRejectReset = false;
	int32 PossessCount = 0;
	int32 StopCount = 0;

	void StopMovement() override;

protected:
	void OnPossess(APawn* InPawn) override;
	void OnUnPossess() override;
	bool ResetPooledController_Implementation() override;
};

UCLASS()
class AActorPoolAITestPawn : public AActorPoolAIPawn
{
	GENERATED_BODY()

public:
	AActorPoolAITestPawn();
};

UCLASS()
class AActorPoolAIPerceptionController : public AActorPoolAIController
{
	GENERATED_BODY()

public:
	AActorPoolAIPerceptionController();
};

UCLASS()
class AActorPoolAIPerceptionPawn : public AActorPoolAIPawn
{
	GENERATED_BODY()

public:
	AActorPoolAIPerceptionPawn();
};

UCLASS()
class AActorPoolAIAutoPossessPawn : public AActorPoolAIPawn
{
	GENERATED_BODY()

public:
	AActorPoolAIAutoPossessPawn();
};
