#include <detours/detours.h>
#include <mem.h>
#include <winioctl.h>
#include <Chairloader/SemanticVersion.h>
#include <Prey/CryCore/Platform/WindowsUtils.h>
#include <Prey/CrySystem/System.h>
#include <Prey/CrySystem/File/ICryPak.h>
#include <Prey/CrySystem/CryPak.h>
#include <Prey/CryInput/IHardwareMouse.h>
#include <Prey/CryGame/Game.h>
#include <Prey/GameDll/GameStartup.h>
#include <Prey/GameDll/basiceventlistener.h>
#include <Chairloader/IChairloaderMod.h>
#include <Chairloader/IChairToPreditor.h>
#include <Chairloader/Hooks/HookTransaction.h>
#include <App/Application.h>
#include <Preditor/Main/IUserProjectSettings.h>
#include <Preditor/Main/IPreditor.h>
#include <Preditor/Viewport/IViewportWindow.h>
#include <Preditor/Viewport/IViewport.h>
#include <imgui.h>
#include "PreditorEngine.h"
#include "DebuggerConsoleOutput.h"
#include "ArkUglySteamDlcSystem.h"

#include "PreditorImGui.h"
#include "EngineSwapChainPatch.h"
#include "GameViewportPatch.h"
#include "MainWindowResizePatch.h"
#include "HardwareMousePatch.h"
#include "RendererGlobals.h"
#include "SimulationController.h"

namespace Engine
{
namespace
{

//----------------------------------------------------------------------------
// Globals
//----------------------------------------------------------------------------
PreditorEngine g_PreditorEngine;
Engine::PreditorEngine::ProgressCallback g_ProgressCallback;
Engine::PreditorEngine::InitParams g_InitParams;
DebuggerConsoleOutput g_DebuggerConsoleOutput;

//----------------------------------------------------------------------------
// SystemUserCallback
//----------------------------------------------------------------------------
class SystemUserCallback : public ISystemUserCallback
{
public:
	bool OnError(const char* szErrorString) override
	{
		if (IsDebuggerPresent())
			__debugbreak();

		int btn = ShowMessage(szErrorString, "Engine Error", MB_ABORTRETRYIGNORE | MB_ICONERROR);

		if (btn == IDABORT)
			return true; // true halts execution
		else
			return false;
	}

	bool OnSaveDocument() override { return true; }

	void OnProcessSwitch() override {}

	void OnInitProgress(const char* sProgressMsg) override {
		if (g_ProgressCallback)
			g_ProgressCallback(sProgressMsg);
	}

	void OnInit(ISystem* pSystem) override
	{
		static_cast<CSystem*>(pSystem)->SetDevMode(true);
		ModuleInitISystem(pSystem, "Preditor");
		gEnv->pLog->SetVerbosity(4);
		g_DebuggerConsoleOutput.Init();

		if (g_InitParams.minimal)
		{
			// Register fake cvars
			gEnv->pConsole->RegisterFloat("e_ViewDistMin", 0.0f, VF_NULL);
			gEnv->pConsole->RegisterFloat("e_ViewDistRatio", 0.0f, VF_NULL);
			gEnv->pConsole->RegisterFloat("e_CastShadowViewDistMin", 0.0f, VF_NULL);
			gEnv->pConsole->RegisterFloat("e_CastShadowViewDistRatio", 0.0f, VF_NULL);
			gEnv->pConsole->RegisterFloat("e_ViewDistRatioCustom", 0.0f, VF_NULL);
			gEnv->pConsole->RegisterFloat("e_ViewDistRatioDetail", 0.0f, VF_NULL);
		}
	}

	void GetMemoryUsage(ICrySizer* pSizer) override {}
};

SystemUserCallback g_SystemUserCallback;

//----------------------------------------------------------------------------
// PreditorAsMod
//----------------------------------------------------------------------------
class PreditorAsMod : public IChairloaderMod
{
public:
	// IChairloaderMod
	void GetModSdkVersion(SemanticVersion& version) override
	{
		version.m_Major = MOD_SDK_VERSION_MAJOR;
		version.m_Minor = MOD_SDK_VERSION_MINOR;
		version.m_Patch = MOD_SDK_VERSION_PATCH;
		version.m_ReleaseType = MOD_SDK_VERSION_RELEASE_TYPE;
	}

	void* QueryInterface(const char* ifaceName) override
	{
		return nullptr;
	}

	void InitSystem(const ModInitInfo& initInfo, ModDllInfo& dllInfo) override
	{
		assert(!initInfo.isHotReloading);
		dllInfo.thisStructSize = sizeof(ModDllInfo);
		dllInfo.modName = "Chairloader.Preditor";
		dllInfo.supportsHotReload = false;

		gCL = initInfo.pChair->GetChairloaderEnvironment();
		CryAssertSetGlobalFlagAddress(gCL->cl->GetAssertFlagAddress());
		ModuleInitIChairLogger("Preditor");

		RendererGlobals::InitSystem();
		MainWindowResizePatch::InitSystem();

		gPreditor->pMain->InitSystem();
	}

