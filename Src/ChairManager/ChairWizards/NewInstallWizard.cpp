#include <Manager/GamePath.h>
#include <Manager/PreditorFiles.h>
#include <WinShell/WinShell.h>
#include <Wizard/ProgressWizardStage.h>
#include <Wizard/WizardManager.h>
#include <Wizard/WizardStage.h>
#include <Prey/CryCore/Platform/WindowsUtils.h>
#include "ChairWizards/NewInstallWizard.h"
#include "ChairManager.h"
#include "GameVersion.h"
#include "PreyFilesPatchTask.h"

namespace
{

void ShowPatchWarning(bool isFinal)
{
    ImGui::TextColored(ImColor(255, 255, 0), isFinal ? "Final Warning: " : "Warning: ");
    ImGui::TextWrapped("Patching the game will turn your version of the game into an Epic Games Store version. "
        "Steam/GOG achievements will continue to work. Xbox Game Pass/MS Store achievements will be disabled.");
}

void RunPreditorExtract(const char* exeName, const fs::path& gamePath, const fs::path& outPath, bool mooncrash,
    const std::function<void(const std::string&)>& log)
{
    fs::remove_all(outPath);
    fs::create_directories(outPath);

    STARTUPINFOW startupInfo = { sizeof(STARTUPINFOW) };
    PROCESS_INFORMATION processInfo = {};
    std::string cmdLine = mooncrash
        ? fmt::format("{} --extract --mooncrash --game-path \"{}\" --output-path \"{}\"", exeName, gamePath.u8string(), outPath.u8string())
        : fmt::format("{} --extract --game-path \"{}\" --output-path \"{}\"", exeName, gamePath.u8string(), outPath.u8string());
    std::wstring wideCmdLine;
    Unicode::Convert(wideCmdLine, cmdLine);

    bool result = CreateProcessW(
        nullptr,
        wideCmdLine.data(),
        nullptr,
        nullptr,
        false,
        0,
        nullptr,
        nullptr,
        &startupInfo,
        &processInfo
    );

    if (!result)
    {
        log(fmt::format("Last Windows error: {}", WindowsErrorToString(GetLastError())));
        throw std::runtime_error("CreateProcessW failed");
    }

    WaitForSingleObject(processInfo.hProcess, INFINITE);

    DWORD exitCode = -1;
    if (!GetExitCodeProcess(processInfo.hProcess, &exitCode))
        throw std::runtime_error("GetExitCodeProcess failed");

    log(fmt::format("{} exit code: {}", exeName, exitCode));

    CloseHandle(processInfo.hProcess);
    CloseHandle(processInfo.hThread);

    if (exitCode != 0)
        throw std::runtime_error(fmt::format("{} failed with code {}", exeName, exitCode));

    if (!fs::exists(outPath / PREDITOR_FILES_EXTRACTED))
        throw std::runtime_error(fmt::format("{} was not found. Extraction failed.", PREDITOR_FILES_EXTRACTED));
}

class GamePathStage : public WizardStage
{
public:
    GamePathStage(WizardManager* pMgr) : WizardStage("Game Path")
    {
        m_pMgr = pMgr;
        SetGamePath(ChairManager::Get().GetGamePath());
    }

    void SetGamePath(const fs::path& path)
    {
        fs::path gamePath = path.lexically_normal();
        std::string pathStr = gamePath.u8string();
        snprintf(m_PathInput, sizeof(m_PathInput), "%s", pathStr.c_str());
        ValidatePath();
    }

    virtual void ShowContent() override
    {
        ImGui::Text(R"(Select the Prey game folder.)");
        ImGui::PushItemWidth(500);
        if (ImGui::InputText("##path", m_PathInput, sizeof(m_PathInput), 0))
            ValidatePath();
        ImGui::PopItemWidth();
        ImGui::SameLine();

        if (ImGui::Button("Browse..."))
        {
            WinShell::DialogOptions opts;
            opts.title = "Choose the Prey game folder...";
            opts.flags |= WinShell::FL_PICK_FOLDERS;
            WinShell::ImShowFileOpenDialog("GamePathDialog", opts);
        }

        WinShell::DialogResult dialogResult;

        if (WinShell::ImUpdateFileOpenDialog("GamePathDialog", &dialogResult))
        {
            if (dialogResult.isOk)
            {
                std::string filePathName = dialogResult.filePath.u8string();
                snprintf(m_PathInput, sizeof(m_PathInput), "%s", filePathName.c_str());
                ValidatePath();
            }
        }

        if (!m_ValidationError.empty())
            ImGui::TextColored(ImColor(255, 0, 0), "%s", m_ValidationError.c_str());

        if (m_IsValid)
        {
            ImGui::NewLine();
            ImGui::Text("Game path: %s", m_GamePath.GetGamePath().u8string().c_str());
            ImGui::Text("Platform: %s", m_GamePath.GetGamePlatformString());
            if (m_GamePath.HasMooncrash())
                ImGui::Text("Mooncrash: found under Whiplash");
        }
    }

