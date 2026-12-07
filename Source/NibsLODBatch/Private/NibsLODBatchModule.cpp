#include "Modules/ModuleManager.h"
#include "NibsLODBatchLog.h"

#if WITH_EDITOR
#include "Editor/NibsLODBatchRegistration.h"
#endif

DEFINE_LOG_CATEGORY(LogNibsLODBatch);

class FNibsLODBatchModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		UE_LOG(LogNibsLODBatch, Log, TEXT("NibsLODBatch module started"));

#if WITH_EDITOR
		NibsLODBatch::RegisterPanel();
#endif
	}

	virtual void ShutdownModule() override
	{
#if WITH_EDITOR
		NibsLODBatch::UnregisterPanel();
#endif

		UE_LOG(LogNibsLODBatch, Log, TEXT("NibsLODBatch module shutdown"));
	}
};

IMPLEMENT_MODULE(FNibsLODBatchModule, NibsLODBatch)
