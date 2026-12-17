#include "ActorPoolAIPawn.h"

#include "ActorPoolAIController.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "GameFramework/PawnMovementComponent.h"
#include "GameplayTasksComponent.h"
#include "Perception/AIPerceptionComponent.h"

AActorPoolAIPawn::AActorPoolAIPawn()
{
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	// AIController would add this on first possession, invalidating the cached component layout.
	PoolTasks = CreateDefaultSubobject<UGameplayTasksComponent>(TEXT("GameplayTasksComponent"));
	AutoPossessAI = EAutoPossessAI::Disabled;
	AIControllerClass = AActorPoolAIController::StaticClass();
	bReplicates = false;
	SetReplicatingMovement(false);
}

void AActorPoolAIPawn::PreInitializeComponents()
{
	bInvalidAutoPossession |= AutoPossessPlayer != EAutoReceiveInput::Disabled || AutoPossessAI != EAutoPossessAI::Disabled;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	AutoPossessAI = EAutoPossessAI::Disabled;
	Super::PreInitializeComponents();
}

bool AActorPoolAIPawn::SupportsPoolReuse() const
{
	if (!HasAuthority() || GetNetMode() == NM_Client || GetIsReplicated() || bInvalidAutoPossession
		|| AutoPossessPlayer != EAutoReceiveInput::Disabled || AutoPossessAI != EAutoPossessAI::Disabled
		|| !AIControllerClass || !AIControllerClass->IsChildOf<AActorPoolAIController>()
		|| AIControllerClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
		|| !GetRootComponent() || !IsValid(PoolTasks.Get()) || FindComponentByClass<UBrainComponent>()
		|| FindComponentByClass<UBlackboardComponent>() || FindComponentByClass<UAIPerceptionComponent>())
	{
		return false;
	}
	const AActorPoolAIController* Defaults = AIControllerClass->GetDefaultObject<AActorPoolAIController>();
	return Defaults && Defaults->SupportsPoolReuse();
}

bool AActorPoolAIPawn::EnablePooledAI()
{
	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || GetController() || !SupportsPoolReuse()
		|| !IsHidden() || GetActorEnableCollision() || IsActorTickEnabled())
	{
		return false;
	}
	const TWeakObjectPtr<AActorPoolAIPawn> PawnGuard(this);
	AActorPoolAIController* PoolController = RetainedController.Get();
	if (!PoolController)
	{
		FActorSpawnParameters Parameters;
		Parameters.OverrideLevel = GetLevel();
		Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Parameters.ObjectFlags |= RF_Transient;
		PoolController = World->SpawnActor<AActorPoolAIController>(AIControllerClass, GetActorTransform(), Parameters);
		if (!PawnGuard.IsValid() || IsActorBeingDestroyed())
		{
			if (IsValid(PoolController) && !World->bIsTearingDown)
			{
				PoolController->Destroy();
			}
			return false;
		}
		RetainedController = PoolController;
	}

	if (!IsValid(PoolController) || PoolController->IsActorBeingDestroyed() || PoolController->GetWorld() != World
		|| PoolController->GetClass() != AIControllerClass.Get() || !PoolController->HasAuthority()
		|| PoolController->GetPawn() || !PoolController->SupportsPoolReuse())
	{
		return false;
	}

	PoolController->Possess(this);
	if (!PawnGuard.IsValid() || IsActorBeingDestroyed() || RetainedController.Get() != PoolController
		|| GetController() != PoolController || PoolController->GetPawn() != this || !PoolController->SupportsPoolReuse())
	{
		return false;
	}

	PoolController->SetActorTickEnabled(true);
	return true;
}

bool AActorPoolAIPawn::QuiescePooledAI()
{
	AActorPoolAIController* PoolController = RetainedController.Get();
	if (GetController() == nullptr)
	{
		return !PoolController || PoolController->GetPawn() == nullptr;
	}
	if (!HasAuthority() || GetNetMode() == NM_Client || !PoolController
		|| GetController() != PoolController || PoolController->GetPawn() != this)
	{
		return false;
	}

	const TWeakObjectPtr<AActorPoolAIPawn> PawnGuard(this);
	PoolController->StopMovement();
	if (!PawnGuard.IsValid() || IsActorBeingDestroyed() || RetainedController.Get() != PoolController
		|| GetController() != PoolController || PoolController->GetPawn() != this)
	{
		return false;
	}

	PoolController->UnPossess();
	if (!PawnGuard.IsValid() || IsActorBeingDestroyed() || RetainedController.Get() != PoolController
		|| GetController() || PoolController->GetPawn())
	{
		return false;
	}
	PoolController->SetActorTickEnabled(false);
	return true;
}

bool AActorPoolAIPawn::ResetPooledAI()
{
	if (GetController() || !SupportsPoolReuse())
	{
		return false;
	}

	const TWeakObjectPtr<AActorPoolAIPawn> PawnGuard(this);
	if (UPawnMovementComponent* Movement = GetMovementComponent())
	{
		Movement->StopMovementImmediately();
		if (!PawnGuard.IsValid() || IsActorBeingDestroyed() || GetController())
		{
			return false;
		}
	}
	ConsumeMovementInputVector();
	if (!PawnGuard.IsValid() || IsActorBeingDestroyed() || GetController())
	{
		return false;
	}
	// The first consume moves any pending input into the previous-frame slot.
	ConsumeMovementInputVector();
	if (!PawnGuard.IsValid() || IsActorBeingDestroyed() || GetController())
	{
		return false;
	}

	AActorPoolAIController* PoolController = RetainedController.Get();
	return (!PoolController || PoolController->ResetForPool()) && PawnGuard.IsValid() && !IsActorBeingDestroyed()
		&& !GetController() && IsValid(PoolTasks.Get())
		&& !PoolTasks->GetKnownTaskIterator() && !PoolTasks->GetPriorityQueueIterator();
}

void AActorPoolAIPawn::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	const TWeakObjectPtr<AActorPoolAIController> PoolController = RetainedController;
	RetainedController.Reset();
	UWorld* World = GetWorld();
	Super::EndPlay(EndPlayReason);

	AActorPoolAIController* AIOwner = PoolController.Get();
	if (AIOwner && World && !World->bIsTearingDown && AIOwner->HasAuthority() && !AIOwner->IsActorBeingDestroyed())
	{
		AIOwner->Destroy();
	}
}
