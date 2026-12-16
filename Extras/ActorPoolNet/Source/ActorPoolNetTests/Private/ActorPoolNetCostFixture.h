#pragma once

#include "ActorPoolHandle.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "PooledReplicatedActor.h"
#include "ActorPoolNetCostFixture.generated.h"

class UNetConnection;
class UActorPoolSubsystem;

UCLASS()
class AActorPoolNetCostNative final : public AActor
{
	GENERATED_BODY()

public:
	AActorPoolNetCostNative();
};

UCLASS()
class AActorPoolNetCostPooled final : public APooledReplicatedActor
{
	GENERATED_BODY()

public:
	AActorPoolNetCostPooled();
};

UCLASS()
class AActorPoolNetCostProxy final : public AActor
{
	GENERATED_BODY()

public:
	AActorPoolNetCostProxy();
};

UCLASS()
class AActorPoolNetCostController final : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void PlayerTick(float DeltaSeconds) override;

	UFUNCTION(Client, Reliable)
	void ClientObserveCostStep(uint8 Mode, int32 Step);

	UFUNCTION(Server, Reliable)
	void ServerConfirmCostStep(int32 Step, int32 Active, int32 Inactive, int32 LocalProxyCount);

private:
	UPROPERTY()
	TObjectPtr<AActorPoolNetCostProxy> Proxy;

	int32 RequestedStep = INDEX_NONE;
	int32 ObservedStep = INDEX_NONE;
	uint8 RequestedMode = 0;
};

UCLASS()
class AActorPoolNetCostGameMode final : public AGameModeBase
{
	GENERATED_BODY()

public:
	AActorPoolNetCostGameMode();
	virtual void StartPlay() override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;
	virtual void Tick(float DeltaSeconds) override;

	void ConfirmStep(AActorPoolNetCostController& Sender, int32 Step, int32 Active, int32 Inactive, int32 LocalProxyCount);

private:
	struct FConnectionTotals
	{
		int32 InBytes;
		int32 OutBytes;
		int32 InPackets;
		int32 OutPackets;

		static FConnectionTotals Read(const UNetConnection& Source);
	};

	bool RunStep(UActorPoolSubsystem& Pool, int32 Step);
	void Finish(const TCHAR* Error = nullptr);

	TWeakObjectPtr<AActorPoolNetCostController> Observer;
	TWeakObjectPtr<UNetConnection> Connection;
	UPROPERTY()
	TObjectPtr<AActor> Actor;

	FActorPoolId PoolId;
	FActorPoolHandle Lease;
	FString OutputPath;
	FString ModeName;
	FConnectionTotals Initial{};
	TArray<double> OperationMicros;
	double LoginTime = 0.0;
	double WindowStart = 0.0;
	double StepStart = 0.0;
	double LongestConfirmationMs = 0.0;
	int32 Published = 0;
	int32 Confirmed = 0;
	int32 ActiveReplicas = 0;
	int32 InactiveReplicas = 0;
	int32 LocalProxies = 0;
	uint8 Mode = 0;
	bool bFinished = false;
};
