//
// Created by theli on 1/14/2023.
//

#include "GamePath.h"
#include <Windows.h>
#include <fstream>
#include <iterator>
#include <vector>

namespace
{

bool HasMooncrashAssets(const fs::path& contentRoot)
{
    return fs::is_directory(contentRoot / "Engine") && fs::is_directory(contentRoot / "GameSDK");
}

bool IsReparsePoint(const fs::path& path)
{
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}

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
    {
        CloseHandle(handle);
        RemoveDirectoryW(linkPath.c_str());
        return false;
    }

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

bool ConfigMentionsMooncrash(const fs::path& configPath)
{
    std::ifstream file(configPath);
    if (!file)
        return false;
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return text.find("Mooncrash") != std::string::npos;
}

bool FilesHaveSameContents(const fs::path& leftPath, const fs::path& rightPath)
{
    std::error_code leftError;
    std::error_code rightError;
    if (!fs::is_regular_file(leftPath, leftError) || !fs::is_regular_file(rightPath, rightError))
        return false;

    uintmax_t leftSize = fs::file_size(leftPath, leftError);
    uintmax_t rightSize = fs::file_size(rightPath, rightError);
    if (leftError || rightError || leftSize != rightSize)
        return false;

    std::ifstream left(leftPath, std::ios::binary);
    std::ifstream right(rightPath, std::ios::binary);
    if (!left || !right)
        return false;

    std::vector<char> leftBytes((std::istreambuf_iterator<char>(left)), std::istreambuf_iterator<char>());
    std::vector<char> rightBytes((std::istreambuf_iterator<char>(right)), std::istreambuf_iterator<char>());
    return leftBytes == rightBytes;
}

fs::path FindMicrosoftMooncrashPackageRoot(const fs::path& gamePath)
{
    fs::path packageDir = gamePath.filename() == "Content" ? gamePath.parent_path() : gamePath;
    fs::path libraryDir = packageDir.parent_path();
    if (!fs::is_directory(libraryDir))
        return {};

    std::error_code listError;
    fs::directory_iterator it(libraryDir, listError);
    const fs::directory_iterator end;
    if (listError)
        return {};

    while (it != end)
    {
        std::error_code statusError;
        bool isDirectory = it->is_directory(statusError);
        fs::path entryPath = it->path();

        std::error_code incError;
        it.increment(incError);

        if (statusError || !isDirectory)
            continue;

        fs::path candidateRoot = entryPath / "Content" / "Whiplash";
        fs::path configPath = entryPath / "Content" / "MicrosoftGame.config";
        if (!HasMooncrashAssets(candidateRoot) || !fs::exists(configPath))
            continue;
        if (!ConfigMentionsMooncrash(configPath))
            continue;
        return candidateRoot;
    }

    return {};
}

fs::path FindMicrosoftMooncrashContentRoot(const fs::path& gamePath)
{
    fs::path localRoot = gamePath / "Whiplash";
    if (HasMooncrashAssets(localRoot))
        return localRoot;

    fs::path packageRoot = FindMicrosoftMooncrashPackageRoot(gamePath);
    if (!packageRoot.empty())
        return packageRoot;

    return localRoot;
}

fs::path ResolveMooncrashContentRoot(const fs::path& gamePath)
{
    fs::path localRoot = gamePath / "Whiplash";
    if (GamePath::DeduceGamePlatform(gamePath) != GamePath::GamePlatform::Microsoft)
        return localRoot;
    return FindMicrosoftMooncrashContentRoot(gamePath);
}

}

//! Paths to game binaries and files, platform specific
//steam, gog, epic, microsoft

