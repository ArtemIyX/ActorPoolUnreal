#include "ActorPoolTypes.h"

bool FActorPoolOptions::HasValidLimits() const
{
	return MaxCapacity > 0 && MinCapacity >= 0 && MinCapacity <= MaxCapacity
		&& PrewarmCount >= 0 && PrewarmCount <= MaxCapacity && ReserveSlots >= 0
		&& GrowthStep > 0 && TargetFree >= 0 && ShrinkStep > 0
		&& ReserveSlots <= MaxCapacity
		&& Exhaustion <= EActorPoolExhaustionPolicy::RecycleLowestPriority
		&& Clock <= EActorPoolClock::RealTime
		&& Priority <= EActorPoolSchedulingPriority::High
		&& Placement <= EActorPoolPlacementMode::AdjustOrReject
		&& Lifecycle <= EActorPoolLifecycleTier::StrictCustom
		&& NetworkMode <= EActorPoolNetworkMode::PredictedCosmetic
		&& FMath::IsFinite(ShrinkDelaySec) && ShrinkDelaySec >= 0.0
		&& FMath::IsFinite(DefaultLifetimeSec) && DefaultLifetimeSec >= 0.0;
}
