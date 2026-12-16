#pragma once

#include "ActorPoolTypes.h"
#include "Engine/DataAsset.h"
#include "UObject/SoftObjectPtr.h"
#include "ActorPoolProfile.generated.h"

UCLASS(BlueprintType)
class ACTORPOOL_API UActorPoolProfile : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category = "Actor Pool")
	TSoftClassPtr<AActor> ActorClass;

	// An explicit name can share a registration across profile assets. The asset's full identity is the fallback.
	UPROPERTY(EditAnywhere, Category = "Actor Pool")
	FName ProfileName;

	UPROPERTY(EditAnywhere, Category = "Actor Pool")
	FActorPoolOptions Options;

	[[nodiscard]] FName GetPoolIdentity() const
	{
		return ProfileName.IsNone() ? FName(*GetPathName()) : ProfileName;
	}
};
