#pragma once

#include "ActorPoolHandle.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "ActorPoolNetworkProcessFixture.generated.h"

class AActorPoolNetTestActor;
class UActorPoolSubsystem;

UCLASS()
class AActorPoolProcessController final : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void PlayerTick(float DeltaSeconds) override;

	UFUNCTION(Server, Reliable)
	void ServerObservePoolSnapshot(int64 Incarnation, int64 PreviousIncarnation, double PresentedX);

	UFUNCTION(Server, Reliable)
	void ServerObservePoolReplicaGone(int64 LastIncarnation);

private:
	int64 LastObservedIncarnation = 0;
	bool bReportedRemoval = false;
};

UCLASS()
class AActorPoolNetworkTestGameMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AActorPoolNetworkTestGameMode();
	virtual void StartPlay() override;
	virtual void PostLogin(APlayerController* NewPlayer) override;

	void ObservePoolSnapshot(AActorPoolProcessController& ConnectionOwner, int64 Incarnation,
		int64 PreviousIncarnation, double PresentedX);
	void ObservePoolReplicaGone(AActorPoolProcessController& ConnectionOwner, int64 LastIncarnation);

private:
	void StartFirstLease(AActorPoolProcessController& Controller);
	void Fail(const TCHAR* Reason);

	UPROPERTY()
	TObjectPtr<AActorPoolNetTestActor> Actor;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> FirstController;

	UPROPERTY()
	TObjectPtr<AActorPoolProcessController> LateController;

	FActorPoolId Pool;
	FActorPoolHandle Lease;
	int64 FirstIncarnation = 0;
	int64 SecondIncarnation = 0;
	int64 ThirdIncarnation = 0;
	bool bFirstObserved = false;
	bool bSecondObserved = false;
	bool bLateObserved = false;
	bool bTestRelevancy = false;
	bool bFinished = false;
};
