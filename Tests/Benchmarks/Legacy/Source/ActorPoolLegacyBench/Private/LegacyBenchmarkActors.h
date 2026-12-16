#pragma once

#include "Actors/AbstractActorPool.h"
#include "Data/Interfaces/PoolActor.h"
#include "Engine/TargetPoint.h"
#include "LegacyBenchmarkActors.generated.h"

UCLASS()
class ALegacyBenchmarkTarget final : public ATargetPoint, public IPoolable
{
	GENERATED_BODY()

public:
	void ActivatePoolActor_Implementation(AAbstractActorPool* Pool) override;
	void DeActivePoolActor_Implementation() override;
	void RequestReturn_Implementation() override;
};

UCLASS()
class ALegacyBenchmarkPool final : public AAbstractActorPool
{
	GENERATED_BODY()

public:
	ALegacyBenchmarkPool();
	void Prewarm(int32 Count);

protected:
	AActor* MakeActor_Implementation() override;
};