    virtual bool CanContinue() override { return m_IsValid; }

    virtual bool CanReturn() override { return false; }

    virtual bool TryContinue() override
    {
        ChairManager::Get().SetGamePathFromWizard(m_Path);

        // Once path is set, need to restart the wizard.
        // This will refresh all steps that depend on path
        m_pMgr->Reset();
        return true;
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        std::promise<bool> promise;
        promise.set_value(m_IsValid);
        return promise.get_future();
    }

private:
    WizardManager* m_pMgr = nullptr;
    bool m_IsValid = false;
    char m_PathInput[260] = {};
    std::string m_ValidationError;
    fs::path m_Path;
    GamePath m_GamePath;

    void ValidatePath()
    {
        m_IsValid = false;
        m_ValidationError.clear();
        m_Path.clear();

        fs::path exePath = fs::u8path(m_PathInput);
        if (exePath.empty())
            return;

        if (GamePath::ValidateGamePath(exePath))
        {
            // Allow the input of game path instead of exe path
            m_Path = GamePath::ResolveGameRoot(exePath);
            m_IsValid = m_GamePath.TrySetGamePath(m_Path, &m_ValidationError);
            return;
        }

        m_IsValid = GamePath::ValidateExePath(exePath, &m_ValidationError);

        if (m_IsValid)
        {
            m_Path = GamePath::ExePathToGamePath(exePath);
            m_IsValid = m_GamePath.TrySetGamePath(m_Path, &m_ValidationError);
        }
    }
};

class WelcomeStage : public WizardStage
{
public:
    WelcomeStage() : WizardStage("Welcome")
    {
    }

    virtual void ShowContent() override
    {
        if (VersionCheck::getInstalledChairloaderVersion().valid() &&
            VersionCheck::getPackagedChairloaderVersion() > VersionCheck::getInstalledChairloaderVersion())
        {
            ImGui::TextWrapped("Current Installed Version: %s", VersionCheck::getInstalledChairloaderVersion().String().c_str());
            ImGui::TextWrapped("Available Version: %s", VersionCheck::getPackagedChairloaderVersion().String().c_str());
            ImGui::NewLine();
            ImGui::TextWrapped("Chairloader has been updated to a new version. The latest version will now be installed.");
            ImGui::NewLine();
        }
        else
        {
            ImGui::TextWrapped("Before using the Mod Manager, the game needs to be modified to add support "
                "for code mods and game scripts must be extracted.");
            ImGui::NewLine();
            ImGui::TextWrapped("It will be done automatically in the following steps.");
            ImGui::NewLine();

            bool hasMooncrash = ChairManager::Get().GetGamePathUtil().HasMooncrash();
            ImGui::Text(hasMooncrash
                ? "\t1) Check if your version of Prey and Mooncrash is supported"
                : "\t1) Check if your version of Prey is supported");
            ImGui::Text("\t2) Patch the game DLL files for Chairloader, if necessary");
            ImGui::Text(hasMooncrash
                ? "\t3) Install Chairloader files for Prey and Mooncrash"
                : "\t3) Install Chairloader files");
            ImGui::Text("\t4) Extract script files from the installed game");
            ImGui::NewLine();

            ShowPatchWarning(false);
        }
    }
};

class VersionCheckStage : public WizardStage
{
public:
    VersionCheckStage(GameVersion* pGameVersion, GameVersion* pMooncrashVersion) : WizardStage("Version Check")
    {
        m_pGameVersion = pGameVersion;
        m_pMooncrashVersion = pMooncrashVersion;
    }

    virtual void Reset() override
    {
        m_pGameVersion->CheckAgain();
        if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
            m_pMooncrashVersion->CheckAgain();
    }