constexpr char STEAM_GAME_BIN_DIR[] = "Binaries/Danielle/x64/Release";
constexpr char STEAM_GAME_EXE_PATH[] = "Binaries/Danielle/x64/Release/Prey.exe";
constexpr char STEAM_GAME_DLL_PATH[] = "Binaries/Danielle/x64/Release/PreyDll.dll";
constexpr char STEAM_GAME_DLL_PDB_PATH[] = "Binaries/Danielle/x64/Release/PreyDll.pdb";
constexpr char STEAM_GAME_DLL_BACKUP_PATH[] = "Binaries/Danielle/x64/Release/PreyDll.dll.chairloader_backup";

constexpr char EPIC_GAME_BIN_DIR[] = "Binaries/Danielle/x64-Epic/Release";
constexpr char EPIC_GAME_EXE_PATH[] = "Binaries/Danielle/x64-Epic/Release/Prey.exe";
constexpr char EPIC_GAME_DLL_PATH[] = "Binaries/Danielle/x64-Epic/Release/PreyDll.dll";
constexpr char EPIC_GAME_DLL_PDB_PATH[] = "Binaries/Danielle/x64-Epic/Release/PreyDll.pdb";
constexpr char EPIC_GAME_DLL_BACKUP_PATH[] = "Binaries/Danielle/x64-Epic/Release/PreyDll.dll.chairloader_backup";

constexpr char GOG_GAME_BIN_DIR[] = "Binaries/Danielle/x64-GOG/Release";
constexpr char GOG_GAME_EXE_PATH[] = "Binaries/Danielle/x64-GOG/Release/Prey.exe";
constexpr char GOG_GAME_DLL_PATH[] = "Binaries/Danielle/x64-GOG/Release/PreyDll.dll";
constexpr char GOG_GAME_DLL_PDB_PATH[] = "Binaries/Danielle/x64-GOG/Release/PreyDll.pdb";
constexpr char GOG_GAME_DLL_BACKUP_PATH[] = "Binaries/Danielle/x64-GOG/Release/PreyDll.dll.chairloader_backup";

constexpr char MICRO_GAME_BIN_DIR[] = "Binaries/Danielle/Gaming.Desktop.x64/Release";
constexpr char MICRO_GAME_EXE_PATH[] = "Binaries/Danielle/Gaming.Desktop.x64/Release/Prey.exe";
constexpr char MICRO_GAME_DLL_PATH[] = "Binaries/Danielle/Gaming.Desktop.x64/Release/PreyDll.dll";
constexpr char MICRO_GAME_DLL_PDB_PATH[] = "Binaries/Danielle/Gaming.Desktop.x64/Release/PreyDll.pdb";
constexpr char MICRO_GAME_DLL_BACKUP_PATH[] = "Binaries/Danielle/Gaming.Desktop.x64/Release/PreyDll.dll.chairloader_backup";

constexpr char STEAM_MOONCRASH_BIN_DIR[] = "Whiplash/Binaries/Danielle/x64/Release";
constexpr char STEAM_MOONCRASH_DLL_PATH[] = "Whiplash/Binaries/Danielle/x64/Release/PreyDll.dll";
constexpr char STEAM_MOONCRASH_DLL_BACKUP_PATH[] = "Whiplash/Binaries/Danielle/x64/Release/PreyDll.dll.chairloader_backup";

constexpr char EPIC_MOONCRASH_BIN_DIR[] = "Whiplash/Binaries/Danielle/x64-Epic/Release";
constexpr char EPIC_MOONCRASH_DLL_PATH[] = "Whiplash/Binaries/Danielle/x64-Epic/Release/PreyDll.dll";
constexpr char EPIC_MOONCRASH_DLL_BACKUP_PATH[] = "Whiplash/Binaries/Danielle/x64-Epic/Release/PreyDll.dll.chairloader_backup";

constexpr char GOG_MOONCRASH_BIN_DIR[] = "Whiplash/Binaries/Danielle/x64-GOG/Release";
constexpr char GOG_MOONCRASH_DLL_PATH[] = "Whiplash/Binaries/Danielle/x64-GOG/Release/PreyDll.dll";
constexpr char GOG_MOONCRASH_DLL_BACKUP_PATH[] = "Whiplash/Binaries/Danielle/x64-GOG/Release/PreyDll.dll.chairloader_backup";

