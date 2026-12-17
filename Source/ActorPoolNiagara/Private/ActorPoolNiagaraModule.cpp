#include "Modules/ModuleManager.h"

class FActorPoolNiagaraModule final : public IModuleInterface
{
public:
	bool SupportsDynamicReloading() override { return false; }
};

IMPLEMENT_MODULE(FActorPoolNiagaraModule, ActorPoolNiagara)
