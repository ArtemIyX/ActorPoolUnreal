#include "ActorPoolNiagaraActor.h"

#include "NiagaraComponent.h"

AActorPoolNiagaraActor::AActorPoolNiagaraActor()
{
	EffectComponent = CreateDefaultSubobject<UNiagaraComponent>(TEXT("Effect"));
	SetRootComponent(EffectComponent);
	EffectComponent->SetAutoActivate(false);
	EffectComponent->SetAutoDestroy(false);
	SetActorEnableCollision(false);
}