constexpr char MICRO_MOONCRASH_BIN_DIR[] = "Whiplash/Binaries/Danielle/Gaming.Desktop.x64/Release";
constexpr char MICRO_MOONCRASH_DLL_PATH[] = "Whiplash/Binaries/Danielle/Gaming.Desktop.x64/Release/PreyDll.dll";
constexpr char MICRO_MOONCRASH_DLL_BACKUP_PATH[] = "Whiplash/Binaries/Danielle/Gaming.Desktop.x64/Release/PreyDll.dll.chairloader_backup";

constexpr char CHAIRLOADER_BIN_SRC_PATH_STR[] = "Release";
constexpr char MOONCRASH_CHAIRLOADER_BIN_SRC_PATH_STR[] = "Release/Mooncrash";

static std::vector<const char*> REQUIRED_CHAIRLOADER_BINARIES_ARRAY = {
        "Chairloader.dll",
        "mswsock.dll",
};

static std::vector<const char*> MOONCRASH_CHAIRLOADER_BINARIES_ARRAY = {
        "Chairloader.dll",
};

static std::vector<const char*> REQUIRED_GAME_FILES_ARRAY = {
        "",
        "Engine",
        "GameSDK",
};


//! Required directories in the game dir for Chairloader to work
static std::vector<const char*> REQUIRED_CHAIRLOADER_DIRS_ARRAY = {
        "Mods/config",
        "Mods/Legacy",
};

//! Path to the Chairloader patch file
constexpr char CHAIRLOADER_PATCH_PATH_STR[] = "GameSDK/Precache/patch_chairloader.pak";
constexpr char MOONCRASH_CHAIRLOADER_PATCH_PATH_STR[] = "Whiplash/GameSDK/Precache/patch_chairloader.pak";



bool GamePath::ValidateGamePath(const fs::path& path, std::string* error)
{
    try
    {
        if (error) error->clear();

        if (path.empty())
        {
            if (error) *error = "Path is empty";
            return false;
        }

        fs::path gameRoot = ResolveGameRoot(path);
        auto platform = DeduceGamePlatform(gameRoot);
        if(platform == GamePlatform::Unknown)
        {
            if (error) *error = "Unknown game platform";
            return false;
        }

        for (const char* name : GetRequiredGameFiles(platform))
        {
            if (!fs::exists(gameRoot / name))
            {
                if (error) *error = '"' + std::string(name) + "\" was not found in game's directory";
                return false;
            }
        }

        return true;
    }
    catch (const std::exception& e)
    {
        // Catch filesystem errors
        if (error) *error = e.what();
        return false;
    }
}

bool GamePath::ValidateExePath(const fs::path& path, std::string* error)
{
    if (error) error->clear();

    if (path.empty())
    {
        if (error) *error = "Path is empty";
        return false;
    }

    fs::path gamePath = ExePathToGamePath(path);
    if (gamePath.empty())
    {
        if (error) *error = "Path is too short";
        return false;
    }

    return ValidateGamePath(gamePath, error);
}

fs::path GamePath::ExePathToGamePath(const fs::path& exePath)
{
    // Binaries\Danielle\x64\Release\Prey.exe
    return exePath.parent_path().parent_path().parent_path().parent_path().parent_path();
}

fs::path GamePath::ResolveGameRoot(const fs::path& path)
{
    if (path.empty())
        return path;

    if (DeduceGamePlatform(path) != GamePlatform::Unknown)
        return path;

    fs::path contentPath = path / "Content";
    if (DeduceGamePlatform(contentPath) != GamePlatform::Unknown)
        return contentPath;

    return path;
}

