#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolSettings.h"
	#include "Serialization/MemoryReader.h"
	#include "Serialization/MemoryWriter.h"
	#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
	#include "Templates/UnrealTemplate.h"
	#include "UObject/Class.h"

namespace ActorPool::Tests
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolRegistrationIdentityLimitTest, "ActorPool.Engine.Identity.RegistrationLimit",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolRegistrationIdentityLimitTest::RunTest(const FString& Parameters)
	{
		UActorPoolSettings* Settings = GetMutableDefault<UActorPoolSettings>();
		TGuardValue RegistrationLimit(Settings->MaxPools, 2);
		TGuardValue SpawnLimit(Settings->MaxSpawnsPerFrame, 2);
		TGuardValue SchedulerBudget(Settings->SchedulerBudgetMs, 1000.0);

		FActorPoolTestWorld OriginalWorld;
		UActorPoolSubsystem* Original = OriginalWorld.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Original world subsystem"), Original))
		{
			return false;
		}

		const FActorPoolDefinition FirstDefinition = MakeDefinition();
		FActorPoolDefinition SecondDefinition = FirstDefinition;
		SecondDefinition.ProfileName = TEXT("SecondLifetimeRegistration");
		FActorPoolDefinition ExhaustedDefinition = FirstDefinition;
		ExhaustedDefinition.ProfileName = TEXT("ExceedsLifetimeRegistrations");
		const FActorPoolRegistrationResult First = Original->RegisterPool(FirstDefinition);
		const FActorPoolRegistrationResult Second = Original->RegisterPool(SecondDefinition);
		if (!TestTrue(TEXT("Both initial pool IDs are distinct and in the same epoch"), First.Succeeded() && Second.Succeeded() && First.Id.Value != Second.Id.Value && First.Id.WorldEpoch == Second.Id.WorldEpoch))
		{
			return false;
		}
		TestTrue(TEXT("Identical registration stays idempotent at the lifetime cap"), Original->RegisterPool(FirstDefinition).Id == First.Id);

		FActorPoolDefinition Conflict = FirstDefinition;
		Conflict.Options.MaxCapacity = 2;
		const FActorPoolRegistrationResult Conflicting = Original->RegisterPool(Conflict);
		TestEqual(TEXT("An existing key with changed options reports a conflict"), Conflicting.Error, EActorPoolRegistrationError::ConfigurationConflict);
		TestFalse(TEXT("Conflicting registration exposes no new pool ID"), Conflicting.Id.IsSet());

		const FActorPoolRegistrationResult Exhausted = Original->RegisterPool(ExhaustedDefinition);
		TestEqual(TEXT("A new key fails at the lifetime registration cap"), Exhausted.Error, EActorPoolRegistrationError::CapacityExhausted);
		TestFalse(TEXT("Exhausted registration has no usable pool ID"), Exhausted.Id.IsSet());

		if (!TestEqual(TEXT("Prewarm both admitted pools"),
				Original->PrewarmImmediate(First.Id, 1) + Original->PrewarmImmediate(Second.Id, 1), 2))
		{
			return false;
		}
		const FActorPoolAcquireResult Retiring = Original->Acquire(First.Id, {});
		const FActorPoolAcquireResult Survivor = Original->Acquire(Second.Id, {});
		if (!TestTrue(TEXT("Both original pools can lease at the registration cap"), Retiring.Succeeded() && Survivor.Succeeded())
			|| !TestTrue(TEXT("Start draining the first pool"), Original->UnregisterPool(First.Id))
			|| !TestEqual(TEXT("The final drain release retires its actor"),
				Original->Release(Retiring.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Retired))
		{
			return false;
		}
		Original->Tick(0.0f);
		TestFalse(TEXT("Drain removed the old key and pool ID"), Original->FindPool(FirstDefinition).IsSet());
		TestFalse(TEXT("A draining actor's lease never resolves"), Original->IsLeaseActive(Retiring.Handle));

		const FActorPoolRegistrationResult Replacement = Original->RegisterPool(FirstDefinition);
		TestEqual(TEXT("Drain does not recycle consumed registration IDs"), Replacement.Error, EActorPoolRegistrationError::CapacityExhausted);
		TestFalse(TEXT("The removed ID cannot alias a newly requested registration"), Replacement.Id.IsSet());
		TestTrue(TEXT("The second pool stays registered and active"), Original->FindPool(SecondDefinition) == Second.Id && Original->Resolve(Survivor.Handle) == Survivor.Actor && Original->ValidatePool(Second.Id));

		FActorPoolTestWorld FreshWorld;
		UActorPoolSubsystem* Fresh = FreshWorld.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Fresh world subsystem"), Fresh))
		{
			return false;
		}
		const FActorPoolRegistrationResult FreshRegistration = Fresh->RegisterPool(FirstDefinition);
		if (!TestTrue(TEXT("A new world can start its own ID sequence"),
				FreshRegistration.Succeeded() && FreshRegistration.Id.Value == First.Id.Value
					&& FreshRegistration.Id.WorldEpoch != First.Id.WorldEpoch)
			|| !TestEqual(TEXT("Prewarm the new epoch"), Fresh->PrewarmImmediate(FreshRegistration.Id, 1), 1))
		{
			return false;
		}
		const FActorPoolAcquireResult NewLease = Fresh->Acquire(FreshRegistration.Id, {});
		if (!TestTrue(TEXT("Fresh epoch can issue its own lease"), NewLease.Succeeded()))
		{
			return false;
		}

		TestTrue(TEXT("The fresh world reused the numeric slot and generation under its own epoch"),
			NewLease.Handle.SlotIndex == Retiring.Handle.SlotIndex && NewLease.Handle.Generation == Retiring.Handle.Generation);
		TestNull(TEXT("The same numeric pool and slot in another epoch reject the old lease"), Fresh->Resolve(Retiring.Handle));
		TestEqual(TEXT("An old-epoch release cannot affect the fresh lease"),
			Fresh->Release(Retiring.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::WrongWorld);
		TestEqual(TEXT("The original world also rejects the fresh handle"),
			Original->Release(NewLease.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::WrongWorld);
		TestTrue(TEXT("Both rightful owners retain their live leases"), Fresh->Resolve(NewLease.Handle) == NewLease.Actor && Original->Resolve(Survivor.Handle) == Survivor.Actor);
		TestEqual(TEXT("Return the fresh lease to its owner"),
			Fresh->Release(NewLease.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
		TestEqual(TEXT("Return the surviving first-world lease"),
			Original->Release(Survivor.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolBlueprintPersistenceTest, "ActorPool.Unit.Contract.BlueprintPersistence",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolBlueprintPersistenceTest::RunTest(const FString& Parameters)
	{
		UScriptStruct* LeaseType = FActorPoolBlueprintHandle::StaticStruct();
		const FActorPoolBlueprintHandle Empty;
		const FActorPoolBlueprintHandle Issued =
			FActorPoolBlueprintHandle::FromNative({ 0x1011121314151617, 0x8182838485868788, 41, 12 });
		if (!TestTrue(TEXT("The input token contains a distinct, populated lease"), Issued.ToNative().IsSet()))
		{
			return false;
		}

		constexpr uint32 Trailer = 0x190ACFD1;
		for (const bool bSaveGame : { false, true })
		{
			const TCHAR* Mode = bSaveGame ? TEXT("SaveGame") : TEXT("persistent");
			const auto Save = [&](FActorPoolBlueprintHandle Handle) {
				TArray<uint8> Bytes;
				FMemoryWriter Writer(Bytes, true);
				FObjectAndNameAsStringProxyArchive Archive(Writer, false);
				Archive.ArIsSaveGame = bSaveGame;
				TestTrue(TEXT("Archive exercises persistent serialization"), Archive.IsPersistent());
				LeaseType->SerializeItem(Archive, &Handle, &Empty);
				uint32 Check = Trailer;
				Archive << Check;
				TestFalse(FString::Printf(TEXT("%s write succeeded"), Mode), Archive.IsError());
				return Bytes;
			};

			const TArray<uint8> PersistedIssued = Save(Issued);
			const TArray<uint8> PersistedEmpty = Save(Empty);
			TestTrue(FString::Printf(TEXT("%s serialized bytes contain no lease-specific state"), Mode), PersistedIssued == PersistedEmpty);

			FMemoryReader Reader(PersistedIssued, true);
			FObjectAndNameAsStringProxyArchive Archive(Reader, false);
			Archive.ArIsSaveGame = bSaveGame;
			FActorPoolBlueprintHandle Reloaded;
			LeaseType->SerializeItem(Archive, &Reloaded, &Empty);
			uint32 ReadTrailer = 0;
			Archive << ReadTrailer;
			TestFalse(FString::Printf(TEXT("%s read succeeded"), Mode), Archive.IsError());
			TestEqual(FString::Printf(TEXT("%s archive consumed the exact record"), Mode), Archive.Tell(), Archive.TotalSize());
			TestEqual(FString::Printf(TEXT("%s following archive fields stay intact"), Mode), ReadTrailer, Trailer);
			TestFalse(FString::Printf(TEXT("%s cannot resurrect a Blueprint lease"), Mode), Reloaded.ToNative().IsSet());
		}
		return true;
	}
} // namespace ActorPool::Tests

#endif
