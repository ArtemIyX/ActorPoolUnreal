#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolNetworkAdapter.h"
	#include "ActorPoolSubsystem.h"
	#include "Engine/Engine.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "Misc/ScopeExit.h"
	#include "PooledReplicatedSubobjectActor.h"
	#include "Serialization/BitReader.h"
	#include "Serialization/BitWriter.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolSubobjectOrderTest, "ActorPool.Net.Subobject.Order",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolSubobjectOrderTest::RunTest(const FString&)
{
	FActorPoolSubobjectState Staged;
	const FActorPoolSubobjectState Old{ 9, 73, true };
	const FActorPoolSubobjectState Clear{ 9, 0, false };
	const FActorPoolSubobjectState Next{ 10, 0, true };

	TestFalse(TEXT("Parent arriving first remains gated"), Staged.CanPresent(9));
	TestTrue(TEXT("Matching child snapshot is admissible"), Old.CanReplace(Staged));
	Staged = Old;
	TestTrue(TEXT("Matching parent and child can present"), Staged.CanPresent(9));
	TestFalse(TEXT("Parent advances before child and stays gated"), Staged.CanPresent(10));

	TestTrue(TEXT("Future child can stage independently of the parent"), Next.CanReplace(Staged));
	Staged = Next;
	TestFalse(TEXT("Future child cannot leak into earlier parent"), Staged.CanPresent(9));
	TestTrue(TEXT("Later matching parent enables presentation"), Staged.CanPresent(10));
	TestFalse(TEXT("Late old values cannot overwrite a staged next lifetime"), Old.CanReplace(Staged));
	TestFalse(TEXT("Late old tombstone cannot clear a newer value"), Clear.CanReplace(Staged));
	TestFalse(TEXT("There is one immutable active value per incarnation"), (FActorPoolSubobjectState{ 10, 42, true }).CanReplace(Staged));

	const FActorPoolSubobjectState Inactive{ 10, 0, false };
	TestTrue(TEXT("Same-generation deactivation can clear active data"), Inactive.CanReplace(Staged));
	Staged = Inactive;
	TestFalse(TEXT("Tombstone cannot present"), Staged.CanPresent(10));
	int32 Value = 73;
	TestFalse(TEXT("An early child tombstone blocks value reads while the parent still presents incarnation 10"), Staged.TryGetValue(10, Value));
	TestEqual(TEXT("Rejected reads leave caller output untouched"), Value, 73);
	TestFalse(TEXT("Late active data cannot revive a tombstoned incarnation"), Next.CanReplace(Staged));
	TestFalse(TEXT("An inactive state must carry no prior value"), (FActorPoolSubobjectState{ 11, 42, false }).CanReplace(Staged));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolSubobjectWireTest, "ActorPool.Net.Subobject.Wire",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolSubobjectWireTest::RunTest(const FString&)
{
	const auto Roundtrip = [this](FActorPoolSubobjectState Input, FActorPoolSubobjectState& Output) {
		bool bSuccess = false;
		FBitWriter Writer(256, false);
		Input.NetSerialize(Writer, nullptr, bSuccess);
		TestTrue(TEXT("Serialize a valid subobject state"), bSuccess);
		FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
		Output.NetSerialize(Reader, nullptr, bSuccess);
		TestTrue(TEXT("Deserialize the complete snapshot"), bSuccess);
	};

	FActorPoolSubobjectState Output;
	Roundtrip({ 9, 73, true }, Output);
	TestEqual(TEXT("Active wire value"), Output.Value, 73);
	TestTrue(TEXT("Active wire incarnation"), Output.CanPresent(9));
	Roundtrip({ 9, 0, false }, Output);
	TestEqual(TEXT("Inactive wire snapshot explicitly clears prior active value"), Output.Value, 0);
	TestEqual(TEXT("Inactive wire incarnation"), Output.Incarnation, int64{ 9 });
	TestFalse(TEXT("Inactive snapshot cannot appear"), Output.CanPresent(9));

	FBitWriter Writer(256, false);
	FActorPoolSubobjectState Invalid{ 0, 12, true };
	bool bSuccess = true;
	Invalid.NetSerialize(Writer, nullptr, bSuccess);
	TestFalse(TEXT("A zero incarnation cannot be serialized as active"), bSuccess);
	FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
	Output.NetSerialize(Reader, nullptr, bSuccess);
	TestFalse(TEXT("An invalid active snapshot is rejected on receipt"), bSuccess);
	TestEqual(TEXT("Failed deserialize preserves prior payload"), Output.Value, 0);
	TestEqual(TEXT("Failed deserialize preserves prior incarnation"), Output.Incarnation, int64{ 9 });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolSubobjectLeaseTest, "ActorPool.Net.Subobject.RegisteredLease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolSubobjectLeaseTest::RunTest(const FString&)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->EndPlay(EEndPlayReason::Quit);
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	World->GetWorldSettings()->NotifyBeginPlay();

	UActorPoolSubsystem* Service = World->GetSubsystem<UActorPoolSubsystem>();
	if (!TestNotNull(TEXT("Lease subsystem"), Service) || !TestTrue(TEXT("Register existing awake adapter"), ActorPool::Net::RegisterAwakeAdapter(*Service)))
	{
		return false;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = APooledReplicatedSubobjectActor::StaticClass();
	Definition.ProfileName = TEXT("SubobjectLease");
	Definition.Options.MaxCapacity = 1;
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.NetworkMode = EActorPoolNetworkMode::ReplicatedAuthoritative;
	Definition.Options.AdapterName = ActorPool::Net::GetAwakeAdapterName();
	const FActorPoolRegistrationResult Pool = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register opt-in actor profile"), Pool.Succeeded()) || !TestEqual(TEXT("Prewarm prepares the registered subobject"), Service->PrewarmImmediate(Pool.Id, 1), 1))
	{
		return false;
	}

	const auto First = Service->Acquire<APooledReplicatedSubobjectActor>(Pool.Id, {});
	if (!TestTrue(TEXT("Acquire the physical actor"), First.Succeeded()))
	{
		return false;
	}

	APooledReplicatedSubobjectActor* Actor = First.Actor;
	const UObject* Child = Actor->GetRegisteredPoolSubobject();
	TestNotNull(TEXT("Physical actor owns one registered child"), Child);
	TestTrue(TEXT("Publish one value for the first exact lease"), Actor->PublishPoolSubobject(First.Handle, 73));
	TestFalse(TEXT("Active snapshot cannot be replaced within an incarnation"), Actor->PublishPoolSubobject(First.Handle, 1));
	TestEqual(TEXT("Release publishes an inactive lifetime"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestFalse(TEXT("An inactive lease cannot publish child values"), Actor->PublishPoolSubobject(First.Handle, 75));

	const auto Next = Service->Acquire<APooledReplicatedSubobjectActor>(Pool.Id, {});
	if (!TestTrue(TEXT("Reuse the same actor with the registered child"), Next.Succeeded() && Next.Actor == Actor))
	{
		return false;
	}
	TestTrue(TEXT("Registration is retained across lease boundaries"), Child && Actor->GetRegisteredPoolSubobject() == Child);
	TestFalse(TEXT("Stale lease cannot publish into next generation"), Actor->PublishPoolSubobject(First.Handle, 75));
	TestTrue(TEXT("The current lease can publish a reset value"), Actor->PublishPoolSubobject(Next.Handle, 0));
	TestEqual(TEXT("Release reused actor"), Service->Release(Next.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestTrue(TEXT("Pool invariants remain valid"), Service->ValidatePool(Pool.Id));
	return true;
}

#endif
