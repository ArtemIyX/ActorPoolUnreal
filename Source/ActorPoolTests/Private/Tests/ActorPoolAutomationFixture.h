#pragma once

#include "ActorPoolSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"

namespace ActorPool::Tests
{
class FActorPoolTestWorld
{
public:
	FActorPoolTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		if (World)
		{
			GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
			World->BeginPlay();
			// This fixture has no GameMode or GameState to dispatch actor BeginPlay.
			World->GetWorldSettings()->NotifyBeginPlay();
		}
	}

	~FActorPoolTestWorld()
	{
		if (World)
		{
			World->EndPlay(EEndPlayReason::Quit);
			World->DestroyWorld(false);
			GEngine->DestroyWorldContext(World);
		}
	}

	FActorPoolTestWorld(const FActorPoolTestWorld&) = delete;
	FActorPoolTestWorld& operator=(const FActorPoolTestWorld&) = delete;

	UActorPoolSubsystem* GetPoolSubsystem() const
	{
		return World ? World->GetSubsystem<UActorPoolSubsystem>() : nullptr;
	}

private:
	UWorld* World = nullptr;
};

inline FActorPoolDefinition MakeDefinition()
{
	FActorPoolDefinition Definition;
	Definition.ActorClass = ATargetPoint::StaticClass();
	Definition.ProfileName = TEXT("Automation");
	Definition.Options.MaxCapacity = 1;
	return Definition;
}
}