    virtual void ShowContent() override
    {
        ImGui::TextWrapped(ChairManager::Get().GetGamePathUtil().HasMooncrash()
            ? "Currently Chairloader only works with one specific version of Prey and Mooncrash."
            : "Currently Chairloader only works with one specific version of Prey.");
        ImGui::TextWrapped("Other versions must be converted into that version.");
        ImGui::NewLine();

        m_pGameVersion->Update();
        GameVersion::Result result = m_pGameVersion->ShowInstalledVersion(false);

        if (result == GameVersion::Result::Error)
        {
            ImGui::Text("Error: %s", m_pGameVersion->GetErrorText().c_str());
        }

        if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
        {
            ImGui::NewLine();
            m_pMooncrashVersion->Update();
            GameVersion::Result moonResult = m_pMooncrashVersion->ShowInstalledVersion(false);
            if (moonResult == GameVersion::Result::Error)
                ImGui::Text("Mooncrash error: %s", m_pMooncrashVersion->GetErrorText().c_str());
        }
    }

    virtual bool CanContinue() override
    {
        bool preyOk = m_pGameVersion->GetResult() == GameVersion::Result::Supported ||
            m_pGameVersion->GetResult() == GameVersion::Result::Patchable;
        if (!preyOk)
            return false;
        if (!ChairManager::Get().GetGamePathUtil().HasMooncrash())
            return true;
        return m_pMooncrashVersion->GetResult() == GameVersion::Result::Supported ||
            m_pMooncrashVersion->GetResult() == GameVersion::Result::Patchable;
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        return std::async(std::launch::async, [=]()
        {
            // Not thread safe but whatever
            while (m_pGameVersion->GetResult() == GameVersion::Result::Loading)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            bool hasMooncrash = ChairManager::Get().GetGamePathUtil().HasMooncrash();
            if (hasMooncrash)
            {
                while (m_pMooncrashVersion->GetResult() == GameVersion::Result::Loading)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }

            auto ready = [](GameVersion* ver, bool initial)
            {
                if (initial)
                    return ver->GetResult() == GameVersion::Result::Supported;
                return ver->GetResult() == GameVersion::Result::Supported ||
                    ver->GetResult() == GameVersion::Result::Patchable;
            };

            return ready(m_pGameVersion, isInitial) && (!hasMooncrash || ready(m_pMooncrashVersion, isInitial));
        });
    }

private:
    GameVersion* m_pGameVersion = nullptr;
    GameVersion* m_pMooncrashVersion = nullptr;
};

class VerifyFilesWarningStage : public WizardStage
{
public:
    VerifyFilesWarningStage() : WizardStage("Verify Game Files")
    {
    }

    virtual void ShowContent() override
    {
        ImGui::TextColored(ImColor(255, 255, 0), "Important!");
        ImGui::Text("If you ever installed any mods or an older version of Chairloader, "
            "please, ");
        ImGui::TextColored(ImColor(247, 115, 7), "verify game files ");
        ImGui::SameLine(0, 0);
        ImGui::Text("in Steam/GOG/EGS. Chairloader requires original game files");
        ImGui::Text("to install mods correctly.");
        ImGui::NewLine();
    }
};

class ConfirmStage : public WizardStage
{
public:
    ConfirmStage(GameVersion* pGameVersion, GameVersion* pMooncrashVersion) : WizardStage("Confirm")
    {
        m_pGameVersion = pGameVersion;
        m_pMooncrashVersion = pMooncrashVersion;
    }

    virtual void ShowContent() override
    {
        ImGui::TextWrapped("Chairloader is ready to be installed.");
        ImGui::NewLine();

        bool needsPatch = m_pGameVersion->GetResult() == GameVersion::Result::Patchable;
        if (ChairManager::Get().GetGamePathUtil().HasMooncrash() &&
            m_pMooncrashVersion->GetResult() == GameVersion::Result::Patchable)
            needsPatch = true;

        if (needsPatch)
        {
            ShowPatchWarning(true);
            ImGui::NewLine();
        }

        ImGui::Text("This is your ");
        ImGui::SameLine(0, 0);
        ImGui::TextColored(ImColor(247, 115, 7), "last chance");
        ImGui::SameLine(0, 0);
        ImGui::Text(" to cancel the installation.");
        ImGui::Text("Do you wish to proceed?");
    }

private:
    GameVersion* m_pGameVersion = nullptr;
    GameVersion* m_pMooncrashVersion = nullptr;
};

class PatchDllStage : public ProgressWizardStage
{
public:
    PatchDllStage(GameVersion* pGameVersion, GameVersion* pMooncrashVersion) : ProgressWizardStage("Patch DLL")
    {
        m_pGameVersion = pGameVersion;
        m_pMooncrashVersion = pMooncrashVersion;
    }

