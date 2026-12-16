#pragma once

#include "ActorPoolNiagaraActor.h"
#include "ActorPoolNiagaraRenderProbe.generated.h"

UCLASS(Transient)
class AActorPoolNiagaraRenderProbe final : public AActorPoolNiagaraActor
{
	GENERATED_BODY()

	void PostInitializeComponents() override;
};
