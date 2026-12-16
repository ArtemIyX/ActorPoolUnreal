#include "Misc/AutomationTest.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolProfile.h"
	#include "ActorPoolable.h"
	#include "Components/SphereComponent.h"
	#include "EdGraph/EdGraph.h"
	#include "EdGraphSchema_K2.h"
	#include "Engine/Blueprint.h"
	#include "Engine/SCS_Node.h"
	#include "Engine/SimpleConstructionScript.h"
	#include "HAL/FileManager.h"
	#include "HAL/PlatformMisc.h"
	#include "K2Node_Event.h"
	#include "K2Node_FunctionEntry.h"
	#include "K2Node_FunctionResult.h"
	#include "K2Node_VariableSet.h"
	#include "Kismet2/BlueprintEditorUtils.h"
	#include "Kismet2/KismetEditorUtilities.h"
	#include "Misc/PackageName.h"
	#include "Misc/Paths.h"
	#include "UObject/SavePackage.h"
	#include "UObject/UnrealType.h"

namespace ActorPool::Tests
{
	namespace
	{
		constexpr const TCHAR* TriggerPackage = TEXT("/ActorPool/Examples/BP_PooledTrigger");
		constexpr const TCHAR* LocalPackage = TEXT("/ActorPool/Examples/DA_PooledTrigger_Local");
		constexpr const TCHAR* ServerPackage = TEXT("/ActorPool/Examples/DA_PooledTrigger_ServerOnly");
		const FName ActiveFlag(TEXT("ActiveForLease"));

		FString ExampleObjectPath(const TCHAR* PackageName)
		{
			return FString::Printf(TEXT("%s.%s"), PackageName, *FPackageName::GetLongPackageAssetName(PackageName));
		}

		FString ExampleFilename(const TCHAR* PackageName)
		{
			return FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
		}

		bool SaveExample(UObject& Asset, const TCHAR* PackageName)
		{
			const FString Filename = ExampleFilename(PackageName);
			FSavePackageArgs Arguments;
			Arguments.TopLevelFlags = RF_Public | RF_Standalone;
			return IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true)
				&& UPackage::SavePackage(Asset.GetOutermost(), &Asset, *Filename, Arguments);
		}

		UK2Node_VariableSet* AddActiveFlagSetter(UEdGraph& Graph, bool bActive)
		{
			FGraphNodeCreator<UK2Node_VariableSet> Creator(Graph);
			UK2Node_VariableSet* Setter = Creator.CreateNode();
			Setter->VariableReference.SetSelfMember(ActiveFlag);
			Setter->NodePosX = 380;
			Creator.Finalize();
			UEdGraphPin* Pin = Setter->FindPin(ActiveFlag, EGPD_Input);
			if (!Pin)
			{
				return nullptr;
			}
			Graph.GetSchema()->TrySetDefaultValue(*Pin, bActive ? TEXT("true") : TEXT("false"));
			return Setter;
		}

		bool Link(UEdGraph& Graph, UEdGraphPin* From, UEdGraphPin* To)
		{
			return From && To && Graph.GetSchema()->TryCreateConnection(From, To);
		}

		bool WireInactiveFunction(UBlueprint& Blueprint, FName FunctionName)
		{
			UEdGraph* Graph = FindObject<UEdGraph>(&Blueprint, *FunctionName.ToString());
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
			UEdGraphPin* ReturnValue = Results[0]->FindPin(UEdGraphSchema_K2::PN_ReturnValue);
			UK2Node_VariableSet* Setter = AddActiveFlagSetter(*Graph, false);
			if (!Then || !ReturnValue || !Setter)
			{
				return false;
			}

			Results[0]->NodePosX = 760;
			Graph->GetSchema()->TrySetDefaultValue(*ReturnValue, TEXT("true"));
			Graph->GetSchema()->BreakPinLinks(*Then, true);
			return Link(*Graph, Then, Setter->FindPin(UEdGraphSchema_K2::PN_Execute))
				&& Link(*Graph, Setter->FindPin(UEdGraphSchema_K2::PN_Then), Results[0]->FindPin(UEdGraphSchema_K2::PN_Execute));
		}

