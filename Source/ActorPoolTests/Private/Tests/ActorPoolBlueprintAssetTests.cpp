#include "Misc/AutomationTest.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolBlueprintLibrary.h"
	#include "ActorPoolProfile.h"
	#include "ActorPoolable.h"
	#include "EdGraph/EdGraph.h"
	#include "EdGraph/EdGraphPin.h"
	#include "EdGraphSchema_K2.h"
	#include "Engine/Blueprint.h"
	#include "Engine/Engine.h"
	#include "Engine/TriggerBox.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "K2Node_Event.h"
	#include "K2Node_FunctionEntry.h"
	#include "K2Node_FunctionResult.h"
	#include "K2Node_VariableGet.h"
	#include "K2Node_VariableSet.h"
	#include "Kismet2/BlueprintEditorUtils.h"
	#include "Kismet2/KismetEditorUtilities.h"
	#include "UObject/StrongObjectPtr.h"
	#include "UObject/UnrealType.h"

namespace
{
	const FName CreatedFlag(TEXT("PoolFixtureCreated"));
	const FName PreparedFlag(TEXT("PoolFixturePrepared"));
	const FName AcquiredFlag(TEXT("PoolFixtureAcquired"));
	const FName ResetFlag(TEXT("PoolFixtureReset"));
	const FName AllowPrepareFlag(TEXT("PoolFixtureAllowPrepare"));
	const FName AllowResetFlag(TEXT("PoolFixtureAllowReset"));

	class FPoolBlueprintTestWorld
	{
	public:
		FPoolBlueprintTestWorld()
		{
			World = UWorld::CreateWorld(EWorldType::Game, false);
			if (World)
			{
				GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
				World->InitializeActorsForPlay(FURL());
				World->BeginPlay();
				World->GetWorldSettings()->NotifyBeginPlay();
			}
		}

		~FPoolBlueprintTestWorld()
		{
			if (World)
			{
				World->BeginTearingDown();
				World->EndPlay(EEndPlayReason::Quit);
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
		}

		UWorld* World = nullptr;
	};

	bool ConnectPins(const UEdGraph& Graph, UEdGraphPin* Output, UEdGraphPin* Input)
	{
		return Output && Input && Graph.GetSchema()->TryCreateConnection(Output, Input);
	}

	template <typename NodeType>
	NodeType* AddSelfVariableNode(UEdGraph& Graph, FName Name)
	{
		FGraphNodeCreator<NodeType> Creator(Graph);
		NodeType* Node = Creator.CreateNode();
		Node->VariableReference.SetSelfMember(Name);
		Creator.Finalize();
		return Node;
	}

	UK2Node_VariableSet* AddTrueSetter(UEdGraph& Graph, FName Name)
	{
		UK2Node_VariableSet* Setter = AddSelfVariableNode<UK2Node_VariableSet>(Graph, Name);
		UEdGraphPin* Value = Setter->FindPin(Name, EGPD_Input);
		if (!Value)
		{
			return nullptr;
		}
		Graph.GetSchema()->TrySetDefaultValue(*Value, TEXT("true"));
		return Setter;
	}

	bool AddEventFlag(UEdGraph& Graph, FName EventName, FName Flag)
	{
		FGraphNodeCreator<UK2Node_Event> Creator(Graph);
		UK2Node_Event* Event = Creator.CreateNode();
		Event->EventReference.SetExternalMember(EventName, UActorPoolable::StaticClass());
		Event->bOverrideFunction = true;
		Creator.Finalize();
		UK2Node_VariableSet* Setter = AddTrueSetter(Graph, Flag);
		return Setter && ConnectPins(Graph, Event->FindPin(UEdGraphSchema_K2::PN_Then), Setter->FindPin(UEdGraphSchema_K2::PN_Execute));
	}

	bool AddFunctionFlag(UBlueprint& Blueprint, FName Function, FName Observed, FName Allowed)
	{
		UEdGraph* Graph = FindObject<UEdGraph>(&Blueprint, *Function.ToString());
		if (!Graph)
		{
			return false;
		}

		TArray<UK2Node_FunctionEntry*> Entries;
		TArray<UK2Node_FunctionResult*> Results;
		Graph->GetNodesOfClass(Entries);
		Graph->GetNodesOfClass(Results);
		if (Entries.Num() != 1 || Results.Num() != 1)
		{
			return false;
		}

		UEdGraphPin* Then = Entries[0]->FindPin(UEdGraphSchema_K2::PN_Then);
		UK2Node_VariableSet* Setter = AddTrueSetter(*Graph, Observed);
		if (!Then || !Setter)
		{
			return false;
		}

		UEdGraphPin* ReturnValue = Results[0]->FindPin(UEdGraphSchema_K2::PN_ReturnValue);
		UK2Node_VariableGet* Getter = AddSelfVariableNode<UK2Node_VariableGet>(*Graph, Allowed);
		Graph->GetSchema()->BreakPinLinks(*Then, true);
		return ConnectPins(*Graph, Then, Setter->FindPin(UEdGraphSchema_K2::PN_Execute))
			&& ConnectPins(*Graph, Setter->FindPin(UEdGraphSchema_K2::PN_Then), Results[0]->FindPin(UEdGraphSchema_K2::PN_Execute))
			&& ConnectPins(*Graph, Getter->FindPin(Allowed, EGPD_Output), ReturnValue);
	}

