#pragma once

#include "GameFramework/Actor.h"
#include "ActorPoolPhysicsProbe.generated.h"

class UBoxComponent;

UCLASS()
class AActorPoolPhysicsProbe : public AActor
{
	GENERATED_BODY()

public:
	AActorPoolPhysicsProbe();
	UBoxComponent& GetBody() const;
};
