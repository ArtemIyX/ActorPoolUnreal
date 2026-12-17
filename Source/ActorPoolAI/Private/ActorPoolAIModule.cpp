#include "Modules/ModuleManager.h"

class FActorPoolAIModule final : public IModuleInterface
{
public:
	bool SupportsDynamicReloading() override { return false; }
};

IMPLEMENT_MODULE(FActorPoolAIModule, ActorPoolAI)
