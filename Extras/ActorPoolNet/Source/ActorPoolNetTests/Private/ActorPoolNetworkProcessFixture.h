#pragma once

#include "ActorPoolHandle.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "ActorPoolNetworkProcessFixture.generated.h"

class AActorPoolNetTestActor;
class UActorPoolSubsystem;

UCLASS()
class AActorPoolServerOnlyTestActor final : public AActor
{
	GENERATED_BODY()

public:
	AActorPoolServerOnlyTestActor();
};

UCLASS()
class AActorPoolProcessController final : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void PlayerTick(float DeltaSeconds) override;

	UFUNCTION(Server, Reliable)
	void ServerObservePoolSnapshot(int64 Incarnation, int64 PreviousIncarnation, double PresentedX, bool bServerOnlyReplicaObserved);

	UFUNCTION(Server, Reliable)
	void ServerObservePoolReplicaGone(int64 LastIncarnation, bool bServerOnlyReplicaObserved);

	UFUNCTION(Client, Reliable)
	void ClientDisconnectForPoolFixture();

private:
	int64 LastObservedIncarnation = 0;
	bool bReportedRemoval = false;
	bool bSawServerOnlyReplica = false;
};

UCLASS()
class AActorPoolNetworkTestGameMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AActorPoolNetworkTestGameMode();
	virtual void StartPlay() override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;

	void ObservePoolSnapshot(AActorPoolProcessController& ConnectionOwner, int64 Incarnation,
		int64 PreviousIncarnation, double PresentedX, bool bServerOnlyReplicaObserved);
	void ObservePoolReplicaGone(AActorPoolProcessController& ConnectionOwner, int64 LastIncarnation, bool bServerOnlyReplicaObserved);

private:
	void StartFirstLease(AActorPoolProcessController& Controller);
	bool StartServerOnlyLease(UActorPoolSubsystem& Service);
	void DisconnectOwner();
	void Fail(const TCHAR* Reason);

	UPROPERTY()
	TObjectPtr<AActorPoolNetTestActor> Actor;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> FirstController;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> LateController;

	FActorPoolId Pool;
	FActorPoolHandle Lease;
	FActorPoolHandle ServerOnlyLease;
	int64 FirstIncarnation = 0;
	int64 SecondIncarnation = 0;
	int64 ThirdIncarnation = 0;
	bool bFirstObserved = false;
	bool bSecondObserved = false;
	bool bLateObserved = false;
	bool bTestRelevancy = false;
	bool bAwaitingOwnerDisconnect = false;
	bool bAwaitingDrainRemoval = false;
	bool bFinished = false;
};
