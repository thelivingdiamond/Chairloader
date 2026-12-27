#include <Prey/CrySystem/Ark/IArkDlcSystem.h>
#include "ArkUglySteamDlcSystem.h"

static_assert(sizeof(Engine::CArkUglySteamDlcSystem) == 232);

#ifndef MOONCRASH
static PreyPointer g_CArkSteamDlcSystem_vftable(0x1C745E0);
#else
static PreyPointer g_CArkSteamDlcSystem_vftable(0x1DAC5C8);
#endif

Engine::CArkUglySteamDlcSystem::CArkUglySteamDlcSystem() = default;
Engine::CArkUglySteamDlcSystem::~CArkUglySteamDlcSystem() = default;

IArkDlcSystem* Engine::CArkUglySteamDlcSystem::Instantiate()
{
	CArkUglySteamDlcSystem* ptr = new CArkUglySteamDlcSystem();
	ptr->vftable = g_CArkSteamDlcSystem_vftable.GetVoidPtr();
	return std::launder(reinterpret_cast<IArkDlcSystem*>(ptr));
}
