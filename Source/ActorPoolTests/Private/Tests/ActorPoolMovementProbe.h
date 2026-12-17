#pragma once

#include "Engine/TriggerBox.h"
#include "ActorPoolMovementProbe.generated.h"

class UProjectileMovementComponent;

UCLASS(NotBlueprintable)
class AActorPoolMovementProbe : public ATriggerBox
{
	GENERATED_BODY()

public:
	AActorPoolMovementProbe();

	UPROPERTY()
	TObjectPtr<UProjectileMovementComponent> Movement;
};