	void Connect(const std::vector<IChairloaderMod*>& mods) override {}

	void InitGame(bool isHotReloading) override
	{
		assert(!isHotReloading);
		g_pGame = gCL->cl->GetCGame();
		g_PreditorEngine.InitGame();
		gPreditor->pMain->InitGame();
	}

	void ShutdownGame(bool isHotUnloading) override
	{
		assert(!isHotUnloading);
		gPreditor->pMain->ShutdownGame();
		g_PreditorEngine.ShutdownGame();
	}

	void ShutdownSystem(bool isHotUnloading) override
	{
		assert(!isHotUnloading);
		gPreditor->pMain->ShutdownSystem();
		MainWindowResizePatch::ShutdownSystem();
		RendererGlobals::ShutdownSystem();
	}
};

PreditorAsMod g_PreditorAsMod;

//----------------------------------------------------------------------------
// Function pointers
//----------------------------------------------------------------------------
#ifndef MOONCRASH
auto Prey_CreateSystemInterface = PreyFunction<ISystem* (const SSystemInitParams& startupParams)>(0xDA2010);
#else
auto Prey_CreateSystemInterface = PreyFunction<ISystem* (const SSystemInitParams& startupParams)>(0xDBFCB0);
#endif
#ifndef MOONCRASH
auto Prey_CreateGameStartup = PreyFunction<CGameStartup* ()>(0x16FD6B0);
#else
auto Prey_CreateGameStartup = PreyFunction<CGameStartup* ()>(0x18216A0);
#endif

//----------------------------------------------------------------------------
// Hooks
//----------------------------------------------------------------------------
auto g_CSystem_CreateSystemVars_Hook = CSystem::FCreateSystemVars.MakeHook();
auto g_CSystem_ChangeUserPath_Hook = CSystem::FChangeUserPath.MakeHook();
auto g_CSystem_LoadConfiguration_Hook = CSystem::FLoadConfiguration.MakeHook();
auto g_CSystem_OpenBasicPaks_Hook = CSystem::FOpenBasicPaks.MakeHook();
auto g_CCryPak_OpenPackCommon_Hook = CCryPak::FOpenPackCommon.MakeHook();

void CSystem_CreateSystemVars_Hook(CSystem* const _this)
{
	g_CSystem_CreateSystemVars_Hook.InvokeOrig(_this);

	// Load files from disk first, then from PAKs
	gEnv->pConsole->GetCVar("sys_PakPriority")->Set(0);

	if (g_InitParams.minimal)
	{
		// Enable dedicated server mode
		_this->m_bDedicatedServer = true;
	}
}

void CSystem_ChangeUserPath_Hook(CSystem* const _this, const char* sUserPath)
{
	// Don't use My Games, use the path directly
	std::string path = g_InitParams.userPath.u8string();
	_this->m_env->pCryPak->SetAlias("%USER%", path.c_str(), true);
}

void CSystem_LoadConfiguration_Hook(CSystem* const _this, const char* sFilename, ILoadConfigurationEntrySink* pSink, bool allowMissing)
{
	g_CSystem_LoadConfiguration_Hook.InvokeOrig(_this, sFilename, pSink, allowMissing);

	if (!strcmp(sFilename, "system.cfg"))
	{
		// Override system.cfg params
		if (!g_InitParams.gameSdkPath.empty())
			_this->GetIConsole()->GetCVar("sys_game_folder")->Set(g_InitParams.gameSdkPath.u8string().c_str());
	}
	else if (!strcmp(sFilename, "user.cfg"))
	{
		if (gPreditor->pUserSettings)
		{
			// Disable fullscreen
			_this->m_rFullscreen->Set(0);

			// Set window size
			IUserProjectSettings* pSettings = gPreditor->pUserSettings;
			Vec2i size = pSettings->GetWindowRestoredSize();

			if (size.x != IUserProjectSettings::INVALID_SIZE && size.y != IUserProjectSettings::INVALID_SIZE)
			{
				_this->m_rWidth->Set(size.x);
				_this->m_rHeight->Set(size.y);
			}
			else
			{
				// Default to working area size of the main monitor
				RECT rc;
				if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &rc, 0))
				{
					_this->m_rWidth->Set((int)(rc.right - rc.left));
					_this->m_rHeight->Set((int)(rc.bottom - rc.top));
				}
			}
		}
	}
}

