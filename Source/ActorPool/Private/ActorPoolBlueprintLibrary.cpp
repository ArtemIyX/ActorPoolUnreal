#include "ActorPoolBlueprintLibrary.h"

#include "ActorPoolProfile.h"
#include "ActorPoolSubsystem.h"
#include "Engine/AssetManager.h"
#include "Engine/Engine.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	UActorPoolSubsystem* GetService(const UObject* Context)
	{
		if (!IsInGameThread() || !GEngine || !IsValid(Context))
		{
			return nullptr;
		}

		UWorld* World = GEngine->GetWorldFromContextObject(Context, EGetWorldErrorMode::ReturnNull);
		return World ? World->GetSubsystem<UActorPoolSubsystem>() : nullptr;
	}

	FActorPoolDefinition MakeDefinition(TSubclassOf<AActor> ActorClass, const UActorPoolProfile* Profile)
	{
		FActorPoolDefinition Definition;
		Definition.ActorClass = ActorClass;
		if (IsValid(Profile))
		{
			Definition.ActorClass = Profile->ActorClass.Get();
			Definition.ProfileName = Profile->ProfileName.IsNone() ? Profile->GetFName() : Profile->ProfileName;
			Definition.Options = Profile->Options;
		}
		return Definition;
	}

	EActorPoolAcquireError ConvertRegistrationError(EActorPoolRegistrationError Error)
	{
		switch (Error)
		{
			case EActorPoolRegistrationError::None:
				return EActorPoolAcquireError::None;
			case EActorPoolRegistrationError::InvalidWorld:
				return EActorPoolAcquireError::InvalidWorld;
			case EActorPoolRegistrationError::WrongThread:
				return EActorPoolAcquireError::WrongThread;
			case EActorPoolRegistrationError::WorldShuttingDown:
				return EActorPoolAcquireError::WorldShuttingDown;
			case EActorPoolRegistrationError::ConfigPending:
				return EActorPoolAcquireError::ConfigPending;
			case EActorPoolRegistrationError::InvalidClass:
				return EActorPoolAcquireError::TypeMismatch;
			case EActorPoolRegistrationError::InvalidConfiguration:
				return EActorPoolAcquireError::InvalidParameters;
			case EActorPoolRegistrationError::CapacityExhausted:
				return EActorPoolAcquireError::CapacityExhausted;
			case EActorPoolRegistrationError::UnsupportedMode:
				return EActorPoolAcquireError::UnsupportedMode;
			case EActorPoolRegistrationError::ReentrantOperation:
				return EActorPoolAcquireError::ReentrantOperation;
			case EActorPoolRegistrationError::ConfigurationConflict:
				return EActorPoolAcquireError::InvalidPool;
		}

		return EActorPoolAcquireError::InvalidPool;
	}

	FActorPoolRegistrationResult RegisterDefinition(UActorPoolSubsystem& Service, TSubclassOf<AActor> ActorClass,
		const UActorPoolProfile* Profile)
	{
		return IsValid(Profile) ? Service.RegisterPool(*Profile) : Service.RegisterPool(MakeDefinition(ActorClass, nullptr));
	}
} // namespace

void UActorPoolBlueprintLibrary::PreloadPoolProfile(const UObject* WorldContextObject, UActorPoolProfile* Profile,
	const FActorPoolProfileReady& OnReady)
{
	PreloadPoolProfileAsync(WorldContextObject, Profile, [OnReady](EActorPoolRegistrationError Error) {
		OnReady.ExecuteIfBound(Error);
	});
}

void UActorPoolBlueprintLibrary::PreloadPoolProfileAsync(const UObject* WorldContextObject, UActorPoolProfile* Profile,
	TUniqueFunction<void(EActorPoolRegistrationError)> OnReady)
{
	const TSharedRef<TUniqueFunction<void(EActorPoolRegistrationError)>> Pending =
		MakeShared<TUniqueFunction<void(EActorPoolRegistrationError)>>(MoveTemp(OnReady));

	auto Complete = [Pending](EActorPoolRegistrationError Error) {
		if (*Pending)
		{
			TUniqueFunction<void(EActorPoolRegistrationError)> Callback = MoveTemp(*Pending);
			Callback(Error);
		}
	};

	UActorPoolSubsystem* Service = GetService(WorldContextObject);
	if (!Service)
	{
		Complete(IsInGameThread() ? EActorPoolRegistrationError::InvalidWorld : EActorPoolRegistrationError::WrongThread);
		return;
	}
	if (!IsValid(Profile) || Profile->ActorClass.IsNull())
	{
		Complete(EActorPoolRegistrationError::InvalidClass);
		return;
	}
	if (Profile->ActorClass.IsValid())
	{
		Complete(Service->RegisterPool(*Profile).Error);
		return;
	}

	const FSoftObjectPath Path = Profile->ActorClass.ToSoftObjectPath();
	const TWeakObjectPtr<UActorPoolSubsystem> WeakService(Service);
	const TSharedRef<TStrongObjectPtr<UActorPoolProfile>> RetainedProfile =
		MakeShared<TStrongObjectPtr<UActorPoolProfile>>(Profile);
	// The streamable manager keeps the class resident through completion. Registration then
	// transfers class retention to the world subsystem.
	const TSharedPtr<FStreamableHandle> Request = UAssetManager::GetStreamableManager().RequestAsyncLoad(Path,
		FStreamableDelegate::CreateLambda([WeakService, RetainedProfile, Path, Complete]() {
			UActorPoolSubsystem* ActiveService = WeakService.Get();
			UActorPoolProfile* LoadedProfile = RetainedProfile->Get();
			if (!ActiveService)
			{
				Complete(EActorPoolRegistrationError::WorldShuttingDown);
				return;
			}
			if (LoadedProfile->ActorClass.ToSoftObjectPath() != Path)
			{
				Complete(EActorPoolRegistrationError::InvalidConfiguration);
				return;
			}
			if (!LoadedProfile->ActorClass.IsValid())
			{
				Complete(EActorPoolRegistrationError::InvalidClass);
				return;
			}
			Complete(ActiveService->RegisterPool(*LoadedProfile).Error);
		}));

	if (!Request)
	{
		Complete(EActorPoolRegistrationError::InvalidClass);
	}
}

