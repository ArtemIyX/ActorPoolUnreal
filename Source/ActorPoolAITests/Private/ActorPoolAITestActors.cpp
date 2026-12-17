#include "ActorPoolAITestActors.h"

#include "Components/CapsuleComponent.h"
#include "GameFramework/FloatingPawnMovement.h"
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

AActorPoolAIPathPawn::AActorPoolAIPathPawn()
{
	UCapsuleComponent* Capsule = CreateDefaultSubobject<UCapsuleComponent>(TEXT("MovementCapsule"));
	Capsule->InitCapsuleSize(34.0f, 44.0f);
	Capsule->SetCollisionProfileName(TEXT("Pawn"));
	Capsule->SetCanEverAffectNavigation(false);
	SetRootComponent(Capsule);
	Movement = CreateDefaultSubobject<UFloatingPawnMovement>(TEXT("PathMovement"));
	Movement->SetUpdatedComponent(Capsule);
}

UPawnMovementComponent* AActorPoolAIPathPawn::GetMovementComponent() const
{
	return Movement.Get();
}

void AActorPoolAITestNavMesh::ConfigureFixture(const FNavDataConfig& Config)
{
	RuntimeGeneration = ERuntimeGenerationType::Dynamic;
	SetConfig(Config);
}

void UActorPoolAITestNavigationSystem::SelectFixtureAgent()
{
	FNavDataConfig Config;
	Config.SetNavDataClass(AActorPoolAITestNavMesh::StaticClass());
	Config.SetPreferredNavData(AActorPoolAITestNavMesh::StaticClass());
	SupportedAgents = { Config };
	SupportedAgentsMask.Set(0);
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