void CSystem_OpenBasicPaks_Hook(CSystem* const _this)
{
	static bool bBasicPaksLoaded = false;
	if (!bBasicPaksLoaded)
	{
		for (const fs::path& i : g_InitParams.modDirPaths)
		{
			_this->m_env->pCryPak->AddMod(i.u8string().c_str());
		}

		if (g_InitParams.loadGamePaks)
		{
			// Load all PAKs from the original GameSDK
#ifdef MOONCRASH
			std::string gameSdkPath = (g_InitParams.enginePath.GetContentRoot(GamePath::GameFlavor::Mooncrash) / "GameSDK").u8string();
#else
			std::string gameSdkPath = (g_InitParams.enginePath.GetGamePath() / "GameSDK").u8string();
#endif
			_this->m_env->pCryPak->AddMod(gameSdkPath.c_str());
			_this->m_env->pCryPak->OpenPacks((gameSdkPath + "/*.pak").c_str(), ICryPak::FLAGS_PATH_REAL, nullptr);
			_this->m_env->pCryPak->OpenPacks((gameSdkPath + "/Precache/Patch*.pak").c_str(), ICryPak::FLAGS_PATH_REAL, nullptr);
		}
	}
	bBasicPaksLoaded = true;
	g_CSystem_OpenBasicPaks_Hook.InvokeOrig(_this);
}

bool CCryPak_OpenPackCommon_Hook(CCryPak* const _this, const char* szBindRoot, const char* szFullPath, unsigned nPakFlags, IMemoryBlock* pData)
{
	if (g_InitParams.skipChairloaderPatch &&
		!strcmp(szFullPath, "gamesdk\\precache\\patch_chairloader.pak"))
	{
		// Skip Chairloader pak.
		return false;
	}

	return g_CCryPak_OpenPackCommon_Hook.InvokeOrig(_this, szBindRoot, szFullPath, nPakFlags, pData);
}

} // namespace

#ifdef MOONCRASH
// Mooncrash walks up from the executable until it finds Engine, then treats that
// directory as the game root. PreditorMooncrash.exe does not live in the game
// binaries, so Engine, GameSDK, and Localization have to sit next to the exe.
std::vector<fs::path> g_CreatedContentLinks;

bool CreateDirectoryJunction(const fs::path& linkPath, const fs::path& targetPath)
{
	if (!CreateDirectoryW(linkPath.c_str(), nullptr))
		return false;

	HANDLE handle = CreateFileW(
		linkPath.c_str(),
		GENERIC_WRITE,
		0,
		nullptr,
		OPEN_EXISTING,
		FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
		nullptr);
	if (handle == INVALID_HANDLE_VALUE)
	{
		RemoveDirectoryW(linkPath.c_str());
		return false;
	}

	std::wstring substitute = L"\\??\\" + fs::absolute(targetPath).wstring();
	std::wstring printName = fs::absolute(targetPath).wstring();
	if (substitute.size() > 0x7FFE || printName.size() > 0x7FFE)
		return false;

	USHORT substituteBytes = (USHORT)(substitute.size() * sizeof(wchar_t));
	USHORT printBytes = (USHORT)(printName.size() * sizeof(wchar_t));

	struct JunctionReparseBuffer
	{
		ULONG ReparseTag;
		USHORT ReparseDataLength;
		USHORT Reserved;
		USHORT SubstituteNameOffset;
		USHORT SubstituteNameLength;
		USHORT PrintNameOffset;
		USHORT PrintNameLength;
		WCHAR PathBuffer[1];
	};

	size_t pathBytes = substituteBytes + sizeof(wchar_t) + printBytes + sizeof(wchar_t);
	size_t totalBytes = offsetof(JunctionReparseBuffer, PathBuffer) + pathBytes;
	std::vector<char> buffer(totalBytes, 0);
	auto* data = reinterpret_cast<JunctionReparseBuffer*>(buffer.data());
	data->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
	data->SubstituteNameOffset = 0;
	data->SubstituteNameLength = substituteBytes;
	data->PrintNameOffset = (USHORT)(substituteBytes + sizeof(wchar_t));
	data->PrintNameLength = printBytes;
	data->ReparseDataLength = (USHORT)(totalBytes - FIELD_OFFSET(JunctionReparseBuffer, SubstituteNameOffset));
	memcpy(data->PathBuffer, substitute.c_str(), substituteBytes);
	memcpy(reinterpret_cast<char*>(data->PathBuffer) + data->PrintNameOffset, printName.c_str(), printBytes);

	DWORD bytesReturned = 0;
	BOOL ok = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, data, (DWORD)totalBytes, nullptr, 0, &bytesReturned, nullptr);
	CloseHandle(handle);
	if (!ok)
	{
		RemoveDirectoryW(linkPath.c_str());
		return false;
	}
	return true;
}

