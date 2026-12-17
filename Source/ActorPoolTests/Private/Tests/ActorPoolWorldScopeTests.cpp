#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolBlueprintLibrary.h"
	#include "Engine/Level.h"
	#include "Misc/ScopeExit.h"
	#include "Model.h"

namespace ActorPool::Tests
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolWorldTypePolicyTest, "ActorPool.Engine.World.WorldTypePolicy",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolWorldTypePolicyTest::RunTest(const FString& Parameters)
	{
		FActorPoolTestWorld GameWorld;
		UWorld* PlayWorld = UWorld::CreateWorld(EWorldType::PIE, false);
		UWorld* PreviewWorld = UWorld::CreateWorld(EWorldType::EditorPreview, false);
		ON_SCOPE_EXIT
		{
			if (PreviewWorld)
			{
				PreviewWorld->DestroyWorld(false);
			}
			if (PlayWorld)
			{
				PlayWorld->DestroyWorld(false);
			}
		};

		if (!TestNotNull(TEXT("Create a PIE world"), PlayWorld) || !TestNotNull(TEXT("Create an editor preview world"), PreviewWorld))
		{
			return false;
		}

		const UActorPoolSubsystem* GameSubsystem = GameWorld.GetPoolSubsystem();
		const UActorPoolSubsystem* PlaySubsystem = PlayWorld->GetSubsystem<UActorPoolSubsystem>();
		TestNotNull(TEXT("Game world has a pool subsystem"), GameSubsystem);
		TestNotNull(TEXT("PIE world has a pool subsystem"), PlaySubsystem);
		TestNotEqual(TEXT("Game and PIE have separate subsystems"), GameSubsystem, PlaySubsystem);
		TestNull(TEXT("Editor preview does not initialize the pool subsystem"), PreviewWorld->GetSubsystem<UActorPoolSubsystem>());

		AActor* Actor = nullptr;
		FActorPoolBlueprintHandle Handle;
		TestEqual(TEXT("Blueprint facade refuses an editor preview context"),
			UActorPoolBlueprintLibrary::AcquirePooledActor(PreviewWorld, ATargetPoint::StaticClass(), FTransform::Identity, Actor, Handle),
			EActorPoolAcquireError::InvalidWorld);
		TestNull(TEXT("Preview acquisition did not issue an actor"), Actor);
		TestFalse(TEXT("Preview acquisition did not issue a lease"), Handle.ToNative().IsSet());
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolStreamedLevelTest, "ActorPool.Engine.World.StreamedLevelRemoval",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolStreamedLevelTest::RunTest(const FString& Parameters)
	{
		FActorPoolTestWorld Fixture;
		UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Game world has a pool subsystem"), Service))
		{
			return false;
		}

		UWorld* World = Service->GetWorld();
		// Use the engine's blocking visibility transitions with an in-memory level.
		ULevel* StreamedLevel = NewObject<ULevel>(World);
		StreamedLevel->Initialize(FURL());
		StreamedLevel->Model = NewObject<UModel>(StreamedLevel);
		StreamedLevel->Model->Initialize();
		World->AddToWorld(StreamedLevel);
		ON_SCOPE_EXIT
		{
			if (World->GetLevels().Contains(StreamedLevel))
			{
				World->RemoveFromWorld(StreamedLevel);
			}
		};
		if (!TestTrue(TEXT("Added level is visible and attached to the live world"),
				StreamedLevel->bIsVisible && World->GetLevels().Contains(StreamedLevel)))
		{
			return false;
		}

		FActorPoolDefinition PersistentDefinition = MakeDefinition();
		const FActorPoolRegistrationResult Persistent = Service->RegisterPool(PersistentDefinition);
		FActorPoolDefinition ScopedDefinition = PersistentDefinition;
		ScopedDefinition.Level = StreamedLevel;
		ScopedDefinition.Options.MaxCapacity = 2;
		ScopedDefinition.Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
		ScopedDefinition.Options.bAllowSynchronousGrowth = true;
		const FActorPoolRegistrationResult Scoped = Service->RegisterPool(ScopedDefinition);
		if (!TestTrue(TEXT("Persistent and streamed levels register independently"), Persistent.Succeeded() && Scoped.Succeeded() && Persistent.Id != Scoped.Id)
			|| !TestEqual(TEXT("Create active and free actors for the scoped level"), Service->PrewarmImmediate(Scoped.Id, 2), 2)
			|| !TestEqual(TEXT("Create a control actor in the persistent level"), Service->PrewarmImmediate(Persistent.Id, 1), 1))
		{
			return false;
		}

		const FActorPoolAcquireResult Affected = Service->Acquire(Scoped.Id, {});
		const FActorPoolAcquireResult Unaffected = Service->Acquire(Persistent.Id, {});
		if (!TestTrue(TEXT("Acquire one scoped and one persistent lease"), Affected.Succeeded() && Unaffected.Succeeded()))
		{
			return false;
		}
		TestTrue(TEXT("The acquired scoped actor is physically in the added level"), Affected.Actor->GetLevel() == StreamedLevel);
		TestEqual(TEXT("A free actor remains in the added level"), Service->GetStats(Scoped.Id).Free, 1);

		World->RemoveFromWorld(StreamedLevel);
		TestFalse(TEXT("Engine detached the added level"), World->GetLevels().Contains(StreamedLevel));
		TestNull(TEXT("Scoped lease invalidates as part of level removal"), Service->Resolve(Affected.Handle));
		TestTrue(TEXT("Unrelated persistent lease still resolves"), Service->Resolve(Unaffected.Handle) == Unaffected.Actor);
		const FActorPoolStats ScopeStats = Service->GetStats(Scoped.Id);
		TestEqual(TEXT("Scoped active membership is empty"), ScopeStats.Active, 0);
		TestEqual(TEXT("Scoped free membership is empty"), ScopeStats.Free, 0);
		TestEqual(TEXT("Scoped live capacity was released"), ScopeStats.Live, 0);
		TestEqual(TEXT("Both active and inactive actors were invalidated"), ScopeStats.ExternalDestructions, int64(2));
		TestTrue(TEXT("Level removal leaves scoped allocator invariants valid"), Service->ValidatePool(Scoped.Id));

		const FActorPoolAcquireResult Readmission = Service->Acquire(Scoped.Id, {});
		TestEqual(TEXT("Cold acquisition refuses to spawn in the removed level"), Readmission.Error, EActorPoolAcquireError::InvalidWorld);
		TestFalse(TEXT("Removed level issues no lease"), Readmission.Handle.IsSet());
		TestEqual(TEXT("Removed level cannot be registered"), Service->RegisterPool(ScopedDefinition).Error,
			EActorPoolRegistrationError::InvalidConfiguration);
		TestEqual(TEXT("Persistent lease still releases normally"), Service->Release(Unaffected.Handle, EActorPoolReleaseReason::Completed),
			EActorPoolReleaseResult::Released);
		return true;
	}
} // namespace ActorPool::Tests

#endif
