#pragma once

#include "ActorPoolHandle.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/Pawn.h"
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
class AActorPoolProcessInstigator final : public APawn
{
	GENERATED_BODY()

public:
	AActorPoolProcessInstigator();
};

UCLASS()
class AActorPoolProcessController final : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void PlayerTick(float DeltaSeconds) override;

	UFUNCTION(Server, Reliable)
	void ServerObservePoolSnapshot(int64 Incarnation, int64 PreviousIncarnation, double PresentedX,
		double InstigatorX, bool bLocallyOwned, bool bServerOnlyReplicaObserved, bool bSameReplica);

	UFUNCTION(Server, Reliable)
	void ServerObservePoolDormancy(int64 Incarnation, bool bServerOnlyReplicaObserved);

	UFUNCTION(Server, Reliable)
	void ServerObservePoolMotion(int64 Incarnation, double PresentedX);

	UFUNCTION(Server, Reliable)
	void ServerObserveTrimProbe(int64 TrimIncarnation, int64 SurvivingIncarnation, bool bGone, bool bServerOnlyReplicaObserved);

	UFUNCTION(Server, Reliable)
	void ServerObserveInactivePoolSnapshot(int64 Incarnation, bool bServerOnlyReplicaObserved);

	UFUNCTION(Server, Reliable)
	void ServerObservePoolReplicaGone(int64 LastIncarnation, bool bServerOnlyReplicaObserved);

	UFUNCTION(Client, Reliable)
	void ClientDisconnectForPoolFixture();

private:
	TWeakObjectPtr<AActorPoolNetTestActor> PreviousReplica;
	TWeakObjectPtr<AActorPoolNetTestActor> TrimReplica;
	int64 ObservedTrimIncarnation = 0;
	int64 LastObservedIncarnation = 0;
	int64 LastDormantIncarnation = 0;
	double LastObservedMotionX = 0.0;
	bool bCheckedBackend = false;
	bool bClientFixtureReady = false;
	bool bReportedRemoval = false;
	bool bReportedTrimRemoval = false;
	bool bSawServerOnlyReplica = false;
	bool bReportedInactiveJoin = false;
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
		int64 PreviousIncarnation, double PresentedX, double InstigatorX, bool bLocallyOwned,
		bool bServerOnlyReplicaObserved, bool bSameReplica);
	void ObserveDormancy(AActorPoolProcessController& ConnectionOwner, int64 Incarnation, bool bServerOnlyReplicaObserved);
	void ObserveMotion(AActorPoolProcessController& ConnectionOwner, int64 Incarnation, double PresentedX);
	void ObserveTrimProbe(AActorPoolProcessController& ConnectionOwner, int64 TrimIncarnation,
		int64 SurvivingIncarnation, bool bGone, bool bServerOnlyReplicaObserved);
	void ObserveInactiveJoin(AActorPoolProcessController& ConnectionOwner, int64 Incarnation, bool bServerOnlyReplicaObserved);
	void ObservePoolReplicaGone(AActorPoolProcessController& ConnectionOwner, int64 LastIncarnation, bool bServerOnlyReplicaObserved);

private:
	void StartFirstLease(AActorPoolProcessController& Controller);
	void StartSecondLease(AActorPoolProcessController& Controller);
	void PublishFixtureMotion(double X);
	bool StartServerOnlyLease(UActorPoolSubsystem& Service);
	void BeginInactiveJoin();
	void StartTrimProbe();
	void DisconnectOwner();
	void Fail(const TCHAR* Reason);

	UPROPERTY()
	TObjectPtr<AActorPoolNetTestActor> Actor;

	UPROPERTY()
	TObjectPtr<AActorPoolNetTestActor> TrimTarget;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> FirstController;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> LateController;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> InactiveController;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessInstigator> FirstInstigator;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessInstigator> LateInstigator;

	FActorPoolId Pool;
	FActorPoolHandle Lease;
	FActorPoolHandle TrimLease;
	FActorPoolHandle ServerOnlyLease;
	int64 TrimTargetIncarnation = 0;
	int64 FirstIncarnation = 0;
	int64 SecondIncarnation = 0;
	int64 ThirdIncarnation = 0;
	int64 TransferIncarnation = 0;
	int32 ObservedMotionCount = 0;
	bool bTestMotion = false;
	bool bDormantIdle = false;
	bool bWaitingForDormancy = false;
	bool bFirstObservedDormant = false;
	bool bLateObservedDormant = false;
	bool bAwaitingInactiveJoin = false;
	bool bTransferObservedByPreviousOwner = false;
	bool bTransferObservedByNewOwner = false;
	bool bFirstObserved = false;
	bool bSecondObserved = false;
	bool bLateObserved = false;
	bool bTestRelevancy = false;
	bool bFirstObservedTrimTarget = false;
	bool bLateObservedTrimTarget = false;
	bool bFirstObservedTrimRemoval = false;
	bool bLateObservedTrimRemoval = false;
	bool bTrimRequested = false;
	bool bAwaitingOwnerDisconnect = false;
	bool bAwaitingDrainRemoval = false;
	bool bFinished = false;
};