bool GamePath::TrySetGamePath(const fs::path& path, std::string* error)
{
    fs::path gameRoot = ResolveGameRoot(path);
    bool isValid = ValidateGamePath(gameRoot, error);
    if (!isValid)
        return false;

    GamePlatform plat = DeduceGamePlatform(gameRoot);
    assert(plat != GamePlatform::Unknown);

    m_Path = gameRoot;
    m_Platform = plat;
    return true;
}

const char *GamePath::GetGameBinDir() const {
    return GetGameBinDir(m_Platform);
}

const char *GamePath::GetGameExePath() const {
    return GetGameExePath(m_Platform);
}

const char *GamePath::GetGameDllPath() const {
    return GetGameDllPath(m_Platform);
}

const char *GamePath::GetGameDllPDBPath() const {
    return GetGameDllPDBPath(m_Platform);
}

const char *GamePath::GetGameDllBackupPath() const {
    return GetGameDllBackupPath(m_Platform);
}

const char *GamePath::GetChairloaderBinSrcPath() const {
    return CHAIRLOADER_BIN_SRC_PATH_STR;
}

std::vector<const char *> GamePath::GetRequiredGameFiles() const {
    return GetRequiredGameFiles(m_Platform);
}

std::vector<const char *> GamePath::GetRequiredGameFiles(GamePath::GamePlatform platform) {
    auto copyArray = REQUIRED_GAME_FILES_ARRAY;
    copyArray[0] = GetGameExePath(platform);
    return copyArray;
}


std::vector<const char *> GamePath::GetRequiredChairloaderBinaries() const {
    return REQUIRED_CHAIRLOADER_BINARIES_ARRAY;
}

std::vector<const char *> GamePath::GetRequiredChairloaderDirs() const {
    return REQUIRED_CHAIRLOADER_DIRS_ARRAY;
}

const char *GamePath::GetChairloaderPatchPath() const {
    return CHAIRLOADER_PATCH_PATH_STR;
}

const char *GamePath::GetChairloaderPatchPath(GameFlavor flavor) const {
    return flavor == GameFlavor::Mooncrash ? MOONCRASH_CHAIRLOADER_PATCH_PATH_STR : CHAIRLOADER_PATCH_PATH_STR;
}

const char *GamePath::GetMooncrashChairloaderBinSrcPath() const {
    return MOONCRASH_CHAIRLOADER_BIN_SRC_PATH_STR;
}

std::vector<const char *> GamePath::GetMooncrashChairloaderBinaries() const {
    return MOONCRASH_CHAIRLOADER_BINARIES_ARRAY;
}

GamePath::GamePlatform GamePath::DeduceGamePlatform(const fs::path &path) {
    if (path.empty()) {
        return GamePlatform::Unknown;
    }
    if (fs::exists(path / STEAM_GAME_EXE_PATH)) {
        return GamePlatform::Steam;
    }
    if (fs::exists(path / GOG_GAME_EXE_PATH)) {
        return GamePlatform::Gog;
    }
    if (fs::exists(path / EPIC_GAME_EXE_PATH)) {
        return GamePlatform::Epic;
    }
    if (fs::exists(path / MICRO_GAME_EXE_PATH)) {
        return GamePlatform::Microsoft;
    }

    return GamePlatform::Unknown;
}