    virtual bool TryContinue() override
    {
        // Refresh the DLL state
        m_pGameVersion->CheckAgain();
        if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
            m_pMooncrashVersion->CheckAgain();
        return true;
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        return std::async(std::launch::async, [=]()
        {
            // Not thread safe but whatever
            while (m_pGameVersion->GetResult() == GameVersion::Result::Loading)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            bool hasMooncrash = ChairManager::Get().GetGamePathUtil().HasMooncrash();
            if (hasMooncrash)
            {
                while (m_pMooncrashVersion->GetResult() == GameVersion::Result::Loading)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }

            bool preyOk = m_pGameVersion->GetResult() == GameVersion::Result::Supported;
            bool moonOk = !hasMooncrash || m_pMooncrashVersion->GetResult() == GameVersion::Result::Supported;
            return preyOk && moonOk;
        });
    }

protected:
    virtual void StartTask() override
    {
        bool preySupported = m_pGameVersion->GetResult() == GameVersion::Result::Supported;
        bool moonSupported = !ChairManager::Get().GetGamePathUtil().HasMooncrash() ||
            m_pMooncrashVersion->GetResult() == GameVersion::Result::Supported;
        if (preySupported && moonSupported)
        {
            Task_LogMessage("Patching is not needed");
            std::promise<void> promise;
            promise.set_value();
            m_TaskFuture = promise.get_future();
        }
        else
        {
            m_TaskFuture = PatchDllAsync();
        }

        SetTaskFutureRef(m_TaskFuture);
    }

    virtual void OnTaskFinished() override
    {
        m_TaskFuture.get();
    }

private:
    GameVersion* m_pGameVersion = nullptr;
    GameVersion* m_pMooncrashVersion = nullptr;
    std::future<void> m_TaskFuture;

    std::future<void> PatchDllAsync()
    {
        return std::async(std::launch::async, [=]()
        {
            if (m_pGameVersion->GetResult() != GameVersion::Result::Supported)
            {
                Task_LogMessage("Patching the Prey DLL...");
                m_pGameVersion->PatchTheGame();
            }
            if (ChairManager::Get().GetGamePathUtil().HasMooncrash() &&
                m_pMooncrashVersion->GetResult() != GameVersion::Result::Supported)
            {
                Task_LogMessage("Patching the Mooncrash DLL...");
                m_pMooncrashVersion->PatchTheGame();
            }
            Task_LogMessage("Finished patching");
        });
    }
};

class ExtractFilesStage : public ProgressWizardStage
{
public:
    ExtractFilesStage() : ProgressWizardStage("Extract Files")
    {
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        return std::async(std::launch::async, [=]()
        {
            // Extraction data must exist
            fs::path path = fs::current_path() / "PreyFiles" / PREDITOR_FILES_EXTRACTED;
            if (!fs::exists(path))
                return false;
            if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
            {
                fs::path moonPath = fs::current_path() / "PreyFilesMooncrash" / PREDITOR_FILES_EXTRACTED;
                return fs::exists(moonPath);
            }
            return true;
        });
    }

protected:
    virtual void StartTask() override
    {
        m_TaskFuture = ExtractAsync();
        SetTaskFutureRef(m_TaskFuture);
    }

    virtual void OnTaskFinished() override
    {
        m_TaskFuture.get();
    }

private:
    GameVersion* m_pGameVersion = nullptr;
    std::future<void> m_TaskFuture;