void EnsureMooncrashEngineRoot(const fs::path& contentRoot)
{
	wchar_t exePath[MAX_PATH] = {};
	DWORD exePathLen = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
	if (exePathLen == 0 || exePathLen >= MAX_PATH)
		throw std::runtime_error("Failed to get the Preditor executable path");

	fs::path exeDir = fs::path(exePath).parent_path();
	g_CreatedContentLinks.clear();

	for (const char* name : { "Engine", "GameSDK", "Localization" })
	{
		fs::path linkPath = exeDir / name;
		fs::path targetPath = contentRoot / name;

		if (!fs::is_directory(targetPath))
			throw std::runtime_error(std::string("Mooncrash ") + name + " folder not found: " + targetPath.u8string());

		if (fs::exists(linkPath))
		{
			DWORD attrs = GetFileAttributesW(linkPath.c_str());
			bool isReparse = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT);
			std::error_code linkError;
			std::error_code targetError;
			fs::path resolvedLink = fs::weakly_canonical(linkPath, linkError);
			fs::path resolvedTarget = fs::weakly_canonical(targetPath, targetError);
			if (!isReparse || linkError || targetError || resolvedLink != resolvedTarget)
				throw std::runtime_error(std::string(name) + " next to PreditorMooncrash.exe does not point at " + targetPath.u8string());

			// Adopt a leftover junction so shutdown can remove it from the shared Data folder.
			g_CreatedContentLinks.push_back(linkPath);
			continue;
		}

		if (!CreateDirectoryJunction(linkPath, targetPath) || !fs::is_directory(linkPath))
			throw std::runtime_error(std::string("Failed to expose the Mooncrash ") + name + " folder next to PreditorMooncrash.exe");

		g_CreatedContentLinks.push_back(linkPath);
	}
}

void RemoveMooncrashEngineRoot()
{
	for (const fs::path& linkPath : g_CreatedContentLinks)
		RemoveDirectoryW(linkPath.c_str());

	g_CreatedContentLinks.clear();
}
#endif

} // namespace Engine

IPreditorEngine* IPreditorEngine::Get() { return &Engine::g_PreditorEngine; }

void Engine::PreditorEngine::InitGame()
{
	m_pImGui = std::make_shared<PreditorImGui>();
	m_pSimulationController = std::make_unique<SimulationController>();
}

void Engine::PreditorEngine::ShutdownGame()
{
	m_pSimulationController = nullptr;
	m_pImGui = nullptr;
	Application::Get()->SetAppImGui(nullptr);
}

bool Engine::PreditorEngine::HandleKeyboardMessage(HWND hWnd, unsigned msg, uint64_t wParam, int64_t lParam)
{
	HWND hMainWnd = (HWND)gEnv->pSystem->GetHWND();
	IBasicEventListener* pBasicEventListener = &static_cast<CGameStartup*>(g_PreditorEngine.m_pGameStartup)->m_basicEventListener;
	IBasicEventListener::EAction result = IBasicEventListener::eA_Default;

	switch (msg)
	{
	case WM_SYSKEYDOWN:
		result = pBasicEventListener->OnSysKeyDown(hMainWnd, wParam, lParam);
		break;
	case WM_SYSCHAR:
		result = pBasicEventListener->OnSycChar(hMainWnd);
		break;
	case WM_SYSCOMMAND:
		result = pBasicEventListener->OnSysCommand(hMainWnd, wParam);
		break;
	case WM_HOTKEY:
		result = pBasicEventListener->OnHotKey(hMainWnd);
		break;
	}

	return result != IBasicEventListener::eA_Default;
}

