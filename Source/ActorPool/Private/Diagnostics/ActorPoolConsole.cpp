#include "ActorPoolSubsystem.h"

#if !UE_BUILD_SHIPPING
	#include "Engine/World.h"
	#include "HAL/IConsoleManager.h"
	#include "Misc/DefaultValueHelper.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolConsole, Log, All);

namespace
{
	void PrintPools(const TArray<FString>& Args, UWorld* World, bool bValidate)
	{
		UActorPoolSubsystem* Service = World ? World->GetSubsystem<UActorPoolSubsystem>() : nullptr;
		int32 RequestedPool = 0;
		if (!Service || Args.Num() > 1 || (Args.Num() == 1 && (!FDefaultValueHelper::ParseInt(Args[0], RequestedPool) || RequestedPool <= 0)))
		{
			UE_LOG(LogActorPoolConsole, Warning, TEXT("ActorPool diagnostics require a pool world and an optional numeric pool ID"));
			return;
		}

		bool bFound = false;
		for (const FActorPoolId Id : Service->EnumeratePools())
		{
			if (RequestedPool != 0 && Id.Value != static_cast<uint32>(RequestedPool))
			{
				continue;
			}
			bFound = true;
			const FActorPoolStats Stats = Service->GetStats(Id);
			UE_LOG(LogActorPoolConsole, Display,
				TEXT("World=%llu Pool=%u Class=%s Profile=%s Live=%d/%d Free=%d Active=%d Retiring=%d"),
				static_cast<unsigned long long>(Id.WorldEpoch), Id.Value, *Stats.ActorClassName.ToString(),
				*Stats.ProfileName.ToString(), Stats.Live, Stats.MaxCapacity, Stats.Free, Stats.Active, Stats.Retiring);
			if (bValidate)
			{
				if (Service->ValidatePool(Id))
				{
					UE_LOG(LogActorPoolConsole, Display, TEXT("Pool %u invariants passed"), Id.Value);
				}
				else
				{
					UE_LOG(LogActorPoolConsole, Error, TEXT("Pool %u invariant validation failed"), Id.Value);
				}
			}
		}
		if (!bFound)
		{
			UE_LOG(LogActorPoolConsole, Display, TEXT("No matching pools in the command's world"));
		}
	}

	FAutoConsoleCommandWithWorldAndArgs ListPoolsCommand(
		TEXT("ActorPool.List"), TEXT("List pools in the invocation world. Optional argument: numeric pool ID."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&PrintPools, false));

	FAutoConsoleCommandWithWorldAndArgs ValidatePoolsCommand(
		TEXT("ActorPool.Validate"), TEXT("Validate pool bookkeeping in the invocation world. Optional argument: numeric pool ID."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&PrintPools, true));
} // namespace
#endif
