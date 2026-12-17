#include "ActorPoolAIAdapter.h"

#include "ActorPoolAIPawn.h"
#include "ActorPoolAdapter.h"
#include "ActorPoolSubsystem.h"

class FActorPoolAIAuthorityAdapter final : public IActorPoolAdapter
{
public:
	bool Supports(const AActor& Actor) const override
	{
		const AActorPoolAIPawn* Pawn = Cast<AActorPoolAIPawn>(&Actor);
		return Pawn && !Pawn->GetController() && Pawn->SupportsPoolReuse();
	}

	EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext&) const override
	{
		return Supports(Actor) ? EActorPoolStepResult::Ok : EActorPoolStepResult::Unsupported;
	}

	EActorPoolStepResult Enable(AActor& Actor, const FActorPoolBlueprintContext&) const override
	{
		AActorPoolAIPawn* Pawn = Cast<AActorPoolAIPawn>(&Actor);
		return Pawn && Pawn->EnablePooledAI() ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed;
	}

	EActorPoolStepResult Quiesce(AActor& Actor, const FActorPoolBlueprintContext&) const override
	{
		AActorPoolAIPawn* Pawn = Cast<AActorPoolAIPawn>(&Actor);
		return Pawn && Pawn->QuiescePooledAI() ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed;
	}

	EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext&) const override
	{
		AActorPoolAIPawn* Pawn = Cast<AActorPoolAIPawn>(&Actor);
		return Pawn && Pawn->ResetPooledAI() ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed;
	}
};

namespace ActorPoolAI
{
	FName GetAdapterName()
	{
		static const FName AdapterName(TEXT("AI.AuthorityPawn"));
		return AdapterName;
	}

	bool RegisterAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.RegisterAdapter(GetAdapterName(), MakeShared<FActorPoolAIAuthorityAdapter>());
	}

	bool UnregisterAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.UnregisterAdapter(GetAdapterName());
	}
} // namespace ActorPoolAI
