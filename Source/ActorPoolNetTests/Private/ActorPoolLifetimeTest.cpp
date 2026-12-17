#include "ActorPoolReplicatedState.h"

#include "Misc/AutomationTest.h"
#include "Serialization/BitReader.h"
#include "Serialization/BitWriter.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolLifetimeOrderTest, "ActorPool.Net.Lifetime.Order",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolLifetimeOrderTest::RunTest(const FString&)
{
	FActorPoolReplicatedState Current;
	FActorPoolReplicatedState Latest;
	Latest.Incarnation = 23;
	Latest.bActive = true;
	TestTrue(TEXT("A joining replica accepts the latest incarnation"), Latest.CanReplace(Current));

	Current = Latest;
	Latest.Incarnation = 25;
	TestTrue(TEXT("Coalesced release still yields a new active incarnation"), Latest.CanReplace(Current));
	TestFalse(TEXT("Older active snapshot cannot replace the new incarnation"), Current.CanReplace(Latest));

	Current = Latest;
	Latest.bActive = false;
	TestTrue(TEXT("Same-incarnation release supersedes active"), Latest.CanReplace(Current));
	TestFalse(TEXT("Same-incarnation active cannot reactivate a released lease"), Current.CanReplace(Latest));
	TestFalse(TEXT("Repeated inactive update has no effect"), Latest.CanReplace(Latest));

	FActorPoolReplicatedState Invalid;
	Invalid.bActive = true;
	TestFalse(TEXT("Zero incarnation cannot be active"), Invalid.IsValidSnapshot());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolLifetimeWireTest, "ActorPool.Net.Lifetime.Wire",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolLifetimeWireTest::RunTest(const FString&)
{
	FActorPoolReplicatedState Original;
	Original.Incarnation = 19;
	Original.bActive = true;
	Original.InitialTransform = FTransform(FRotator(19.0, 7.0, 30.0), FVector(4.0, 5.0, 6.0), FVector(2.0));
	Original.PayloadId = 52;

	FBitWriter Writer(4096, false);
	bool bSuccess = false;
	Original.NetSerialize(Writer, nullptr, bSuccess);
	TestTrue(TEXT("Active snapshot serializes"), bSuccess);
	FBitReader Reader(Writer.GetData(), Writer.GetNumBits());

	FActorPoolReplicatedState Received;
	Received.NetSerialize(Reader, nullptr, bSuccess);
	TestTrue(TEXT("Active snapshot deserializes"), bSuccess);
	TestEqual(TEXT("Incarnation"), Received.Incarnation, Original.Incarnation);
	TestEqual(TEXT("Payload"), Received.PayloadId, Original.PayloadId);
	TestTrue(TEXT("Transform"), Received.InitialTransform.Equals(Original.InitialTransform));

	FActorPoolReplicatedState Invalid = Original;
	Invalid.Incarnation = 0;
	FBitWriter InvalidWriter(4096, false);
	Invalid.NetSerialize(InvalidWriter, nullptr, bSuccess);
	TestFalse(TEXT("Invalid snapshot cannot be sent"), bSuccess);
	FBitReader InvalidReader(InvalidWriter.GetData(), InvalidWriter.GetNumBits());
	Received.NetSerialize(InvalidReader, nullptr, bSuccess);
	TestFalse(TEXT("Invalid snapshot cannot be accepted"), bSuccess);
	TestEqual(TEXT("Failed decode preserves committed state"), Received.PayloadId, Original.PayloadId);

	Original.bActive = false;
	FBitWriter InactiveWriter(4096, false);
	Original.NetSerialize(InactiveWriter, nullptr, bSuccess);
	TestTrue(TEXT("Release snapshot serializes"), bSuccess);
	TestTrue(TEXT("Release omits active-only fields"), InactiveWriter.GetNumBits() < Writer.GetNumBits());
	FBitReader InactiveReader(InactiveWriter.GetData(), InactiveWriter.GetNumBits());
	Received.NetSerialize(InactiveReader, nullptr, bSuccess);
	TestTrue(TEXT("Release snapshot deserializes"), bSuccess);
	TestFalse(TEXT("Release marks the incarnation inactive"), Received.bActive);
	TestEqual(TEXT("Release clears previous payload"), Received.PayloadId, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolMotionOrderTest, "ActorPool.Net.Motion.Order",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolMotionOrderTest::RunTest(const FString&)
{
	FActorPoolReplicatedState Lifetime;
	Lifetime.Incarnation = 12;
	Lifetime.bActive = true;

	FActorPoolReplicatedMotion Stale;
	Stale.Incarnation = 11;
	Stale.Sequence = 999;
	Stale.Transform.SetLocation(FVector(9.0, 0.0, 0.0));
	TestFalse(TEXT("Delayed old-incarnation motion cannot move the reused replica"), Stale.CanApplyTo(Lifetime, 0));

	FActorPoolReplicatedMotion Current;
	Current.Incarnation = 12;
	Current.Sequence = 1;
	Current.Transform.SetLocation(FVector(120.0, 0.0, 0.0));
	TestTrue(TEXT("A new incarnation starts its own sequence"), Current.CanReplace(Stale));
	TestFalse(TEXT("Old incarnation cannot supersede the latest mailbox"), Stale.CanReplace(Current));
	TestTrue(TEXT("Matching active snapshot may apply"), Current.CanApplyTo(Lifetime, 0));
	TestFalse(TEXT("A duplicate motion sequence may not apply twice"), Current.CanApplyTo(Lifetime, 1));
	TestFalse(TEXT("A lower sequence cannot move a current incarnation backwards"), Current.CanApplyTo(Lifetime, 2));

	FActorPoolReplicatedMotion Future = Current;
	Future.Incarnation = 13;
	TestTrue(TEXT("Motion may arrive before its lifetime snapshot"), Future.CanReplace(Current));
	TestFalse(TEXT("Future movement is gated until its lifetime snapshot arrives"), Future.CanApplyTo(Lifetime, 0));
	Lifetime.bActive = false;
	TestFalse(TEXT("Inactive replicas stay gated"), Current.CanApplyTo(Lifetime, 0));
	Lifetime.Incarnation = 13;
	Lifetime.bActive = true;
	TestTrue(TEXT("Previously received motion applies once the matching lifetime is active"), Future.CanApplyTo(Lifetime, 0));

	FBitWriter Writer(4096, false);
	bool bSuccess = false;
	Future.NetSerialize(Writer, nullptr, bSuccess);
	TestTrue(TEXT("A motion snapshot serializes"), bSuccess);
	FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
	FActorPoolReplicatedMotion Received;
	Received.NetSerialize(Reader, nullptr, bSuccess);
	TestTrue(TEXT("A motion snapshot deserializes"), bSuccess);
	TestEqual(TEXT("Wire motion incarnation"), Received.Incarnation, Future.Incarnation);
	TestEqual(TEXT("Wire motion ordering token"), Received.Sequence, Future.Sequence);
	TestTrue(TEXT("Wire transform"), Received.Transform.Equals(Future.Transform));
	return true;
}

#endif