    std::future<void> ExtractAsync()
    {
        return std::async(std::launch::async, [=]()
        {
            fs::path gamePath = ChairManager::Get().GetGamePathUtil().GetGamePath();
            fs::path outPath = fs::absolute("PreyFiles");
            Task_LogMessage(fmt::format("Output path: {}", outPath.u8string()));
            RunPreditorExtract("Preditor.exe", gamePath, outPath, false,
                [this](const std::string& msg) { Task_LogMessage(msg); });

            if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
            {
                fs::path moonOutPath = fs::absolute("PreyFilesMooncrash");
                Task_LogMessage(fmt::format("Mooncrash output path: {}", moonOutPath.u8string()));
                RunPreditorExtract("PreditorMooncrash.exe", gamePath, moonOutPath, true,
                    [this](const std::string& msg) { Task_LogMessage(msg); });
            }
        });
    }
};

class PatchFilesStage : public ProgressWizardStage
{
public:
    PatchFilesStage() : ProgressWizardStage("Patch Files")
    {
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        return std::async(std::launch::async, [=]()
        {
            if (PreyFilesPatchTask::IsPatchingRequired())
                return false;
            if (ChairManager::Get().GetGamePathUtil().HasMooncrash() && PreyFilesPatchTask::IsPatchingRequired(true))
                return false;
            return true;
        });
    }

protected:
    virtual void StartTask() override
    {
        m_TaskFuture = PatchAsync();
        SetTaskFutureRef(m_TaskFuture);
    }

    virtual void OnTaskFinished() override
    {
        try
        {
            m_TaskFuture.get();
        }
        catch (const std::exception& e)
        {
            Task_LogMessage(e.what());
            throw std::runtime_error("Patching has failed. Validate game files and reinstall Chairloader.");
        }
    }

private:
    std::future<void> m_TaskFuture;

    std::future<void> PatchAsync()
    {
        return std::async(std::launch::async, [=]()
        {
            auto runPatch = [this](bool mooncrash)
            {
                PreyFilesPatchTask task(mooncrash);
                task.logCallback = [this](std::string_view msg) { Task_LogMessage(msg); };
                task.progressCallback = [this](std::string_view msg, float progress)
                {
                    Task_UpdateProgressSubtext(msg);
                    Task_UpdateProgressBar(progress);
                };
                task.RunTask();
            };

            runPatch(false);
            if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
                runPatch(true);
        });
    }
};

class InstallChairStage : public ProgressWizardStage
{
public:
    InstallChairStage() : ProgressWizardStage("Install Chairloader")
    {
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        return std::async(std::launch::async, [=]()
        {
            GamePath& gamePath = ChairManager::Get().GetGamePathUtil();

            for (const char* fileName : gamePath.GetRequiredChairloaderBinaries())
            {
                fs::path chairFilePath = fs::current_path() / gamePath.GetChairloaderBinSrcPath() / fileName;
                fs::path installedFilePath = gamePath.GetGamePath() / gamePath.GetGameBinDir() / fileName;

                if (!fs::exists(chairFilePath) || !fs::exists(installedFilePath))
                    return false;

#ifndef DEBUG_BUILD
                // Compare version
                SemanticVersion chairFileVersion = VersionCheck::getBinaryVersion(chairFilePath);
                SemanticVersion installedFileVersion = VersionCheck::getBinaryVersion(installedFilePath);

                if (chairFileVersion != installedFileVersion)
                    return false;
#endif
            }

            if (gamePath.HasMooncrash())
            {
                for (const char* fileName : gamePath.GetMooncrashChairloaderBinaries())
                {
                    fs::path chairFilePath = fs::current_path() / gamePath.GetMooncrashChairloaderBinSrcPath() / fileName;
                    fs::path installedFilePath = gamePath.GetGamePath() / gamePath.GetMooncrashBinDir() / fileName;

                    if (!fs::exists(chairFilePath) || !fs::exists(installedFilePath))
                        return false;

#ifndef DEBUG_BUILD
                    SemanticVersion chairFileVersion = VersionCheck::getBinaryVersion(chairFilePath);
                    SemanticVersion installedFileVersion = VersionCheck::getBinaryVersion(installedFilePath);
                    if (chairFileVersion != installedFileVersion)
                        return false;
#endif
                }
            }

            return true;
        });
    }

protected:
    virtual void StartTask() override
    {
        m_TaskFuture = InstallAsync();
        SetTaskFutureRef(m_TaskFuture);
    }

    virtual void OnTaskFinished() override
    {
        m_TaskFuture.get();
    }

private:
    std::future<void> m_TaskFuture;