void Engine::PreditorEngine::Load(const InitParams& params)
{
	if (m_hPreyDll)
		throw std::logic_error("DLL already loaded");
	m_hSystemMSWSock = nullptr;
	g_InitParams = params;

	// Load system mswsock.dll so Chairloader.Loader doesn't run
	m_hSystemMSWSock = DllHandle(LoadLibraryExA("mswsock.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), &FreeLibrary);

	// Change workdir to the engine root. Mooncrash assets live under Whiplash,
	// and the engine opens GameSDK before Start() returns.
#ifdef MOONCRASH
	fs::path contentRoot = params.enginePath.GetContentRoot(GamePath::GameFlavor::Mooncrash);
	SetCurrentDirectoryW(contentRoot.c_str());
	Engine::EnsureMooncrashEngineRoot(contentRoot);
#else
	SetCurrentDirectoryW(params.enginePath.GetGamePath().c_str());
#endif

	// Add game directory to DLL search path
#ifdef MOONCRASH
	fs::path binariesPath = params.enginePath.GetGamePath() / params.enginePath.GetMooncrashBinDir();
#else
	fs::path binariesPath = params.enginePath.GetGamePath() / params.enginePath.GetGameBinDir();
#endif
	AddDllDirectory(binariesPath.c_str());

	// Load the DLL
	fs::path dllPath = binariesPath / "PreyDll.dll";
	DllHandle hPreyDll = DllHandle(LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_USER_DIRS | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS), &FreeLibrary);

	if (!hPreyDll)
	{
		std::string err = WindowsErrorToString(::GetLastError());
		throw std::runtime_error("Failed to load PreyDll.dll\n" + err);
	}

	if (!params.minimal)
	{
		// Load Chairloader
		fs::path chairPath = binariesPath / "Chairloader.dll";
		DllHandle hChairDll = DllHandle(LoadLibraryExW(chairPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_USER_DIRS | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS), &FreeLibrary);

		if (!hChairDll)
		{
			std::string err = WindowsErrorToString(::GetLastError());
			throw std::runtime_error("Failed to load Chairloader.dll\n" + err);
		}

		// Init Preditor API
		auto pFunc = reinterpret_cast<Chair_GetPreditorAPI_Func>(GetProcAddress(hChairDll.get(), PREDITOR_API_EXPORT_FUNC_NAME));
		if (!pFunc)
			throw std::runtime_error("Chairloader.dll doesn't export " + std::string(PREDITOR_API_EXPORT_FUNC_NAME));

		int chairApiVersion = -1;
		m_pChair = pFunc(PREDITOR_API_VERSION, &chairApiVersion);

		// Validate version
		if (!m_pChair)
		{
			if (chairApiVersion != PREDITOR_API_VERSION)
			{
				throw std::runtime_error(fmt::format("Preditor API version mismatch!\nPreditor: {}\nChairloader: {}",
					PREDITOR_API_VERSION, chairApiVersion));
			}
			else
			{
				throw std::runtime_error("Chairloader returned nullptr IChairToPreditor");
			}
		}

		m_pChair->SetIPreditorToChair(this);
		m_hChairDll = std::move(hChairDll);
	}

	m_hPreyDll = std::move(hPreyDll);

	ApplyBasePatches();
	if (params.minimal)
		ApplyMinimalPatches(params);
	else
		ApplyFullPatches();
	InstallHooks();
}

bool Engine::PreditorEngine::Start(const InitParams& params)
{
	if (m_bWasEverStarted)
		std::abort();
	m_bWasEverStarted = true;

	g_ProgressCallback = params.progressCallback;

	SSystemInitParams startupParams;
	startupParams.hInstance = GetModuleHandle(0);
	startupParams.pUserCallback = &g_SystemUserCallback;
	startupParams.sLogFileName = "PreditorEngine.log";
	cry_strcpy(startupParams.szSystemCmdLine, GetCommandLineA());
	cry_strcpy(startupParams.szUserPath, params.userPath.u8string().c_str());
	cry_strcpy(startupParams.szLanguageName, "english");
	startupParams.pArkDlcSystem = CArkUglySteamDlcSystem::Instantiate();

	if (params.minimal)
	{
		startupParams.bSkipRenderer = true;
		startupParams.bSkipInput = true;
	}

	CGameStartup* pStartup = Prey_CreateGameStartup();
	HardwareMousePatch::SetIBasicEventListener(&pStartup->m_basicEventListener);
	bool initResult = pStartup->Init(startupParams);
	g_ProgressCallback = ProgressCallback();

	if (!initResult)
	{
		pStartup->Shutdown();
		return false;
	}

	m_pGameStartup = pStartup;
	::ShowCursor(1); // CGameStartup::Init calls with 0
#ifdef MOONCRASH
	SetCurrentDirectoryW(params.enginePath.GetContentRoot(GamePath::GameFlavor::Mooncrash).c_str());
#endif
	return true;
}

void Engine::PreditorEngine::Shutdown()
{
	if (m_pGameStartup)
	{
		m_pGameStartup->Shutdown();
		m_pGameStartup = nullptr;
		gEnv = nullptr;
	}

	if (m_hPreyDll)
	{
		HookTransaction ht;
		PreyFunctionSystem::RemoveHooks();
		ht.Commit();

		m_hPreyDll = nullptr;
	}

	m_hSystemMSWSock = nullptr;
#ifdef MOONCRASH
	Engine::RemoveMooncrashEngineRoot();
#endif
}

void Engine::PreditorEngine::SetAppImGui()
{
	Application::Get()->SetAppImGui(m_pImGui);
	m_pImGui->BeginFrame();
}

bool Engine::PreditorEngine::Update()
{
	if (!m_pGameStartup)
		return true;

	if (g_InitParams.minimal)
	{
		// Only update the system
		return gEnv->pSystem->Update();
	}
	else
	{
		unsigned updateFlags = m_pSimulationController->GetUpdateFlags();
		m_pSimulationController->BeginUpdate();
		int result = m_pGameStartup->Update(true, updateFlags);
		m_pSimulationController->EndUpdate();
		return result;
	}
}

ITexture* Engine::PreditorEngine::GetViewportTexture()
{
	return EngineSwapChainPatch::GetBackbuffer();
}

IChairToPreditor* Engine::PreditorEngine::GetIChairToPreditor()
{
	return m_pChair;
}

Engine::ISimulationController* Engine::PreditorEngine::GetSimController()
{
	return m_pSimulationController.get();
}

bool Engine::PreditorEngine::IsGameInputEnabled()
{
	return m_bGameInput;
}

void Engine::PreditorEngine::UpdateInputState()
{
	IViewportWindow* pVPWin = gPreditor->pViewportWindow;
	IViewport* pVP = pVPWin->GetCurrentViewport();
	EViewportInputMode mode = pVP->GetInputMode();
	m_bGameInput = mode == EViewportInputMode::Game;
	m_pImGui->SetGameInputEnabled(mode == EViewportInputMode::Game);
	HardwareMousePatch::SetWindowFocused(mode >= EViewportInputMode::ImGui);
}

bool Engine::PreditorEngine::SetGameViewportRect(ImGuiID viewportId, Vec2i min, Vec2i max)
{
	return HardwareMousePatch::SetGameViewportBounds(viewportId, min, max);
}

IChairloaderMod* Engine::PreditorEngine::GetMod()
{
	return &g_PreditorAsMod;
}

const fs::path& Engine::PreditorEngine::GetModsPath()
{
	return gPreditor->pPaths->GetModsPath();
}

bool Engine::PreditorEngine::HandleInputEvent(const SInputEvent& event)
{
	// Always pass gamepad input
	if (event.deviceType == eIDT_Gamepad)
		return false;

	IViewportWindow* pVPWin = gPreditor->pViewportWindow;
	IViewport* pVP = pVPWin ? pVPWin->GetCurrentViewport() : nullptr;
	EViewportInputMode inputMode = pVP ? pVP->GetInputMode() : EViewportInputMode::Game;

	// If need ImGui or game input, return false (not handled by Preditor).
	return !(inputMode >= EViewportInputMode::ImGui);
}

bool Engine::PreditorEngine::HandleInputEventPreGame(const SInputEvent& event)
{
	// Always pass gamepad input
	if (event.deviceType == eIDT_Gamepad)
		return false;

	IViewportWindow* pVPWin = gPreditor->pViewportWindow;
	IViewport* pVP = pVPWin ? pVPWin->GetCurrentViewport() : nullptr;
	EViewportInputMode inputMode = pVP ? pVP->GetInputMode() : EViewportInputMode::Game;

	// If game input enabled, return false (not handled by Preditor)/
	return inputMode != EViewportInputMode::Game;
}

void Engine::PreditorEngine::ApplyBasePatches()
{
	// Init function system
	PreyFunctionSystem::Init((uintptr_t)m_hPreyDll.get());

	g_CSystem_CreateSystemVars_Hook.SetHookFunc(&CSystem_CreateSystemVars_Hook);
	g_CSystem_ChangeUserPath_Hook.SetHookFunc(&CSystem_ChangeUserPath_Hook);
	g_CSystem_LoadConfiguration_Hook.SetHookFunc(&CSystem_LoadConfiguration_Hook);
	g_CSystem_OpenBasicPaks_Hook.SetHookFunc(&CSystem_OpenBasicPaks_Hook);
	g_CCryPak_OpenPackCommon_Hook.SetHookFunc(&CCryPak_OpenPackCommon_Hook);
}

void Engine::PreditorEngine::ApplyFullPatches()
{
	PreditorImGui::InitHooks();
	EngineSwapChainPatch::InitHooks();
	GameViewportPatch::InitHooks();
	MainWindowResizePatch::InitHooks();
	HardwareMousePatch::InitHooks();

	uint8_t* dllBase = (uint8_t*)m_hPreyDll.get();

	// CD3D9Renderer::ChangeResolution: Remove log when resizing the viewport
#ifndef MOONCRASH
	mem::Nop(dllBase + 0xF2259D, 0xF225A0 - 0xF2259D); // Changing resolution...
	mem::Nop(dllBase + 0xF22D91, 0xF22D94 - 0xF22D91); // Window resolution: %dx%dx%d (%s)
	mem::Nop(dllBase + 0xF22DB3, 0xF22DB6 - 0xF22DB3); // Render resolution: %dx%d
#else
	mem::Nop(dllBase + 0xF3E8BD, 0xF3E8C0 - 0xF3E8BD); // Changing resolution...
	mem::Nop(dllBase + 0xF3F0B1, 0xF3F0B4 - 0xF3F0B1); // Window resolution: %dx%dx%d (%s)
	mem::Nop(dllBase + 0xF3F0D3, 0xF3F0D6 - 0xF3F0D3); // Render resolution: %dx%d
#endif

	// CSystem::Update: Remove FPS throttling when window is unfocused
	// Jump displacement differs between Prey and Mooncrash.
#ifndef MOONCRASH
	uint8_t throttlePatch[] = { 0xE9, 0xFE, 0x00 };
	mem::Patch(dllBase + 0xDC8C9E, throttlePatch, 3);
#else
	// jne displacement is 0x110, so a 3-byte jmp would keep the next byte and jump into unrelated code.
	uint8_t throttlePatch[] = { 0xE9, 0x11, 0x01, 0x00, 0x00, 0x90 };
	mem::Patch(dllBase + 0xDE5D67, throttlePatch, sizeof(throttlePatch));
#endif

	// CCryAction::PostUpdate: Remove p3DEngine->PrepareOcclusion calls because SceneViewport changes the camera
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x5C6AA7, 0x5C6AAA - 0x5C6AA7);
	mem::Nop(dllBase + 0x5C6C50, 0x5C6C53 - 0x5C6C50);
#else
	mem::Nop(dllBase + 0x5DFDF7, 0x5DFDFA - 0x5DFDF7);
	mem::Nop(dllBase + 0x5DFFA0, 0x5DFFA3 - 0x5DFFA0);
#endif

	// ArkGame::Update: Remove screen fade in (call to pRenderer->Draw2dImage)
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x1170D9E, 0x1170DA4 - 0x1170D9E);
#else
	mem::Nop(dllBase + 0x11EA2D3, 0x11EA2D9 - 0x11EA2D3);