const char *GamePath::GetGameBinDir(GamePath::GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_GAME_BIN_DIR;
        case GamePlatform::Gog:
            return GOG_GAME_BIN_DIR;
        case GamePlatform::Epic:
            return EPIC_GAME_BIN_DIR;
        case GamePlatform::Microsoft:
            return MICRO_GAME_BIN_DIR;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetGameExePath(GamePath::GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_GAME_EXE_PATH;
        case GamePlatform::Gog:
            return GOG_GAME_EXE_PATH;
        case GamePlatform::Epic:
            return EPIC_GAME_EXE_PATH;
        case GamePlatform::Microsoft:
            return MICRO_GAME_EXE_PATH;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetGameDllPath(GamePath::GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_GAME_DLL_PATH;
        case GamePlatform::Gog:
            return GOG_GAME_DLL_PATH;
        case GamePlatform::Epic:
            return EPIC_GAME_DLL_PATH;
        case GamePlatform::Microsoft:
            return MICRO_GAME_DLL_PATH;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetGameDllPDBPath(GamePath::GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_GAME_DLL_PDB_PATH;
        case GamePlatform::Gog:
            return GOG_GAME_DLL_PDB_PATH;
        case GamePlatform::Epic:
            return EPIC_GAME_DLL_PDB_PATH;
        case GamePlatform::Microsoft:
            return MICRO_GAME_DLL_PDB_PATH;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetGameDllBackupPath(GamePath::GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_GAME_DLL_BACKUP_PATH;
        case GamePlatform::Gog:
            return GOG_GAME_DLL_BACKUP_PATH;
        case GamePlatform::Epic:
            return EPIC_GAME_DLL_BACKUP_PATH;
        case GamePlatform::Microsoft:
            return MICRO_GAME_DLL_BACKUP_PATH;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetGamePlatformString(GamePath::GamePlatform platform) {
switch(platform){
        case GamePlatform::Steam:
            return "Steam";
        case GamePlatform::Gog:
            return "Gog";
        case GamePlatform::Epic:
            return "Epic";
        case GamePlatform::Microsoft:
            return "Microsoft";
        case GamePlatform::Unknown:
            return "Unknown";
    }
    return "";
}

const char *GamePath::GetGamePlatformString() const {
    return GetGamePlatformString(m_Platform);
}

bool GamePath::HasMooncrash() const {
    return HasMooncrash(m_Path, m_Platform);
}

bool GamePath::HasMooncrash(const fs::path& gamePath, GamePlatform platform) {
    if (gamePath.empty() || platform == GamePlatform::Unknown)
        return false;
    fs::path contentRoot = GetContentRoot(gamePath, GameFlavor::Mooncrash);
    return fs::exists(gamePath / GetMooncrashDllPath(platform))
        && fs::is_directory(contentRoot / "Engine")
        && fs::is_directory(contentRoot / "GameSDK");
}

const char *GamePath::GetMooncrashBinDir() const {
    return GetMooncrashBinDir(m_Platform);
}

const char *GamePath::GetMooncrashBinDir(GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_MOONCRASH_BIN_DIR;
        case GamePlatform::Gog:
            return GOG_MOONCRASH_BIN_DIR;
        case GamePlatform::Epic:
            return EPIC_MOONCRASH_BIN_DIR;
        case GamePlatform::Microsoft:
            return MICRO_MOONCRASH_BIN_DIR;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetMooncrashDllPath() const {
    return GetMooncrashDllPath(m_Platform);
}

const char *GamePath::GetMooncrashDllPath(GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_MOONCRASH_DLL_PATH;
        case GamePlatform::Gog:
            return GOG_MOONCRASH_DLL_PATH;
        case GamePlatform::Epic:
            return EPIC_MOONCRASH_DLL_PATH;
        case GamePlatform::Microsoft:
            return MICRO_MOONCRASH_DLL_PATH;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

const char *GamePath::GetMooncrashDllBackupPath() const {
    return GetMooncrashDllBackupPath(m_Platform);
}

const char *GamePath::GetMooncrashDllBackupPath(GamePlatform platform) {
    switch(platform){
        case GamePlatform::Steam:
            return STEAM_MOONCRASH_DLL_BACKUP_PATH;
        case GamePlatform::Gog:
            return GOG_MOONCRASH_DLL_BACKUP_PATH;
        case GamePlatform::Epic:
            return EPIC_MOONCRASH_DLL_BACKUP_PATH;
        case GamePlatform::Microsoft:
            return MICRO_MOONCRASH_DLL_BACKUP_PATH;
        case GamePlatform::Unknown:
            return "";
    }
    return "";
}

fs::path GamePath::GetContentRoot(GameFlavor flavor) const {
    return GetContentRoot(m_Path, flavor);
}

fs::path GamePath::GetContentRoot(const fs::path& gamePath, GameFlavor flavor) {
    if (flavor == GameFlavor::Mooncrash)
        return ResolveMooncrashContentRoot(ResolveGameRoot(gamePath));
    return ResolveGameRoot(gamePath);
}

void GamePath::EnsureMooncrashAssetLinks() const
{
    if (m_Platform != GamePlatform::Microsoft || m_Path.empty())
        return;

    fs::path localRoot = m_Path / "Whiplash";
    fs::path assetRoot = FindMicrosoftMooncrashContentRoot(m_Path);
    if (!HasMooncrashAssets(assetRoot))
        return;

    std::error_code equalError;
    if (fs::equivalent(localRoot, assetRoot, equalError))
        return;

    if (!fs::exists(localRoot))
        fs::create_directories(localRoot);

    for (const char* name : { "Engine", "GameSDK", "Localization" })
    {
        fs::path linkPath = localRoot / name;
        fs::path targetPath = assetRoot / name;
        if (!fs::is_directory(targetPath))
            continue;

        if (fs::exists(linkPath))
        {
            std::error_code linkError;
            std::error_code targetError;
            fs::path resolvedLink = fs::weakly_canonical(linkPath, linkError);
            fs::path resolvedTarget = fs::weakly_canonical(targetPath, targetError);
            if (IsReparsePoint(linkPath) && !linkError && !targetError && resolvedLink == resolvedTarget)
                continue;
            throw std::runtime_error("Whiplash\\" + std::string(name) + " already exists and does not point at the Mooncrash package");
        }

        if (!CreateDirectoryJunction(linkPath, targetPath))
            throw std::runtime_error("Failed to link Whiplash\\" + std::string(name) + " to the Mooncrash package");
    }

    fs::path localConfig = localRoot / "system.cfg";
    fs::path assetConfig = assetRoot / "system.cfg";
    if (!fs::exists(localConfig) && fs::exists(assetConfig))
        fs::copy_file(assetConfig, localConfig);
}

void GamePath::RemoveMooncrashAssetLinks() const
{
    if (m_Path.empty())
        return;

    fs::path packageRoot = FindMicrosoftMooncrashPackageRoot(m_Path);
    if (packageRoot.empty())
        return;

    fs::path localRoot = m_Path / "Whiplash";
    for (const char* name : { "Engine", "GameSDK", "Localization" })
    {
        fs::path linkPath = localRoot / name;
        fs::path targetPath = packageRoot / name;
        if (!fs::exists(linkPath) || !IsReparsePoint(linkPath) || !fs::exists(targetPath))
            continue;

        std::error_code linkError;
        std::error_code targetError;
        fs::path resolvedLink = fs::weakly_canonical(linkPath, linkError);
        fs::path resolvedTarget = fs::weakly_canonical(targetPath, targetError);
        if (!linkError && !targetError && resolvedLink == resolvedTarget)
            RemoveDirectoryW(linkPath.c_str());
    }

    fs::path localConfig = localRoot / "system.cfg";
    fs::path assetConfig = packageRoot / "system.cfg";
    if (FilesHaveSameContents(localConfig, assetConfig))
    {
        std::error_code removeError;
        fs::remove(localConfig, removeError);
    }
}

const char *GamePath::GetGameDllPath(GameFlavor flavor) const {
    return flavor == GameFlavor::Mooncrash ? GetMooncrashDllPath() : GetGameDllPath();
}

const char *GamePath::GetGameDllBackupPath(GameFlavor flavor) const {
    return flavor == GameFlavor::Mooncrash ? GetMooncrashDllBackupPath() : GetGameDllBackupPath();
}