    std::future<void> InstallAsync()
    {
        return std::async(std::launch::async, [=]()
        {
            GamePath& gamePath = ChairManager::Get().GetGamePathUtil();

            for (const char* fileName : gamePath.GetRequiredChairloaderBinaries())
            {
                fs::path chairFilePath = fs::current_path() / gamePath.GetChairloaderBinSrcPath() / fileName;
                fs::path installedFilePath = gamePath.GetGamePath() / gamePath.GetGameBinDir() / fileName;

                if (!fs::exists(chairFilePath))
                    throw std::runtime_error(fmt::format("Chairloader file '{}' not found. Reinstall Chairloader."));

                if (fs::exists(installedFilePath))
                {
                    // Compare versions
                    SemanticVersion chairFileVersion = VersionCheck::getBinaryVersion(chairFilePath);
                    SemanticVersion installedFileVersion = VersionCheck::getBinaryVersion(installedFilePath);

                    if (chairFileVersion == installedFileVersion)
                    {
                        Task_LogMessage(fmt::format("{}: version {} == {}", fileName, chairFileVersion.String(), installedFileVersion.String()));
                        continue;
                    }
                    else
                    {
                        Task_LogMessage(fmt::format("{}: version {} != {}", fileName, chairFileVersion.String(), installedFileVersion.String()));
                    }
                }

                // Replace the file
                Task_LogMessage(fmt::format("{}: installing", fileName));
                fs::copy(chairFilePath, installedFilePath, fs::copy_options::overwrite_existing);
            }

            if (gamePath.HasMooncrash())
            {
                for (const char* fileName : gamePath.GetMooncrashChairloaderBinaries())
                {
                    fs::path chairFilePath = fs::current_path() / gamePath.GetMooncrashChairloaderBinSrcPath() / fileName;
                    fs::path installedFilePath = gamePath.GetGamePath() / gamePath.GetMooncrashBinDir() / fileName;

                    if (!fs::exists(chairFilePath))
                        throw std::runtime_error("Mooncrash Chairloader.dll not found. Reinstall Chairloader.");

                    if (fs::exists(installedFilePath))
                    {
                        SemanticVersion chairFileVersion = VersionCheck::getBinaryVersion(chairFilePath);
                        SemanticVersion installedFileVersion = VersionCheck::getBinaryVersion(installedFilePath);
                        if (chairFileVersion == installedFileVersion)
                        {
                            Task_LogMessage(fmt::format("Mooncrash {}: version {} == {}", fileName, chairFileVersion.String(), installedFileVersion.String()));
                            continue;
                        }
                    }

                    Task_LogMessage(fmt::format("Mooncrash {}: installing", fileName));
                    fs::copy(chairFilePath, installedFilePath, fs::copy_options::overwrite_existing);
                }
            }
        });
    }
};

class DeployFilesStage : public ProgressWizardStage
{
public:
    DeployFilesStage() : ProgressWizardStage("Deploy Files")
    {
    }

    virtual std::future<bool> CheckFinishedConditionAsync(bool isInitial) override
    {
        // Always succeed.
        // If all previous steps are already finished during initialization, nothing will be done
        // If at least one step is not, deploy will happen
        std::promise<bool> promise;
        promise.set_value(true);
        return promise.get_future();
    }

protected:
    virtual void StartTask() override
    {
        m_TaskFuture = PatchAsync();
        SetTaskFutureRef(m_TaskFuture);
    }

    virtual void OnTaskFinished() override
    {
        try
        {
            m_TaskFuture.get();
        }
        catch (const std::exception& e)
        {
            Task_LogMessage(e.what());
            throw std::runtime_error("Deploy failed. Check ChairManager.log for details.");
        }
    }

private:
    std::future<void> m_TaskFuture;

    std::future<void> PatchAsync()
    {
        return std::async(std::launch::async, [=]()
        {
            auto fnLogCallback = [this](std::string_view msg) { Task_LogMessage(msg); };
            std::string deployErrorMessage;
            bool success = ChairManager::Get().DeployForInstallWizard(fnLogCallback, deployErrorMessage);

            if (!success)
                throw std::runtime_error("Deploy failed.\n" + deployErrorMessage);

            if (ChairManager::Get().GetGamePathUtil().HasMooncrash())
            {
                success = ChairManager::Get().DeployForInstallWizard(fnLogCallback, deployErrorMessage, true);
                if (!success)
                    throw std::runtime_error("Mooncrash deploy failed.\n" + deployErrorMessage);
            }
        });
    }
};

class FinishStage : public WizardStage
{
public:
    FinishStage() : WizardStage("Finish")
    {
    }

    virtual void ShowContent() override
    {
        ImGui::TextWrapped("Chairloader has been successfully intalled");
    }
};

} // namespace

