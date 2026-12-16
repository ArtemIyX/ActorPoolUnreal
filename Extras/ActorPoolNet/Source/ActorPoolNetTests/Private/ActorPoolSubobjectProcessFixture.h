#pragma once

#include "ActorPoolHandle.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "ActorPoolSubobjectProcessFixture.generated.h"

class APooledReplicatedSubobjectActor;

UENUM()
enum class EActorPoolSubobjectObservation : uint8
{
	Presented,
	AwaitingChild,
	Removed
};

UCLASS()
class AActorPoolSubobjectProcessController final : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void PlayerTick(float DeltaSeconds) override;

	UFUNCTION(Server, Reliable)
	void ServerObserveSubobject(EActorPoolSubobjectObservation Observation, int64 Incarnation, int32 Value, bool bSameReplica);

private:
	TWeakObjectPtr<APooledReplicatedSubobjectActor> SeenActor;
	int64 Presented = 0;
	int64 Waiting = 0;
	bool bReportedRemoval = false;
};

UCLASS()
class AActorPoolSubobjectProcessGameMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AActorPoolSubobjectProcessGameMode();
	virtual void StartPlay() override;
	virtual void PostLogin(APlayerController* NewPlayer) override;

	void Observe(AActorPoolSubobjectProcessController& Peer, EActorPoolSubobjectObservation Observation,
		int64 Incarnation, int32 Value, bool bSameReplica);

private:
	enum class EStage : uint8
	{
		Starting,
		FirstPresentation,
		ChildBarrier,
		SecondPresentation,
		LateJoin,
		Drain,
		Done
	};

	void StartFirstLease();
	void Fail(const TCHAR* Reason);

	UPROPERTY()
	TObjectPtr<APooledReplicatedSubobjectActor> Actor;

	UPROPERTY()
	TObjectPtr<AActorPoolSubobjectProcessController> InitialPeer;

	UPROPERTY()
	TObjectPtr<AActorPoolSubobjectProcessController> LatePeer;

	const UObject* RegisteredChild = nullptr;
	FActorPoolId Pool;
	FActorPoolHandle FirstLease;
	FActorPoolHandle CurrentLease;
	int64 Incarnation = 0;
	EStage Stage = EStage::Starting;
	bool bInitialRemoved = false;
	bool bLateRemoved = false;
};