	UBlueprint* CreatePoolableBlueprint(FAutomationTestBase& Test)
	{
		UPackage* Package = GetTransientPackage();
		const FName Name = MakeUniqueObjectName(Package, UBlueprint::StaticClass(), TEXT("ActorPoolTransientPoolable"));
		UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(ATriggerBox::StaticClass(), Package, Name, BPTYPE_Normal);
		if (!Test.TestNotNull(TEXT("Create transient actor Blueprint"), Blueprint))
		{
			return nullptr;
		}
		TStrongObjectPtr<UBlueprint> KeepBlueprint(Blueprint);

		FEdGraphPinType BoolType;
		BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
		for (FName Flag : { CreatedFlag, PreparedFlag, AcquiredFlag, ResetFlag, AllowPrepareFlag, AllowResetFlag })
		{
			const bool bAllowed = Flag == AllowPrepareFlag || Flag == AllowResetFlag;
			if (!Test.TestTrue(TEXT("Create Blueprint fixture state"), FBlueprintEditorUtils::AddMemberVariable(Blueprint, Flag, BoolType, bAllowed ? TEXT("true") : TEXT("false"))))
			{
				return nullptr;
			}
		}

		if (!Test.TestTrue(TEXT("Add Actor Poolable interface in Blueprint"),
				FBlueprintEditorUtils::ImplementNewInterface(Blueprint, UActorPoolable::StaticClass()->GetClassPathName())))
		{
			return nullptr;
		}

		UEdGraph* EventGraph = Blueprint->UbergraphPages.IsEmpty() ? nullptr : Blueprint->UbergraphPages[0].Get();
		if (!Test.TestTrue(TEXT("Wire Blueprint creation and activation events"), EventGraph && AddEventFlag(*EventGraph, GET_FUNCTION_NAME_CHECKED(IActorPoolable, OnPoolCreated), CreatedFlag) && AddEventFlag(*EventGraph, GET_FUNCTION_NAME_CHECKED(IActorPoolable, OnPoolAcquired), AcquiredFlag))
			|| !Test.TestTrue(TEXT("Wire Blueprint Prepare and Reset return values"),
				AddFunctionFlag(*Blueprint, GET_FUNCTION_NAME_CHECKED(IActorPoolable, PrepareForAcquire), PreparedFlag, AllowPrepareFlag)
					&& AddFunctionFlag(*Blueprint, GET_FUNCTION_NAME_CHECKED(IActorPoolable, ResetForRelease), ResetFlag, AllowResetFlag)))
		{
			return nullptr;
		}

		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
		FKismetEditorUtilities::CompileBlueprint(Blueprint);
		return Test.TestTrue(TEXT("Transient Blueprint compiles with the poolable interface"),
				   Blueprint->Status == BS_UpToDate && Blueprint->GeneratedClass && Blueprint->GeneratedClass->ImplementsInterface(UActorPoolable::StaticClass()))
			? Blueprint
			: nullptr;
	}

	bool ReadFlag(FAutomationTestBase& Test, const AActor& Actor, FName Flag)
	{
		const FBoolProperty* Property = FindFProperty<FBoolProperty>(Actor.GetClass(), Flag);
		return Test.TestNotNull(*Flag.ToString(), Property) && Property->GetPropertyValue_InContainer(&Actor);
	}