NewInstallWizard::NewInstallWizard(ILogger* pLogger)
{
    m_pLogger = pLogger;
    m_pGameVersion = std::make_unique<GameVersion>();
    m_pMooncrashGameVersion = std::make_unique<GameVersion>(GamePath::GameFlavor::Mooncrash);

    m_pWizMgr = std::make_unique<WizardManager>(pLogger);
    m_pWizMgr->SetInitialCheckText("Validating Chairloader installation\n\nPlease, wait...");

    m_pGamePathStage = std::make_unique<GamePathStage>(m_pWizMgr.get());
    m_pWizMgr->AddStage(m_pGamePathStage.get());

    m_pWelcomeStage = std::make_unique<WelcomeStage>();
    m_pWelcomeStage->AddDependency(m_pGamePathStage.get());
    m_pWizMgr->AddStage(m_pWelcomeStage.get());

    GameVersion* pMooncrash = m_pMooncrashGameVersion.get();
    m_pVersionCheckStage = std::make_unique<VersionCheckStage>(m_pGameVersion.get(), pMooncrash);
    m_pVersionCheckStage->AddDependency(m_pGamePathStage.get());
    m_pWizMgr->AddStage(m_pVersionCheckStage.get());

    m_pVerifyFilesWarningStage = std::make_unique<VerifyFilesWarningStage>();
    m_pVerifyFilesWarningStage->AddDependency(m_pGamePathStage.get());
    m_pWizMgr->AddStage(m_pVerifyFilesWarningStage.get());

    m_pConfirmStage = std::make_unique<ConfirmStage>(m_pGameVersion.get(), pMooncrash);
    m_pConfirmStage->AddDependency(m_pGamePathStage.get());
    m_pWizMgr->AddStage(m_pConfirmStage.get());

    m_pPatchDllStage = std::make_unique<PatchDllStage>(m_pGameVersion.get(), pMooncrash);
    m_pPatchDllStage->AddDependency(m_pVersionCheckStage.get());
    m_pWizMgr->AddStage(m_pPatchDllStage.get());

    m_pExtractFilesStage = std::make_unique<ExtractFilesStage>();
    // Removed dependency on m_pPatchDllStage
    // Otherwise files are always extracted after DLL is removed
    // Since files are already patched, the user has to validate game files
    // Which is not desirable.
    // m_pExtractFilesStage->AddDependency(m_pPatchDllStage.get());
    m_pWizMgr->AddStage(m_pExtractFilesStage.get());

    m_pPatchFilesStage = std::make_unique<PatchFilesStage>();
    m_pPatchFilesStage->AddDependency(m_pExtractFilesStage.get());
    m_pWizMgr->AddStage(m_pPatchFilesStage.get());

    m_pInstallChairStage = std::make_unique<InstallChairStage>();
    m_pInstallChairStage->AddDependency(m_pPatchFilesStage.get());
    m_pWizMgr->AddStage(m_pInstallChairStage.get());

    m_pDeployStage = std::make_unique<DeployFilesStage>();
    m_pDeployStage->AddDependency(m_pPatchFilesStage.get());
    m_pDeployStage->AddDependency(m_pInstallChairStage.get());
    m_pWizMgr->AddStage(m_pDeployStage.get());

    m_pFinishStage = std::make_unique<FinishStage>();
    m_pWizMgr->AddStage(m_pFinishStage.get());
}

NewInstallWizard::~NewInstallWizard()
{
}

void NewInstallWizard::Update()
{
    m_pGameVersion->Update();
    if (m_pMooncrashGameVersion && ChairManager::Get().GetGamePathUtil().HasMooncrash())
        m_pMooncrashGameVersion->Update();

    ImGuiWindowFlags windowFlags =
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize;

    ImVec2 windowSize = { 800, 500 };
    windowSize = { windowSize.x * ChairManager::Get().GetDPIScale(), windowSize.y * ChairManager::Get().GetDPIScale() };
    ImGui::SetNextWindowSize(windowSize);

    if (ImGui::Begin("Chairloader Install Wizard", nullptr, windowFlags))
    {
        m_pWizMgr->ShowContent();
    }

    ImGui::End();
}

bool NewInstallWizard::IsFinished()
{
    // DeployStage is the last one. If it's done, all is done.
    return m_pWizMgr->IsDone() || m_pWizMgr->IsStageDone(m_pDeployStage.get());
}

bool NewInstallWizard::IsCancelled()
{
    return m_pWizMgr->IsCancelled();
}
