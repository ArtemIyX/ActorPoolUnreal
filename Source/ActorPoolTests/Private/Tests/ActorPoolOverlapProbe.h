#pragma once

#include "ActorPoolHandle.h"
#include "Engine/TriggerBox.h"
#include "ActorPoolOverlapProbe.generated.h"

UCLASS(NotBlueprintable)
class AActorPoolOverlapProbe : public ATriggerBox
{
	GENERATED_BODY()

public:
	void NotifyActorBeginOverlap(AActor* OtherActor) override;
	void NotifyActorEndOverlap(AActor* OtherActor) override;

	FActorPoolHandle BegunLease;
	FActorPoolHandle EndedLease;
	int32 BeginCount = 0;
	int32 EndCount = 0;
};
