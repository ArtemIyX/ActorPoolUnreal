#pragma once

#include "ActorPoolStats.h"
#include "ActorPoolTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "ActorPoolBlueprintLibrary.generated.h"

class UActorPoolProfile;

DECLARE_DYNAMIC_DELEGATE_OneParam(FActorPoolProfileReady, EActorPoolRegistrationError, Result);

UCLASS()
class ACTORPOOL_API UActorPoolBlueprintLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	// Completion may run inline for an already resident class or invalid input.
	UFUNCTION(BlueprintCallable, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject"))
	static void PreloadPoolProfile(const UObject* WorldContextObject, UActorPoolProfile* Profile, const FActorPoolProfileReady& OnReady);

	static void PreloadPoolProfileAsync(const UObject* WorldContextObject, UActorPoolProfile* Profile,
		TUniqueFunction<void(EActorPoolRegistrationError)> OnReady);

	UFUNCTION(BlueprintCallable, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject",
		DeterminesOutputType = "ActorClass", DynamicOutputParam = "Actor", DisplayName = "Acquire Pooled Actor"))
	static EActorPoolAcquireError AcquirePooledActor(const UObject* WorldContextObject, TSubclassOf<AActor> ActorClass,
		const FTransform& Transform, AActor*& Actor, FActorPoolBlueprintHandle& Handle,
		UActorPoolProfile* Profile = nullptr, AActor* Owner = nullptr, APawn* Instigator = nullptr);

	UFUNCTION(BlueprintCallable, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject", DisplayName = "Release Pooled Actor"))
	static EActorPoolReleaseResult ReleasePooledActor(const UObject* WorldContextObject, const FActorPoolBlueprintHandle& Handle,
		EActorPoolReleaseReason Reason = EActorPoolReleaseReason::Completed);

	UFUNCTION(BlueprintPure, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject", DisplayName = "Resolve Pooled Actor"))
	static AActor* ResolvePooledActor(const UObject* WorldContextObject, const FActorPoolBlueprintHandle& Handle);

	UFUNCTION(BlueprintPure, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject", DisplayName = "Is Pool Handle Valid"))
	static bool IsPoolHandleValid(const UObject* WorldContextObject, const FActorPoolBlueprintHandle& Handle);

	UFUNCTION(BlueprintCallable, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject", DisplayName = "Prewarm Pool"))
	static EActorPoolRegistrationError PrewarmPool(const UObject* WorldContextObject, TSubclassOf<AActor> ActorClass,
		int32 Target, bool& bScheduled, UActorPoolProfile* Profile = nullptr,
		EActorPoolPrewarmMode Mode = EActorPoolPrewarmMode::Available);

	UFUNCTION(BlueprintPure, Category = "Actor Pool", meta = (WorldContext = "WorldContextObject", DisplayName = "Get Pool Stats"))
	static bool GetPoolStats(const UObject* WorldContextObject, TSubclassOf<AActor> ActorClass, FActorPoolStats& Stats,
		UActorPoolProfile* Profile = nullptr);
};
