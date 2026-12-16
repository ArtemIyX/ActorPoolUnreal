#pragma once

#include "GameFramework/Actor.h"
#include "ActorPoolNiagaraActor.generated.h"

class UNiagaraComponent;

UCLASS(Blueprintable)
class ACTORPOOLNIAGARA_API AActorPoolNiagaraActor : public AActor
{
	GENERATED_BODY()

public:
	AActorPoolNiagaraActor();

	UNiagaraComponent* GetEffectComponent() const { return EffectComponent; }

private:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Actor Pool|Niagara", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UNiagaraComponent> EffectComponent;
};