#endif

	// CActionGame::OnEditorSetGameMode: Remove IFlashUI::Reload (hides HUD for some reason)
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x5AF312, 0x5AF315 - 0x5AF312);
#else
	mem::Nop(dllBase + 0x5C89D2, 0x5C89D5 - 0x5C89D2);
#endif

	// CGame::EditorResetGame
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x16CFCFD, 0x16CFD02 - 0x16CFCFD); // Remove ArkNpcGameEffectManager::Reset call (causes a purecall crash when spawning NPCs)
	mem::Nop(dllBase + 0x16CFCDD, 0x16CFCE2 - 0x16CFCDD); // Remove ArkNpcAreaManager::Reset call (causes a crash somewhere in nav system)
	// mem::Nop(dllBase + 0x16CFD95, 0x16CFD9A - 0x16CFD95); // Remove CArkGlooIslandNavLinkManager::Reset call (causes a different crash somewhere in nav system)
#else
	mem::Nop(dllBase + 0x17F3708, 0x17F370D - 0x17F3708); // Remove ArkNpcGameEffectManager::Reset call
	mem::Nop(dllBase + 0x17F36E8, 0x17F36ED - 0x17F36E8); // Remove ArkNpcAreaManager::Reset call
#endif
}

void Engine::PreditorEngine::ApplyMinimalPatches(const InitParams& params)
{
	uint8_t* dllBase = (uint8_t*)m_hPreyDll.get();

	// CSystem::Init: Disable CHardwareMouse
	uint8_t byte = 0xEB;
#ifndef MOONCRASH
	mem::Patch(dllBase + 0xDD41E8, &byte, 1);
#else
	mem::Patch(dllBase + 0xDF1321, &byte, 1);
#endif

	// CSystem::Update: nop pRenderer->GetPixelAspectRatio
#ifndef MOONCRASH
	mem::Nop(dllBase + 0xDC8E4A, 0x40);
#else
	mem::Nop(dllBase + 0xDE5F2A, 0x40);
#endif

	// CSystem::Init: Disable CSharedFlashPlayerResources::Init
#ifndef MOONCRASH
	mem::Nop(dllBase + 0xDD3D63, 0x1A);
#else
	mem::Nop(dllBase + 0xDF0E93, 0x1A);
#endif

	// CSystem::Init: Init ScriptSystem without renderer
#ifndef MOONCRASH
	mem::Nop(dllBase + 0xDD4689, 0x1A);
#else
	mem::Nop(dllBase + 0xDF17FF, 0x1A);
#endif

	// CGameStartup::Init: Remove SetWindowLongPtrA call
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x1739C32, 0x1A);
#else
	mem::Nop(dllBase + 0x1860AAC, 0x1A);
