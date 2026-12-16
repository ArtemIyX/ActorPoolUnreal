#include "ActorPoolAITestActors.h"

#include "Perception/AIPerceptionComponent.h"

void AActorPoolAITestController::StopMovement()
{
	++StopCount;
	Super::StopMovement();
}

void AActorPoolAITestController::OnPossess(APawn* InPawn)
{
	++PossessCount;
	bPawnWasGated = InPawn && InPawn->IsHidden() && !InPawn->GetActorEnableCollision();
	Super::OnPossess(InPawn);
}

void AActorPoolAITestController::OnUnPossess()
{
	bStoppedBeforeUnpossess = StopCount >= PossessCount;
	Super::OnUnPossess();
}

bool AActorPoolAITestController::ResetPooledController_Implementation()
{
	bResetUnpossessed = GetPawn() == nullptr && !IsActorTickEnabled();
	return !bRejectReset;
}

AActorPoolAITestPawn::AActorPoolAITestPawn()
{
	AIControllerClass = AActorPoolAITestController::StaticClass();
}

AActorPoolAIPerceptionController::AActorPoolAIPerceptionController()
{
	PerceptionComponent = CreateDefaultSubobject<UAIPerceptionComponent>(TEXT("Perception"));
}

AActorPoolAIPerceptionPawn::AActorPoolAIPerceptionPawn()
{
	AIControllerClass = AActorPoolAIPerceptionController::StaticClass();
}

AActorPoolAIAutoPossessPawn::AActorPoolAIAutoPossessPawn()
{
	AutoPossessAI = EAutoPossessAI::Spawned;
}
