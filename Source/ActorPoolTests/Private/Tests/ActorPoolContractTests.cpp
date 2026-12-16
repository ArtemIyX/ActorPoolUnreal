#include "ActorPoolBlueprintLibrary.h"
#include "ActorPoolTypes.h"

#include "Misc/AutomationTest.h"
#include "UObject/UnrealType.h"

#include <limits>

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolBlueprintHandleContractTest, "ActorPool.Unit.Contract.BlueprintHandle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolBlueprintHandleContractTest::RunTest(const FString& Parameters)
{
	const FActorPoolBlueprintHandle Empty;
	TestFalse(TEXT("Default Blueprint token has no lease"), Empty.ToNative().IsSet());

	const FActorPoolHandle Expected
	{
		std::numeric_limits<uint64>::max(),
		std::numeric_limits<uint64>::max() - 1,
		std::numeric_limits<uint32>::max(),
		std::numeric_limits<uint32>::max() - 1
	};
	const FActorPoolBlueprintHandle Token = FActorPoolBlueprintHandle::FromNative(Expected);
	TestTrue(TEXT("High unsigned bits survive the reflected token round trip"), Token.ToNative() == Expected);

	for (TFieldIterator<FProperty> Property(FActorPoolBlueprintHandle::StaticStruct()); Property; ++Property)
	{
		TestTrue(TEXT("Token fields are neither persistent nor networked"),
			Property->HasAllPropertyFlags(CPF_Transient | CPF_RepSkip));
		TestFalse(TEXT("Token fields are opaque to Blueprints"), Property->HasAnyPropertyFlags(CPF_BlueprintVisible));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolOptionsContractTest, "ActorPool.Unit.Contract.ProfileLimits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolOptionsContractTest::RunTest(const FString& Parameters)
{
	const FActorPoolOptions Defaults;
	TestTrue(TEXT("Default profile limits are valid"), Defaults.HasValidLimits());

	FActorPoolOptions Invalid = Defaults;
	Invalid.MinCapacity = Invalid.MaxCapacity + 1;
	TestFalse(TEXT("Minimum may not exceed hard capacity"), Invalid.HasValidLimits());

	Invalid = Defaults;
	Invalid.PrewarmCount = Invalid.MaxCapacity + 1;
	TestFalse(TEXT("Prewarm may not exceed hard capacity"), Invalid.HasValidLimits());

	Invalid = Defaults;
	Invalid.GrowthStep = 0;
	TestFalse(TEXT("Growth must make forward progress"), Invalid.HasValidLimits());

	Invalid = Defaults;
	Invalid.DefaultLifetimeSec = std::numeric_limits<double>::quiet_NaN();
	TestFalse(TEXT("Lifetime must have a finite clock representation"), Invalid.HasValidLimits());

	Invalid = Defaults;
	Invalid.ShrinkDelaySec = std::numeric_limits<double>::infinity();
	TestFalse(TEXT("Trim must have a finite clock representation"), Invalid.HasValidLimits());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolBlueprintBadContextTest, "ActorPool.Unit.Contract.BlueprintBadContext",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolBlueprintBadContextTest::RunTest(const FString& Parameters)
{
	FActorPoolBlueprintHandle Token = FActorPoolBlueprintHandle::FromNative({1, 1, 1, 0});
	AActor* Actor = nullptr;
	const EActorPoolAcquireError Result = UActorPoolBlueprintLibrary::AcquirePooledActor(
		nullptr, nullptr, FTransform::Identity, Actor, Token);
	TestTrue(TEXT("Acquire reports missing world"), Result == EActorPoolAcquireError::InvalidWorld);
	TestNull(TEXT("Missing-world acquire clears its actor output"), Actor);
	TestFalse(TEXT("Failed acquire clears a preexisting token"), Token.ToNative().IsSet());

	FActorPoolStats Stats;
	Stats.Active = 10;
	TestFalse(TEXT("Stats reject missing world"), UActorPoolBlueprintLibrary::GetPoolStats(nullptr, nullptr, Stats));
	TestEqual(TEXT("Missing-world stats clear stale output"), Stats.Active, 0);

	int32 CompletionCount = 0;
	EActorPoolRegistrationError LoadError = EActorPoolRegistrationError::None;
	UActorPoolBlueprintLibrary::PreloadPoolProfileAsync(nullptr, nullptr,
		[&CompletionCount, &LoadError](EActorPoolRegistrationError Error)
		{
			++CompletionCount;
			LoadError = Error;
		});
	TestEqual(TEXT("Missing-world preload completes once"), CompletionCount, 1);
	TestTrue(TEXT("Missing-world preload returns its registration error"), LoadError == EActorPoolRegistrationError::InvalidWorld);
	return true;
}

#endif
