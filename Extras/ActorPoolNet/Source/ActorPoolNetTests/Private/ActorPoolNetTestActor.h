#pragma once

#include "PooledReplicatedActor.h"
#include "ActorPoolNetTestActor.generated.h"

UCLASS()
class AActorPoolNetTestActor final : public APooledReplicatedActor
{
	GENERATED_BODY()

public:
	AActorPoolNetTestActor();

	void SetExcludedViewer(const AActor* Viewer);
	virtual bool IsNetRelevantFor(const AActor* RealViewer, const AActor* ViewTarget,
		const FVector& SrcLocation) const override;

private:
	TWeakObjectPtr<const AActor> ExcludedViewer;
};
