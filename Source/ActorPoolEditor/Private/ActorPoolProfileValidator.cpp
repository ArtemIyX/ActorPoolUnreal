#include "ActorPoolProfileValidator.h"

#include "ActorPoolProfile.h"
#include "ActorPoolable.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "Misc/DataValidation.h"

#define LOCTEXT_NAMESPACE "ActorPoolProfileValidator"

bool UActorPoolProfileValidator::CanValidateAsset_Implementation(const FAssetData&, UObject* Asset, FDataValidationContext&) const
{
	return Asset && Asset->IsA<UActorPoolProfile>();
}

EDataValidationResult UActorPoolProfileValidator::ValidateLoadedAsset_Implementation(const FAssetData&, UObject* Asset, FDataValidationContext&)
{
	const UActorPoolProfile* Profile = Cast<UActorPoolProfile>(Asset);
	if (!Profile)
	{
		return EDataValidationResult::NotValidated;
	}

	bool bValid = true;
	const auto Fail = [this, Profile, &bValid](const FText& Message) {
		AssetFails(Profile, Message);
		bValid = false;
	};

	const FActorPoolOptions& Options = Profile->Options;
	if (!Options.HasValidLimits())
	{
		Fail(LOCTEXT("Limits", "Pool capacity, reservation, scheduling, or exhaustion settings conflict."));
	}
	if ((Options.Lifecycle == EActorPoolLifecycleTier::StrictCustom
			|| Options.NetworkMode == EActorPoolNetworkMode::ReplicatedAuthoritative
			|| Options.Placement == EActorPoolPlacementMode::AdjustOrReject)
		&& Options.AdapterName.IsNone())
	{
		Fail(LOCTEXT("MissingAdapter", "This lifecycle, network, or placement policy requires a named adapter."));
	}

	const UClass* Class = Profile->ActorClass.LoadSynchronous();
	if (!Class || !Class->IsChildOf<AActor>() || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
	{
		Fail(LOCTEXT("InvalidClass", "Choose a loadable, concrete actor class."));
	}
	else
	{
		const AActor* Defaults = Class->GetDefaultObject<AActor>();
		const bool bReplicatedPool = Options.NetworkMode == EActorPoolNetworkMode::ReplicatedAuthoritative;
		if (Defaults->GetIsReplicated() != bReplicatedPool)
		{
			Fail(LOCTEXT("ReplicationMismatch", "The class default replication setting disagrees with the pool network mode."));
		}
		if (Options.Lifecycle == EActorPoolLifecycleTier::SafeBasic && Class->IsChildOf<APawn>())
		{
			Fail(LOCTEXT("PawnLifecycle", "Pawns require explicit lifecycle handling. Select a managed or explicit lifecycle."));
		}
		if ((Options.Lifecycle == EActorPoolLifecycleTier::Managed || Options.Lifecycle == EActorPoolLifecycleTier::ExplicitOnly)
			&& Options.AdapterName.IsNone() && !Class->ImplementsInterface(UActorPoolable::StaticClass()))
		{
			Fail(LOCTEXT("MissingInterface", "The actor must implement Actor Poolable or use a named lifecycle adapter."));
		}
		AssetWarning(Profile, LOCTEXT("LifecycleAudit", "Audit construction, BeginPlay, timers, async callbacks, attachment, and component reset before pooling this class."));
	}

	if (bValid)
	{
		AssetPasses(Profile);
		return EDataValidationResult::Valid;
	}
	return EDataValidationResult::Invalid;
}

#undef LOCTEXT_NAMESPACE
