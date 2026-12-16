#pragma once

#include "ActorPoolReplicatedState.h"
#include "GameFramework/Actor.h"
#include "PooledReplicatedActor.generated.h"

class APlayerController;

namespace ActorPool::Net
{
	class FPoolNetworkAdapter;
}

UCLASS(Abstract, Blueprintable)
class ACTORPOOLNET_API APooledReplicatedActor : public AActor
{
	GENERATED_BODY()

public:
	APooledReplicatedActor();

	UFUNCTION(BlueprintCallable, Category = "Actor Pool|Networking")
	bool SetPreparedPoolPayload(int32 PayloadId);

	// Obtain Requester from authenticated server-side owning context. Validate action permissions separately.
	bool IsCurrentPoolAction(int64 Incarnation, const APlayerController& Requester);

	// Validate the current lease before moving the authoritative actor and publishing its pose.
	UFUNCTION(BlueprintCallable, Category = "Actor Pool|Networking")
	bool SetVersionedPoolTransform(int64 Incarnation, const FTransform& Transform);

	UFUNCTION(BlueprintPure, Category = "Actor Pool|Networking")
	int64 GetPoolIncarnation() const;

	UFUNCTION(BlueprintPure, Category = "Actor Pool|Networking")
	bool IsCurrentPoolPresentation(int64 Incarnation) const;

	// Call on the game thread when an external presentation dependency becomes available.
	UFUNCTION(BlueprintCallable, Category = "Actor Pool|Networking")
	void RetryPoolPresentation();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	UPROPERTY(EditDefaultsOnly, Category = "Actor Pool|Networking")
	bool bEnableVersionedMotion = false;

	virtual void PostNetInit() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UFUNCTION(BlueprintNativeEvent, Category = "Actor Pool|Networking")
	bool CanPresentPoolLifetime(const FActorPoolReplicatedState& Snapshot) const;

	UFUNCTION(BlueprintImplementableEvent, Category = "Actor Pool|Networking")
	void OnPresentPoolLifetime(const FActorPoolReplicatedState& Snapshot);

	UFUNCTION(BlueprintImplementableEvent, Category = "Actor Pool|Networking")
	void OnQuiescePoolLifetime(int64 Incarnation);

private:
	friend class ActorPool::Net::FPoolNetworkAdapter;

	bool BeginPreparingPoolPayload();
	bool PublishPreparedPoolActivation();
	bool PublishPoolRelease();
	bool CanPublishPoolActivation() const;

	UFUNCTION()
	void OnRep_PoolLifetime();

	UFUNCTION()
	void OnRep_PoolMotion();

	bool CanChangePoolLifetime() const;
	bool HasActivePoolIncarnation(int64 Incarnation) const;
	void ApplyCurrentPoolMotion(const FActorPoolReplicatedState& Snapshot);
	void QuiescePoolPresentation();

	UPROPERTY(ReplicatedUsing = OnRep_PoolLifetime)
	FActorPoolReplicatedState PoolLifetime;

	UPROPERTY(ReplicatedUsing = OnRep_PoolMotion)
	FActorPoolReplicatedMotion PoolMotion;

	FActorPoolReplicatedState LatestReceived;
	FActorPoolReplicatedMotion LatestReceivedMotion;
	int64 PresentedIncarnation = 0;
	int64 PresentedMotionSequence = 0;
	int32 PreparedPayloadId = 0;
	bool bPreparingPayload = false;
	bool bUpdatingAuthorityMotion = false;
	bool bEndingPoolPresentation = false;
	bool bUpdatingPoolPresentation = false;
};
