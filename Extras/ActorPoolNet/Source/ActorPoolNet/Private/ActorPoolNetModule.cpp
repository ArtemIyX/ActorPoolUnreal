#include "Modules/ModuleManager.h"

class FActorPoolNetModule final : public IModuleInterface
{
public:
	bool SupportsDynamicReloading() override { return false; }
};

IMPLEMENT_MODULE(FActorPoolNetModule, ActorPoolNet)
