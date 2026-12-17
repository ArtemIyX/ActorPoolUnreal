#pragma once

#include "Math/Transform.h"

class AActor;
class UClass;
class ULevel;
class UWorld;

namespace ActorPool::Lifecycle
{
	AActor* Spawn(UWorld& World, UClass& Class, ULevel* Level, const FTransform& Anchor);
}
