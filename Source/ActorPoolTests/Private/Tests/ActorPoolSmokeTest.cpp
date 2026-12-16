#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "Modules/ModuleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolSmokeTest, "ActorPool.Unit.Smoke",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolSmokeTest::RunTest(const FString& Parameters)
{
	return TestTrue(TEXT("ActorPool runtime module is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("ActorPool")));
}

#endif