	void WriteFlag(FAutomationTestBase& Test, AActor& Actor, FName Flag, bool bValue)
	{
		const FBoolProperty* Property = FindFProperty<FBoolProperty>(Actor.GetClass(), Flag);
		if (Test.TestNotNull(*Flag.ToString(), Property))
		{
			Property->SetPropertyValue_InContainer(&Actor, bValue);
		}
	}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolBlueprintOnlyAssetTest, "ActorPool.Engine.Blueprint.BlueprintOnlyLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolBlueprintOnlyAssetTest::RunTest(const FString& Parameters)
{
	TStrongObjectPtr<UBlueprint> Blueprint(CreatePoolableBlueprint(*this));
	if (!Blueprint)
	{
		return false;
	}

	FPoolBlueprintTestWorld Fixture;
	if (!TestNotNull(TEXT("Create game world for generated Blueprint"), Fixture.World))
	{
		return false;
	}

	TStrongObjectPtr<UActorPoolProfile> Profile(NewObject<UActorPoolProfile>());
	UClass* ActorClass = Blueprint->GeneratedClass;
	Profile->ActorClass = TSoftClassPtr<AActor>(ActorClass);
	Profile->Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Profile->Options.MaxCapacity = 1;
	Profile->Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
	Profile->Options.bAllowSynchronousGrowth = true;
	const auto Acquire = [&](AActor*& Actor, FActorPoolBlueprintHandle& Lease) {
		return UActorPoolBlueprintLibrary::AcquirePooledActor(Fixture.World, ActorClass, FTransform::Identity,
			Actor, Lease, Profile.Get());
	};
	const auto Release = [&](const FActorPoolBlueprintHandle& Lease) {
		return UActorPoolBlueprintLibrary::ReleasePooledActor(Fixture.World, Lease);
	};

	AActor* Actor = nullptr;
	FActorPoolBlueprintHandle First;
	const EActorPoolAcquireError FirstError = Acquire(Actor, First);
	if (!TestEqual(FString::Printf(TEXT("Blueprint facade acquires the generated actor (actual %s)"),
					   *StaticEnum<EActorPoolAcquireError>()->GetNameStringByValue(static_cast<int64>(FirstError))),
			FirstError, EActorPoolAcquireError::None)
		|| !TestNotNull(TEXT("Acquire returned a physical actor"), Actor))
	{
		return false;
	}
	TestTrue(TEXT("Generated actor implements the interface exclusively in Blueprint"),
		Actor->Implements<UActorPoolable>() && !Cast<IActorPoolable>(Actor));
	TestTrue(TEXT("Physical creation event reached the Blueprint VM"), ReadFlag(*this, *Actor, CreatedFlag));
	TestTrue(TEXT("Prepare function reached the Blueprint VM"), ReadFlag(*this, *Actor, PreparedFlag));
	TestTrue(TEXT("Acquired event reached the Blueprint VM"), ReadFlag(*this, *Actor, AcquiredFlag));
	for (FName Flag : { CreatedFlag, PreparedFlag, AcquiredFlag, ResetFlag })
	{
		WriteFlag(*this, *Actor, Flag, false);
	}

	TestEqual(TEXT("Blueprint facade releases the first lease"), Release(First), EActorPoolReleaseResult::Released);
	TestTrue(TEXT("Release executed the Blueprint reset function"), ReadFlag(*this, *Actor, ResetFlag));
	TestFalse(TEXT("Released Blueprint lease is invalid"), UActorPoolBlueprintLibrary::IsPoolHandleValid(Fixture.World, First));

	FActorPoolBlueprintHandle Second;
	AActor* Reused = nullptr;
	if (!TestEqual(TEXT("Blueprint facade reacquires a warm actor"), Acquire(Reused, Second), EActorPoolAcquireError::None)
		|| !TestTrue(TEXT("Second lease reuses the same physical Blueprint actor"), Reused == Actor))
	{
		return false;
	}
	TestFalse(TEXT("Reuse does not rerun physical creation"), ReadFlag(*this, *Reused, CreatedFlag));
	TestTrue(TEXT("Reuse executes the Blueprint prepare function"), ReadFlag(*this, *Reused, PreparedFlag));
	TestTrue(TEXT("Reuse triggers the Blueprint acquired event"), ReadFlag(*this, *Reused, AcquiredFlag));
	TestTrue(TEXT("Reuse advances lease generation"), First.ToNative().Generation != Second.ToNative().Generation);

	WriteFlag(*this, *Reused, AllowPrepareFlag, false);
	TestEqual(TEXT("Make the actor available with its Blueprint prepare predicate set"), Release(Second),
		EActorPoolReleaseResult::Released);
	AActor* RejectedActor = Reused;
	FActorPoolBlueprintHandle RejectedHandle = Second;
	TestEqual(TEXT("Blueprint Prepare false is reported by the facade"), Acquire(RejectedActor, RejectedHandle),
		EActorPoolAcquireError::ResetFailed);
	TestNull(TEXT("Rejected preparation clears the actor output"), RejectedActor);
	TestFalse(TEXT("Rejected preparation clears the handle output"), RejectedHandle.ToNative().IsSet());

	AActor* Replacement = nullptr;
	FActorPoolBlueprintHandle Third;
	if (!TestEqual(TEXT("New physical actor can acquire with default Blueprint predicates"), Acquire(Replacement, Third),
			EActorPoolAcquireError::None)
		|| !TestNotNull(TEXT("Replacement actor"), Replacement))
	{
		return false;
	}
	WriteFlag(*this, *Replacement, AllowResetFlag, false);
	TestEqual(TEXT("Blueprint Reset false retires the actor and reports failure"), Release(Third),
		EActorPoolReleaseResult::ResetFailed);
	TestNull(TEXT("Failed reset never leaves a resolvable lease"),
		UActorPoolBlueprintLibrary::ResolvePooledActor(Fixture.World, Third));
	FActorPoolStats Stats;
	TestTrue(TEXT("Blueprint facade can snapshot the tested pool"), UActorPoolBlueprintLibrary::GetPoolStats(Fixture.World, ActorClass, Stats, Profile.Get()));
	TestEqual(TEXT("Zero active leases after both Blueprint failure paths"), Stats.Active, 0);
	return true;
}

#endif
