#include "ActorPoolAIController.h"

#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "GameFramework/PlayerState.h"
#include "Navigation/PathFollowingComponent.h"
#include "Perception/AIPerceptionComponent.h"

bool AActorPoolAIController::SupportsPoolReuse() const
{
	return !GetIsReplicated() && !bStartAILogicOnPossess && !bWantsPlayerState && !GetPlayerState<APlayerState>()
		&& !GetBrainComponent() && !FindComponentByClass<UBrainComponent>()
		&& !GetBlackboardComponent() && !FindComponentByClass<UBlackboardComponent>()
		&& !GetAIPerceptionComponent() && !FindComponentByClass<UAIPerceptionComponent>();
}

bool AActorPoolAIController::ResetForPool()
{
	if (GetPawn() || !SupportsPoolReuse() || GetMoveStatus() != EPathFollowingStatus::Idle)
	{
		return false;
	}
	SetActorTickEnabled(false);
	if (!ResetPooledController() || !IsValid(this) || IsActorBeingDestroyed() || GetPawn()
		|| !SupportsPoolReuse() || GetMoveStatus() != EPathFollowingStatus::Idle || IsActorTickEnabled())
	{
		return false;
	}

	const AActorPoolAIController* Defaults = GetClass()->GetDefaultObject<AActorPoolAIController>();
	FocusInformation.Priorities.Reset();
	bAllowStrafe = Defaults->bAllowStrafe;
	bLOSflag = Defaults->bLOSflag;
	SetControlRotation(FRotator::ZeroRotator);
	if (!IsValid(this) || IsActorBeingDestroyed() || GetPawn())
	{
		return false;
	}
	SetGenericTeamId(Defaults->GetGenericTeamId());
	return IsValid(this) && !IsActorBeingDestroyed() && !GetPawn();
}

bool AActorPoolAIController::ResetPooledController_Implementation()
{
	return true;
}