		bool WireAcquiredEvent(UEdGraph& Graph)
		{
			FGraphNodeCreator<UK2Node_Event> Creator(Graph);
			UK2Node_Event* Event = Creator.CreateNode();
			Event->EventReference.SetExternalMember(GET_FUNCTION_NAME_CHECKED(IActorPoolable, OnPoolAcquired), UActorPoolable::StaticClass());
			Event->bOverrideFunction = true;
			Event->NodePosY = 500;
			Creator.Finalize();

			UK2Node_VariableSet* Setter = AddActiveFlagSetter(Graph, true);
			if (!Setter)
			{
				return false;
			}
			Setter->NodePosY = Event->NodePosY;
			return Link(Graph, Event->FindPin(UEdGraphSchema_K2::PN_Then), Setter->FindPin(UEdGraphSchema_K2::PN_Execute));
		}

		UBlueprint* BuildTriggerExample()
		{
			UPackage* Package = CreatePackage(TriggerPackage);
			UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package,
				FName(FPackageName::GetLongPackageAssetName(TriggerPackage)), BPTYPE_Normal);
			if (!Blueprint || Blueprint->UbergraphPages.IsEmpty() || !Blueprint->SimpleConstructionScript)
			{
				return nullptr;
			}

			USCS_Node* SphereNode = Blueprint->SimpleConstructionScript->CreateNode(USphereComponent::StaticClass(), TEXT("TriggerSphere"));
			USphereComponent* Sphere = SphereNode ? Cast<USphereComponent>(SphereNode->ComponentTemplate) : nullptr;
			if (!Sphere)
			{
				return nullptr;
			}
			Sphere->InitSphereRadius(24.0f);
			Sphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Sphere->SetCollisionObjectType(ECC_WorldDynamic);
			Sphere->SetCollisionResponseToAllChannels(ECR_Ignore);
			Sphere->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
			Sphere->SetGenerateOverlapEvents(true);
			Blueprint->SimpleConstructionScript->AddNode(SphereNode);

			FEdGraphPinType BoolType;
			BoolType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
			if (!FBlueprintEditorUtils::AddMemberVariable(Blueprint, ActiveFlag, BoolType, TEXT("false"))
				|| !FBlueprintEditorUtils::ImplementNewInterface(Blueprint, UActorPoolable::StaticClass()->GetClassPathName())
				|| !WireInactiveFunction(*Blueprint, GET_FUNCTION_NAME_CHECKED(IActorPoolable, PrepareForAcquire))
				|| !WireInactiveFunction(*Blueprint, GET_FUNCTION_NAME_CHECKED(IActorPoolable, ResetForRelease))
				|| !WireAcquiredEvent(*Blueprint->UbergraphPages[0]))
			{
				return nullptr;
			}

			FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
			return Blueprint->Status == BS_UpToDate ? Blueprint : nullptr;
		}

		UActorPoolProfile* BuildProfileExample(const TCHAR* PackageName, UClass* ActorClass, EActorPoolNetworkMode NetworkMode)
		{
			UPackage* Package = CreatePackage(PackageName);
			const FName AssetName(FPackageName::GetLongPackageAssetName(PackageName));
			UActorPoolProfile* Profile = NewObject<UActorPoolProfile>(Package, AssetName, RF_Public | RF_Standalone);
			Profile->ActorClass = TSoftClassPtr<AActor>(ActorClass);
			Profile->ProfileName = AssetName;
			Profile->Options.Lifecycle = EActorPoolLifecycleTier::Managed;
			Profile->Options.MaxCapacity = 8;
			Profile->Options.PrewarmCount = 2;
			Profile->Options.NetworkMode = NetworkMode;
			return Profile;
		}

		bool WriteExamples(FAutomationTestBase& Test)
		{
			for (const TCHAR* Package : { TriggerPackage, LocalPackage, ServerPackage })
			{
				if (!Test.TestFalse(TEXT("Refusing to overwrite an existing example package"),
						IFileManager::Get().FileExists(*ExampleFilename(Package))))
				{
					return false;
				}
			}
			UBlueprint* Blueprint = BuildTriggerExample();
			if (!Test.TestNotNull(TEXT("Compile the poolable sample Blueprint"), Blueprint)
				|| !Test.TestTrue(TEXT("Save the poolable sample Blueprint"), SaveExample(*Blueprint, TriggerPackage)))
			{
				return false;
			}

			UActorPoolProfile* Local = BuildProfileExample(LocalPackage, Blueprint->GeneratedClass, EActorPoolNetworkMode::Local);
			UActorPoolProfile* Server = BuildProfileExample(ServerPackage, Blueprint->GeneratedClass, EActorPoolNetworkMode::ServerOnly);
			return Test.TestTrue(TEXT("Save the local profile sample"), SaveExample(*Local, LocalPackage))
				&& Test.TestTrue(TEXT("Save the server-only profile sample"), SaveExample(*Server, ServerPackage));
		}
	} // namespace

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolExampleAssetsTest, "ActorPool.Engine.Examples.LoadAndReuse",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolExampleAssetsTest::RunTest(const FString& Parameters)
	{
		if (FPlatformMisc::GetEnvironmentVariable(TEXT("ACTORPOOL_WRITE_EXAMPLES")) == TEXT("1") && !WriteExamples(*this))
		{
			return false;
		}

		UActorPoolProfile* Local = LoadObject<UActorPoolProfile>(nullptr, *ExampleObjectPath(LocalPackage));
		UActorPoolProfile* Server = LoadObject<UActorPoolProfile>(nullptr, *ExampleObjectPath(ServerPackage));
		if (!TestNotNull(TEXT("Load the mounted local example profile"), Local)
			|| !TestNotNull(TEXT("Load the mounted server-only example profile"), Server))
		{
			return false;
		}

		UClass* Class = Local->ActorClass.LoadSynchronous();
		if (!TestTrue(TEXT("Both saved profiles resolve the same runtime Blueprint class"), Class && Server->ActorClass.LoadSynchronous() == Class)
			|| !TestTrue(TEXT("Saved class implements Actor Poolable in Blueprint"), Class->ClassGeneratedBy && Class->ImplementsInterface(UActorPoolable::StaticClass())))
		{
			return false;
		}
		TestEqual(TEXT("Local sample mode"), Local->Options.NetworkMode, EActorPoolNetworkMode::Local);
		TestEqual(TEXT("Server-only sample mode"), Server->Options.NetworkMode, EActorPoolNetworkMode::ServerOnly);

		FActorPoolTestWorld Fixture;
		UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
		const FBoolProperty* Active = FindFProperty<FBoolProperty>(Class, ActiveFlag);
		if (!TestNotNull(TEXT("Game world subsystem"), Service) || !TestNotNull(TEXT("Saved Blueprint lease flag"), Active))
		{
			return false;
		}
		const FActorPoolRegistrationResult LocalPool = Service->RegisterPool(*Local);
		const FActorPoolRegistrationResult ServerPool = Service->RegisterPool(*Server);
		if (!TestTrue(TEXT("Sample profiles register as distinct pools"), LocalPool.Succeeded() && ServerPool.Succeeded() && LocalPool.Id != ServerPool.Id)
			|| !TestEqual(TEXT("Prewarm both profile-backed pools"), Service->PrewarmImmediate(LocalPool.Id, 1) + Service->PrewarmImmediate(ServerPool.Id, 1), 2))
		{
			return false;
		}

		const FActorPoolAcquireResult First = Service->Acquire(LocalPool.Id, {});
		if (!TestTrue(TEXT("Acquire saved Blueprint actor from the local profile"), First.Succeeded()))
		{
			return false;
		}
		TestTrue(TEXT("Saved Blueprint marks itself active on acquire"), Active->GetPropertyValue_InContainer(First.Actor));
		TestEqual(TEXT("Release the local sample"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed),
			EActorPoolReleaseResult::Released);
		TestFalse(TEXT("Saved Blueprint clears its lease state on release"), Active->GetPropertyValue_InContainer(First.Actor));
		const FActorPoolAcquireResult Second = Service->Acquire(LocalPool.Id, {});
		TestTrue(TEXT("Same saved actor is reusable"), Second.Succeeded() && Second.Actor == First.Actor);
		TestNull(TEXT("Delayed work using the old handle cannot resolve the reused actor"), Service->Resolve(First.Handle));
		const FActorPoolAcquireResult ServerActor = Service->Acquire(ServerPool.Id, {});
		TestTrue(TEXT("Server-only profile issues a nonreplicated actor on authority"), ServerActor.Succeeded() && !ServerActor.Actor->GetIsReplicated());
		return true;
	}
} // namespace ActorPool::Tests

#endif