#endif

	// OnHFOVChanged: Nop the whole thing until ret
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x16F8CB0, 0x11D);
#else
	mem::Nop(dllBase + 0x181CC30, 0x11D);
#endif

	// CGame::Init: Skip CUIManager
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x16D0B2A, 0x14);
	mem::Nop(dllBase + 0x16D0B4B, 0x05);
#else
	mem::Nop(dllBase + 0x17F45FC, 0x14);
	mem::Nop(dllBase + 0x17F461D, 0x05);
#endif

	// CGame::Init
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x16D0C93, 0x03);	// Skip CGame::LoadActionMaps
	mem::Nop(dllBase + 0x16D0E39, 0x05);	// Skip ArkGame::Init
#else
	mem::Nop(dllBase + 0x17F4764, 0x03);	// Skip CGame::LoadActionMaps
	mem::Nop(dllBase + 0x17F4912, 0x05);	// Skip ArkGame::Init
	// ArkGame::Shutdown reads a pointer that ArkGame::Init sets. Prey checks it for null; Mooncrash does not.
	{
		uint8_t shutdownRet = 0xC3;
		mem::Patch(dllBase + 0x11E9C80, &shutdownRet, 1);
	}
#endif

	// CGame::InitGameType: Remove pHardwareMouse calls
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x16D1A0C, 0x16D1A12 - 0x16D1A0C);
	mem::Nop(dllBase + 0x16D1CB7, 0x16D1CBD - 0x16D1CB7);
