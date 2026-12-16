#include "ActorPoolNiagaraAdapter.h"

#include "ActorPoolAdapter.h"
#include "ActorPoolNiagaraActor.h"
#include "ActorPoolSubsystem.h"
#include "NiagaraComponent.h"
#include "NiagaraComponentPoolMethodEnum.h"
#include "NiagaraSystem.h"

namespace
{
	UNiagaraComponent* FindEffect(const AActor& Actor)
	{
		const AActorPoolNiagaraActor* EffectActor = Cast<AActorPoolNiagaraActor>(&Actor);
		if (!IsValid(EffectActor) || EffectActor->IsActorBeingDestroyed())
		{
			return nullptr;
		}

		UNiagaraComponent* Effect = EffectActor->GetEffectComponent();
		if (!IsValid(Effect) || Effect->GetOwner() != EffectActor || !Effect->IsRegistered()
			|| Effect != EffectActor->GetRootComponent() || EffectActor->GetComponents().Num() != 1
			|| EffectActor->GetActorEnableCollision() || EffectActor->IsActorTickEnabled()
			|| Effect->bAutoManageAttachment || Effect->bAutoActivate || Effect->GetForceSolo()
			|| Effect->GetAgeUpdateMode() != ENiagaraAgeUpdateMode::TickDeltaTime || Effect->IsPaused()
			|| Effect->PoolingMethod != ENCPoolMethod::None || Effect->GetSimCache() || Effect->OnSystemFinished.IsBound()
			|| Effect->OnComponentActivated.IsBound() || Effect->OnComponentDeactivated.IsBound())
		{
			return nullptr;
		}

		const UNiagaraSystem* System = Effect->GetAsset();
		if (!IsValid(System) || !System->IsReadyToRun() || !System->IsValid()
			|| System->HasAnyGPUEmitters() || System->NeedsGPUContextInitForDataInterfaces())
		{
			return nullptr;
		}
		return Effect;
	}

	class FCpuEffectAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override
		{
			const UNiagaraComponent* Effect = FindEffect(Actor);
			return Effect && !Effect->IsActive();
		}

		EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			return Supports(Actor) ? EActorPoolStepResult::Ok : EActorPoolStepResult::Unsupported;
		}

		EActorPoolStepResult Enable(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			UNiagaraComponent* Effect = FindEffect(Actor);
			if (!Effect || Effect->IsActive())
			{
				return EActorPoolStepResult::Unsupported;
			}

			Effect->SetAutoDestroy(false);
			Effect->SetRenderingEnabled(true);
			Effect->Activate(true);
			return FindEffect(Actor) == Effect ? EActorPoolStepResult::Ok : EActorPoolStepResult::Invalidated;
		}

		EActorPoolStepResult Quiesce(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			UNiagaraComponent* Effect = FindEffect(Actor);
			if (!Effect)
			{
				return EActorPoolStepResult::Unsupported;
			}

			Effect->SetAutoDestroy(false);
			Effect->SetRenderingEnabled(false);
			Effect->DeactivateImmediate();
			return FindEffect(Actor) == Effect ? EActorPoolStepResult::Ok : EActorPoolStepResult::Invalidated;
		}

		EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			UNiagaraComponent* Effect = FindEffect(Actor);
			if (!Effect || Effect->IsActive())
			{
				return EActorPoolStepResult::Failed;
			}

			// Asset defaults are the baseline. The next lease sets its own user parameters during prepare.
			Effect->SetUserParametersToDefaultValues();
			return FindEffect(Actor) == Effect ? EActorPoolStepResult::Ok : EActorPoolStepResult::Invalidated;
		}
	};
} // namespace

namespace ActorPoolNiagara
{
	FName GetAdapterName()
	{
		static const FName AdapterName(TEXT("Niagara.CpuEffect"));
		return AdapterName;
	}

	bool RegisterAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.RegisterAdapter(GetAdapterName(), MakeShared<FCpuEffectAdapter>());
	}

	bool UnregisterAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.UnregisterAdapter(GetAdapterName());
	}
} // namespace ActorPoolNiagara
