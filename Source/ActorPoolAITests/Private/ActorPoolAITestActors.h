#pragma once

#include "ActorPoolAIController.h"
#include "ActorPoolAIPawn.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"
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

class UPawnMovementComponent;

UCLASS(Transient)
class AActorPoolAIPathPawn final : public AActorPoolAITestPawn
{
	GENERATED_BODY()

public:
	AActorPoolAIPathPawn();
	UPawnMovementComponent* GetMovementComponent() const override;

private:
	UPROPERTY()
	TObjectPtr<UPawnMovementComponent> Movement;
};

UCLASS(Transient)
class AActorPoolAITestNavMesh final : public ARecastNavMesh
{
	GENERATED_BODY()

public:
	void ConfigureFixture(const FNavDataConfig& Config);
};

UCLASS(Transient)
class UActorPoolAITestNavigationSystem final : public UNavigationSystemV1
{
	GENERATED_BODY()

public:
	void SelectFixtureAgent();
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