EActorPoolAcquireError UActorPoolBlueprintLibrary::AcquirePooledActor(const UObject* WorldContextObject,
	TSubclassOf<AActor> ActorClass, const FTransform& Transform, AActor*& Actor, FActorPoolBlueprintHandle& Handle,
	UActorPoolProfile* Profile, AActor* Owner, APawn* Instigator)
{
	Actor = nullptr;
	Handle = {};
	UActorPoolSubsystem* Service = GetService(WorldContextObject);
	if (!Service)
	{
		return IsInGameThread() ? EActorPoolAcquireError::InvalidWorld : EActorPoolAcquireError::WrongThread;
	}

	const FActorPoolDefinition Definition = MakeDefinition(ActorClass, Profile);
	if (ActorClass && Definition.ActorClass && !Definition.ActorClass->IsChildOf(ActorClass.Get()))
	{
		return EActorPoolAcquireError::TypeMismatch;
	}

	FActorPoolId Id = Service->FindPool(Definition);
	if (!Id.IsSet())
	{
		const FActorPoolRegistrationResult Registration = RegisterDefinition(*Service, ActorClass, Profile);
		if (!Registration.Succeeded())
		{
			return ConvertRegistrationError(Registration.Error);
		}
		Id = Registration.Id;
	}

	FActorPoolAcquireParams Params;
	Params.Transform = Transform;
	Params.Owner = Owner;
	Params.Instigator = Instigator;

	const FActorPoolAcquireResult Result = Service->Acquire(Id, Params);
	if (Result.Succeeded())
	{
		Actor = Result.Actor;
		Handle = FActorPoolBlueprintHandle::FromNative(Result.Handle);
	}
	return Result.Error;
}

EActorPoolReleaseResult UActorPoolBlueprintLibrary::ReleasePooledActor(const UObject* WorldContextObject,
	const FActorPoolBlueprintHandle& Handle, EActorPoolReleaseReason Reason)
{
	UActorPoolSubsystem* Service = GetService(WorldContextObject);
	if (!Service)
	{
		return IsInGameThread() ? EActorPoolReleaseResult::WrongWorld : EActorPoolReleaseResult::WrongThread;
	}
	return Service->Release(Handle.ToNative(), Reason);
}

AActor* UActorPoolBlueprintLibrary::ResolvePooledActor(const UObject* WorldContextObject,
	const FActorPoolBlueprintHandle& Handle)
{
	UActorPoolSubsystem* Service = GetService(WorldContextObject);
	return Service ? Service->Resolve(Handle.ToNative()) : nullptr;
}

bool UActorPoolBlueprintLibrary::IsPoolHandleValid(const UObject* WorldContextObject,
	const FActorPoolBlueprintHandle& Handle)
{
	return ResolvePooledActor(WorldContextObject, Handle) != nullptr;
}

EActorPoolRegistrationError UActorPoolBlueprintLibrary::PrewarmPool(const UObject* WorldContextObject,
	TSubclassOf<AActor> ActorClass, int32 Target, bool& bScheduled, UActorPoolProfile* Profile,
	EActorPoolPrewarmMode Mode)
{
	bScheduled = false;
	UActorPoolSubsystem* Service = GetService(WorldContextObject);
	if (!Service)
	{
		return IsInGameThread() ? EActorPoolRegistrationError::InvalidWorld : EActorPoolRegistrationError::WrongThread;
	}
	if (Target < 0 || (Mode != EActorPoolPrewarmMode::Available && Mode != EActorPoolPrewarmMode::TotalCapacity))
	{
		return EActorPoolRegistrationError::InvalidConfiguration;
	}

	const FActorPoolRegistrationResult Result = RegisterDefinition(*Service, ActorClass, Profile);
	if (Result.Succeeded())
	{
		bScheduled = Service->SchedulePrewarm(Result.Id, Target, Mode == EActorPoolPrewarmMode::Available);
	}
	return Result.Error;
}

bool UActorPoolBlueprintLibrary::GetPoolStats(const UObject* WorldContextObject, TSubclassOf<AActor> ActorClass,
	FActorPoolStats& Stats, UActorPoolProfile* Profile)
{
	Stats = {};
	UActorPoolSubsystem* Service = GetService(WorldContextObject);
	if (!Service)
	{
		return false;
	}
	const FActorPoolId Id = Service->FindPool(MakeDefinition(ActorClass, Profile));
	if (!Id.IsSet())
	{
		return false;
	}
	Stats = Service->GetStats(Id);
	return true;
}