#else
	mem::Nop(dllBase + 0x17F52FC, 0x17F5302 - 0x17F52FC);
	mem::Nop(dllBase + 0x17F55A7, 0x17F55AD - 0x17F55A7);
#endif

	// CGame::InitGameType: Remove p3DEngine call
	uint8_t opcode_ret = 0xC3;
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x16D1D47, 0x16D1D4A - 0x16D1D47);
	mem::Patch(dllBase + 0x16D1D54, &opcode_ret, 1);
#else
	mem::Nop(dllBase + 0x17F5637, 0x17F563A - 0x17F5637);
	mem::Patch(dllBase + 0x17F5644, &opcode_ret, 1);
#endif

	// ArkGame::CompleteInit: Don't do anything
#ifndef MOONCRASH
	mem::Patch(dllBase + 0x116CE30, &opcode_ret, 1);
#else
	mem::Patch(dllBase + 0x11E5F10, &opcode_ret, 1);
#endif

	// CLevelSystem::OnLoadingProgress Remove p3DEngine call
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x356F49, 0x356F52 - 0x356F49);
#else
	mem::Nop(dllBase + 0x371759, 0x371762 - 0x371759);
#endif

	// CCryAction::CompleteInit
#ifndef MOONCRASH
	mem::Nop(dllBase + 0x5BDEF7, 0x5BDF0B - 0x5BDEF7); // Remove CMaterialEffects
	mem::Nop(dllBase + 0x5BE020, 0x5BE039 - 0x5BE020); // Remove p3DEngine->GetMaterialManager
	mem::Nop(dllBase + 0x5BE07C, 0x5BE07E - 0x5BE07C); // Skip a bunch of code
#else
	mem::Nop(dllBase + 0x5D7687, 0x5D769B - 0x5D7687); // Remove CMaterialEffects
	mem::Nop(dllBase + 0x5D77B0, 0x5D77C9 - 0x5D77B0); // Remove p3DEngine->GetMaterialManager
	mem::Nop(dllBase + 0x5D780C, 0x5D780E - 0x5D780C); // Skip a bunch of code
#endif

#ifndef MOONCRASH
	mem::Nop(dllBase + 0x49DD5A, 0x49DD5F - 0x49DD5A); // skip game:start node constructor
	mem::Nop(dllBase + 0x49DD70, 0x49DD79 - 0x49DD70); // skip game:start node constructor

	mem::Nop(dllBase + 0x179447B, 0x1794480 - 0x179447B); // skip CTacticalScanNode Hud Event Register Call

	mem::Nop(dllBase + 0x11C92D1, 0x11C9300 - 0x11C92D1); // skip CArkFlowNodeMimicPlayerEvent UI Calls
#else
	mem::Nop(dllBase + 0x4B6FCA, 0x4B6FCF - 0x4B6FCA); // skip game:start node constructor
	mem::Nop(dllBase + 0x4B6FE0, 0x4B6FE9 - 0x4B6FE0); // skip game:start node constructor

	mem::Nop(dllBase + 0x18BADCB, 0x18BADD0 - 0x18BADCB); // skip CTacticalScanNode Hud Event Register Call

	mem::Nop(dllBase + 0x124AD11, 0x124AD40 - 0x124AD11); // skip CArkFlowNodeMimicPlayerEvent UI Calls
#endif

	if (params.caseSensitivePaks)
	{
		// ZipDir::CacheFactory::BuildFileEntryMap: Remove tolower call
		// This will break opening files in paks by name.
		uint8_t toLowerPatch[] = { 0x89, 0xC8 }; // mov eax, ecx
#ifndef MOONCRASH
		mem::Nop(dllBase + 0xE42A43, 0xE42A49 - 0xE42A43);
		mem::Patch(dllBase + 0xE42A43, toLowerPatch, std::size(toLowerPatch));
#else
		mem::Nop(dllBase + 0xE5F0A3, 0xE5F0A9 - 0xE5F0A3);
		mem::Patch(dllBase + 0xE5F0A3, toLowerPatch, std::size(toLowerPatch));
#endif
	}
}

void Engine::PreditorEngine::InstallHooks()
{
	HookTransaction ht;
	PreyFunctionSystem::InstallHooks();
	ht.Commit();
}
