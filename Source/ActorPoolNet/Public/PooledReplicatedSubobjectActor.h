#pragma once

#include "ActorPoolable.h"
#include "PooledReplicatedActor.h"
#include "PooledReplicatedSubobjectActor.generated.h"

USTRUCT()
struct ACTORPOOLNET_API FActorPoolSubobjectState
{
	GENERATED_BODY()

	UPROPERTY()
	int64 Incarnation = 0;

	UPROPERTY()
	int32 Value = 0;

	UPROPERTY()
	bool bActive = false;

	bool NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bSuccess);
	bool CanReplace(const FActorPoolSubobjectState& Current) const;
	bool CanPresent(int64 ActiveIncarnation) const;
	bool TryGetValue(int64 ActiveIncarnation, int32& OutValue) const;

private:
	bool IsValidSnapshot() const;
};

template <>
struct TStructOpsTypeTraits<FActorPoolSubobjectState> : public TStructOpsTypeTraitsBase2<FActorPoolSubobjectState>
{
	enum
	{
		WithNetSerializer = true
	};
};

UCLASS()
class ACTORPOOLNET_API UActorPoolVersionedSubobject final : public UObject
{
	GENERATED_BODY()

public:
	virtual bool IsSupportedForNetworking() const override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	friend class APooledReplicatedSubobjectActor;

	UFUNCTION()
	void OnRep_State();

	UPROPERTY(ReplicatedUsing = OnRep_State)
	FActorPoolSubobjectState ReplicatedState;

	FActorPoolSubobjectState LatestReceived;
};

// The registered child belongs to the physical actor. Publish its immutable value only
// after Acquire succeeds. The existing awake adapter supplies the parent incarnation.
UCLASS(NotBlueprintable)
class ACTORPOOLNET_API APooledReplicatedSubobjectActor final : public APooledReplicatedActor, public IActorPoolable
{
	GENERATED_BODY()

public:
	APooledReplicatedSubobjectActor();

	[[nodiscard]] bool PublishPoolSubobject(const FActorPoolHandle& Lease, int32 Value);
	[[nodiscard]] bool TryGetPresentedSubobjectValue(int64 Incarnation, int32& OutValue) const;
	[[nodiscard]] const UObject* GetRegisteredPoolSubobject() const;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void OnSubobjectCreatedFromReplication(UObject* NewSubobject) override;
	virtual void OnSubobjectDestroyFromReplication(UObject* RemovedSubobject) override;
	virtual bool CanPresentPoolLifetime_Implementation(const FActorPoolReplicatedState& Snapshot) const override;
	virtual bool ResetForRelease_Implementation(const FActorPoolBlueprintContext& Context) override;

private:
	friend class UActorPoolVersionedSubobject;
	void NotifySubobjectState(const UActorPoolVersionedSubobject& Source);
	bool HasSupportedAwakeBackend() const;

	UPROPERTY(Transient)
	TObjectPtr<UActorPoolVersionedSubobject> Subobject;
};
