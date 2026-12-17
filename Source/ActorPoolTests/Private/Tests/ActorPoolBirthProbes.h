#pragma once

#include "Engine/TargetPoint.h"
#include "Engine/TimerHandle.h"
#include "ActorPoolBirthProbes.generated.h"

UCLASS(NotBlueprintable)
class AActorPoolFailingBirthProbe : public ATargetPoint
{
	GENERATED_BODY()

protected:
	void BeginPlay() override;
};

UCLASS(NotBlueprintable)
class AActorPoolTimedBirthProbe : public ATargetPoint
{
	GENERATED_BODY()

public:
	void CancelBirthWork();
	bool HasBirthWork() const;

	int32 CallbackCount = 0;
	bool bScheduledAtBirth = false;

protected:
	void BeginPlay() override;

private:
	void OnBirthTimer();
	FTimerHandle BirthTimer;
};
