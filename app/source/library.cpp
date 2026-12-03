#include "prepared_models.hpp"
#include "library.hpp"
#include "plugin_content_types.hpp"
#include "system_names.hpp"
#include "media_name_match.hpp"
#include "cover_presentation.hpp"
#include "console_language.hpp"
#include "browser_path.hpp"
#include "directory_entry.hpp"
#include "case_profiles.hpp"
#include "wii_request.hpp"
#include "saved_file.hpp"
#include "vc_package.hpp"
#include "text_utf8.hpp"
#include "builtin_icon_cache.hpp"
#include "wiiu_vc.hpp"

#include <coreinit/mcp.h>
#if defined(__WIIU__) || defined(UFLOW_TEST_INSTALLED_MOUNTS)
#include <mocha/mocha.h>
#endif
#include <dirent.h>
#include <malloc.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char *kDevice = "fs:/vol/external01";
constexpr const char *kAppDirectory = "fs:/vol/external01/wiiu/apps/uFlow";
constexpr const char *kFavoritesFile = "fs:/vol/external01/wiiu/apps/uFlow/favorites.txt";
constexpr const char *kSourcesFile = "fs:/vol/external01/wiiu/apps/uFlow/content_sources.cfg";
constexpr const char *kLibrariesFile = "fs:/vol/external01/wiiu/apps/uFlow/libraries.cfg";
constexpr const char *kLibraryCacheFile = "fs:/vol/external01/wiiu/apps/uFlow/cache/library-v1.bin";
constexpr std::uint32_t kLibraryCacheMagic = 0x55464C43; // UFLC
constexpr std::uint32_t kLibraryCacheVersion = 12; // Recheck legacy over-broad MSX classification; record layout unchanged.
constexpr std::uint32_t kLibraryCacheMaxEntries = 8192;
constexpr std::uint32_t kLibraryCacheMaxString = 256 * 1024;
constexpr std::size_t kLibraryCacheMaxBytes = 32 * 1024 * 1024;

// WUT's fs: client cannot read other titles on a fresh Aroma installation.
// Keep MCP paths as game identity, but read metadata through owned, unlocked mounts.
std::string InstalledReadPath(const std::string &path) {
#if defined(__WIIU__) || defined(UFLOW_TEST_INSTALLED_MOUNTS)
    struct Mount { const char *source; const char *name; bool ready; };
    static std::mutex mountMutex;
    const std::lock_guard lock(mountMutex);
    static Mount mounts[]={{"fs:/vol/storage_mlc01/","ufmlc",false},
                           {"fs:/vol/storage_usb01/","ufwfs",false}};
    for (auto &mount:mounts) {
        if (path.rfind(mount.source,0)!=0) continue;
        if (!mount.ready) {
            if (Mocha_InitLibrary()!=MOCHA_RESULT_SUCCESS) return path;
            const std::string volume=std::string(mount.source+3, std::strlen(mount.source)-4);
            mount.ready=Mocha_MountFS(mount.name,nullptr,volume.c_str())==MOCHA_RESULT_SUCCESS;
        }
        if (mount.ready) return std::string(mount.name)+":/"+path.substr(std::strlen(mount.source));
    }
#endif
    return path;
}

bool IsDirectory(const std::string &path) {
    struct stat info {};
    return stat(InstalledReadPath(path).c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

bool IsFile(const std::string &path) {
    struct stat info {};
    return stat(InstalledReadPath(path).c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

bool EnsureDirectory(const std::string &path) {
    if (IsDirectory(path)) return true;
    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos && !EnsureDirectory(path.substr(0, slash))) return false;
    return mkdir(path.c_str(), 0777) == 0 || IsDirectory(path);
}

std::string CacheInstalledIcon(const std::string &sourcePath, const std::string &titleId) {
    (void)titleId;
    return BuiltinIconCache::Store(sourcePath,kAppDirectory);
}

std::string ReadTextFile(const std::string &path, std::size_t maximum = 256 * 1024) {
    std::ifstream input(InstalledReadPath(path), std::ios::binary);
    if (!input) return {};
    input.seekg(0, std::ios::end);
    const std::streamoff length = input.tellg();
    if (length <= 0 || static_cast<std::uint64_t>(length) > maximum) return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    input.seekg(0, std::ios::beg);
    input.read(result.data(), length);
    result.resize(static_cast<std::size_t>(input.gcount()));
    return result;
}

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string FileName(const std::string &path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string RelativeLaunchPath(const std::string &path) {
    constexpr const char *prefix = "fs:/vol/external01/";
    if (path.rfind(prefix, 0) == 0) return path.substr(std::strlen(prefix));
    return path;
}

std::string Trim(std::string value);

std::string Trim(std::string value) {
    const auto visible = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), visible));
    value.erase(std::find_if(value.rbegin(), value.rend(), visible).base(), value.end());
    return value;
}

void ReplaceAll(std::string &value, const std::string &from, const std::string &to) {
    std::size_t offset = 0;
    while ((offset = value.find(from, offset)) != std::string::npos) {
        value.replace(offset, from.size(), to);
        offset += to.size();
    }
}

std::string XmlValue(const std::string &xml, const std::string &tag) {
    const std::string opening = "<" + tag;
    const std::string closing = "</" + tag + ">";
    const auto begin = xml.find(opening);
    if (begin == std::string::npos) return {};
    const auto valueBegin = xml.find('>', begin + opening.size());
    const auto end = valueBegin == std::string::npos ? std::string::npos : xml.find(closing, valueBegin + 1);
    if (end == std::string::npos) return {};
    std::string value = xml.substr(valueBegin + 1, end - valueBegin - 1);
    ReplaceAll(value, "&amp;", "&");
    ReplaceAll(value, "&quot;", "\"");
    ReplaceAll(value, "&apos;", "'");
    return Trim(value);
}

// Prefer the console language, then use a deterministic nonempty fallback.
std::string MetaText(const std::string &meta, const std::string &field) {
    return ConsoleLanguage::Select([&](const char *language) {
        return Utf8::OneLine(XmlValue(meta,field+"_"+language));
    });
}

std::string MetaName(const std::string &meta) {
    const auto name = MetaText(meta, "longname");
    return name.empty() ? MetaText(meta, "shortname") : name;
}

std::string DetectVCSystem(const std::string &base,const std::string &meta) {
    if(meta.empty())return {}; // Missing/unmounted source: retry on a later load.
    return WiiUVC::System(XmlValue(meta,"product_code"),IsFile(base+"/code/fw.img"),
        IsDirectory(base+"/content/pceemu"),IsFile(base+"/code/m2engage.rpx"));
}

std::string WiiURegion(const std::string&meta){
    const auto product=XmlValue(meta,"product_code");
    if(product.size()>=4)switch(product.back()){
        case 'E':return "USA";case 'P':return "Europe";case 'J':return "Japan";case 'K':return "Korea";
    }
    const auto mask=XmlValue(meta,"region");
    if(!mask.empty())switch(std::strtoul(mask.c_str(),nullptr,16)){
        case 1:return "Japan";case 2:return "USA";case 4:return "Europe";case 64:return "Korea";
    }
    return ""; // Multi-region/unknown: do not guess.
}

std::string SaveKey(const std::string &titleId, const std::string &folder) {
    const std::string &source = titleId.empty() ? folder : titleId;
    std::string result;
    for (unsigned char c : source) {
        if (std::isalnum(c)) result.push_back(static_cast<char>(std::tolower(c)));
        else if (!result.empty() && result.back() != '_') result.push_back('_');
    }
    while (!result.empty() && result.back() == '_') result.pop_back();
    return result.empty() ? "unknown" : result;
}

std::string FindMainRpx(const std::string &base) {
    const std::string codePath = base + "/code";
    std::string configured = XmlValue(ReadTextFile(codePath + "/cos.xml"), "argstr");
    const auto extension = Lower(configured).find(".rpx");
    if (extension != std::string::npos) {
        configured.resize(extension + 4);
        const auto slash = configured.find_last_of("/\\");
        if (slash != std::string::npos) configured = configured.substr(slash + 1);
        if (IsFile(codePath + "/" + configured)) return configured;
    }

    DIR *directory = opendir(codePath.c_str());
    if (!directory) return {};
    std::vector<std::string> candidates;
    while (dirent *entry = readdir(directory)) {
        const std::string name = entry->d_name;
        if (name.size() > 4 && Lower(name.substr(name.size() - 4)) == ".rpx" && IsFile(codePath + "/" + name)) {
            candidates.push_back(name);
        }
    }
    closedir(directory);
    std::sort(candidates.begin(), candidates.end());
    return candidates.empty() ? std::string() : candidates.front();
}

std::string CleanDiscName(std::string value) {
    const auto extension = value.find_last_of('.');
    if (extension != std::string::npos) value.resize(extension);
    const auto bracket = value.rfind(" [");
    if (bracket != std::string::npos && value.back() == ']') value.resize(bracket);
    std::replace(value.begin(), value.end(), '_', ' ');
    return Trim(value);
}

std::string ExtractId(const std::string &value) {
    const auto close = value.rfind(']');
    const auto open = close == std::string::npos ? std::string::npos : value.rfind('[', close);
    if (open != std::string::npos && close - open == 7) return value.substr(open + 1, 6);
    return {};
}

std::string FindCover(const std::string &base, const std::string &id, const std::string &wiiUMeta = {}) {
    const std::vector<std::string> candidates = {
        base + "/cover.png",
        base + "/cover.tga",
        wiiUMeta,
        id.empty() ? std::string() : std::string(kDevice) + "/covers/" + id + ".png",
        id.empty() ? std::string() : std::string(kDevice) + "/wiiu/apps/usbloader_gx/images/" + id + ".png",
    };
    for (const auto &candidate : candidates) {
        if (!candidate.empty() && IsFile(candidate)) return candidate;
    }
    return {};
}

std::string AsFsPath(std::string path) {
    if (path.rfind("/vol/", 0) == 0) path.insert(0, "fs:");
    return path;
}

std::string FormatTitleId(std::uint64_t titleId) {
    char text[17]{};
    std::snprintf(text, sizeof(text), "%08X%08X", static_cast<unsigned>(titleId >> 32),
                  static_cast<unsigned>(titleId));
    return Lower(text);
}

bool ScanInstalledGames(ScanResult &result, const std::vector<GameEntry> *cached = nullptr) {
    // Keep rejected MCP entries observable on fresh installs and redirected storage.
    const auto diagnostic=[](const char *phase, int code, const char *path="") {
        if (FILE *log=std::fopen("fs:/vol/external01/wiiu/apps/uFlow/installed-scan.log","a")) {
            std::fprintf(log,"%s code=%d path=%s\n",phase,code,path);
            std::fclose(log);
        }
    };
    const int32_t handle = static_cast<int32_t>(MCP_Open());
    diagnostic("mcp-open",handle);
    if (handle < 0) return false;
    const int32_t count = static_cast<int32_t>(MCP_TitleCount(handle));
    diagnostic("mcp-count",count);
    if (count <= 0 || count > 4096) {
        MCP_Close(handle);
        return count == 0;
    }
    const std::size_t bytes = static_cast<std::size_t>(count) * sizeof(MCPTitleListType);
    auto *titles = static_cast<MCPTitleListType *>(memalign(0x40, bytes));
    if (!titles) {
        MCP_Close(handle);
        return false;
    }
    std::memset(titles, 0, bytes);
    uint32_t received = static_cast<uint32_t>(count);
    const int32_t listResult = static_cast<int32_t>(MCP_TitleList(handle, &received, titles, bytes));
    MCP_Close(handle);
    diagnostic("mcp-list",listResult);
    diagnostic("mcp-received",static_cast<int>(received));
    if (listResult >= 0) {
        for (uint32_t index = 0; index < std::min(received, static_cast<uint32_t>(count)); ++index) {
            const auto &title = titles[index];
            const auto titleGroup=title.titleId>>32;
            if (titleGroup==0x00050000ULL || titleGroup==0x00050002ULL)
                diagnostic("mcp-title",static_cast<int>(title.appType),
                    (FormatTitleId(title.titleId)+" "+std::string(title.path,strnlen(title.path,sizeof(title.path)))).c_str());
            if ((title.appType != MCP_APP_TYPE_GAME && title.appType != MCP_APP_TYPE_GAME_WII) ||
                (titleGroup != 0x00050000ULL && !(titleGroup==0x00050002ULL&&title.appType==MCP_APP_TYPE_GAME_WII))) continue;
            GameEntry game;
            game.platform = Platform::WiiU;
            game.installed = true;
            game.installedTitleId = title.titleId;
            game.titleId = FormatTitleId(title.titleId);
            game.absolutePath = AsFsPath(std::string(title.path, strnlen(title.path, sizeof(title.path))));
            game.storage = std::string(title.indexedDevice, strnlen(title.indexedDevice, sizeof(title.indexedDevice)));
            // MCP can also describe redirected titles. An installed entry must
            // point at an actual installed title on MLC or Wii U USB storage.
            const auto titleSuffix="/usr/title/"+game.titleId.substr(0,8)+"/"+game.titleId.substr(8);
            if (game.absolutePath!="fs:/vol/storage_mlc01"+titleSuffix &&
                game.absolutePath!="fs:/vol/storage_usb01"+titleSuffix) { diagnostic("reject-path",0,game.absolutePath.c_str()); continue; }
            if (!IsDirectory(game.absolutePath + "/code")) { diagnostic("reject-code-dir",errno,game.absolutePath.c_str()); continue; }
            if (!IsFile(game.absolutePath + "/code/app.xml")) { diagnostic("reject-app-xml",errno,game.absolutePath.c_str()); continue; }
            diagnostic("accepted",0,game.absolutePath.c_str());
            if (cached) {
                const auto previous = std::find_if(cached->begin(), cached->end(), [&](const auto &entry) {
                    return entry.installed && entry.installedTitleId == game.installedTitleId &&
                        entry.absolutePath == game.absolutePath;
                });
                if (previous != cached->end()) {
                    result.games.push_back(*previous);
                    continue;
                }
            }
            const std::string metaPath = InstalledReadPath(game.absolutePath + "/meta");
            const std::string meta = ReadTextFile(metaPath + "/meta.xml");
            game.name = MetaName(meta);
            if (game.name.empty()) game.name = "INSTALLED TITLE " + game.titleId;
            game.publisher = MetaText(meta, "publisher");
            game.region = WiiURegion(meta);
            game.vcSystem = DetectVCSystem(game.absolutePath,meta);
            game.coverPath = FindCover(metaPath, game.titleId);
            if (game.coverPath.empty()) game.coverPath = CacheInstalledIcon(metaPath + "/iconTex.tga", game.titleId);
            result.games.push_back(std::move(game));
        }
    }
    free(titles);
    return listResult >= 0;
}

using UpdateMetadata = std::map<std::string, std::pair<unsigned long, GameEntry>>;
struct ScanReporter {
    const ScanObserver &observer;
    const ScanResult &result;
    std::string stage;
    void Report(const std::string &path,std::size_t additional=0) const {
        if(observer)observer({stage,path,result.games.size()+additional,0,0});
    }
};

void ReadWiiUMetadata(GameEntry &game, const std::string &base, const std::string &meta) {
    game.vcSystem = DetectVCSystem(base,meta);
    game.name = MetaName(meta);
    game.publisher = MetaText(meta, "publisher");
            game.region = WiiURegion(meta);
    game.coverPath = FindCover(base, game.titleId, base + "/meta/iconTex.tga");
    if(game.coverPath==base+"/meta/iconTex.tga") {
        const auto cached=BuiltinIconCache::Store(game.coverPath,kAppDirectory);
        if(!cached.empty()) game.coverPath=cached;
    }
}

// Returns true for a title directory, including updates/DLC. Do not descend
// into its code/content assets looking for more launchable games.
bool ScanWiiUPath(ScanResult &result, UpdateMetadata &updates, const std::string &base) {
    const std::string app = ReadTextFile(base + "/code/app.xml");
    const std::string appTitleId = Lower(XmlValue(app, "title_id"));
    if (appTitleId.size() == 16 && appTitleId.substr(0, 8) != "00050000") {
        if (appTitleId.substr(0, 8) == "0005000e") {
            GameEntry metadata;
            metadata.titleId = "00050000" + appTitleId.substr(8);
            ReadWiiUMetadata(metadata, base, ReadTextFile(base + "/meta/meta.xml"));
            const auto version = std::strtoul(XmlValue(app, "title_version").c_str(), nullptr, 16);
            const auto previous = updates.find(metadata.titleId);
            if (previous == updates.end() || previous->second.first < version) {
                const auto baseId = metadata.titleId;
                updates[baseId] = {version, std::move(metadata)};
            }
        }
        return true;
    }
    const std::string rpx = FindMainRpx(base);
    const bool hasCode = IsDirectory(base + "/code");
    const bool hasContent = IsDirectory(base + "/content");
    if (rpx.empty() || !hasContent) {
        if (hasCode || hasContent) ++result.invalidWiiU;
        return hasCode || hasContent;
    }
    const std::string meta = ReadTextFile(base + "/meta/meta.xml");
    GameEntry game;
    game.platform = Platform::WiiU;
    game.folder = FileName(base);
    game.absolutePath = base;
    // app.xml identifies the executable type. An update's meta.xml may contain
    // the BASE title ID, so it must never decide whether this is a base game.
    game.titleId = appTitleId.empty() ? Lower(XmlValue(meta, "title_id")) : appTitleId;
    ReadWiiUMetadata(game, base, meta);
    const std::string relativeBase = RelativeLaunchPath(base);
    game.rpxRelative = relativeBase + "/code/" + rpx;
    game.contentRelative = relativeBase + "/content";
    game.codeRelative = relativeBase + "/code";
    game.saveRelative = "wiiu/raw-saves/" + SaveKey(game.titleId, game.folder);
    result.games.push_back(std::move(game));
    return true;
}

void ScanWiiURoot(ScanResult &result, UpdateMetadata &updates, const std::string &absoluteRoot, int depth,const ScanReporter &progress) {
    progress.Report(absoluteRoot);
    if(VCPackage::IsPackageName(absoluteRoot))return;
    if (!IsDirectory(absoluteRoot)) return;
    if (ScanWiiUPath(result, updates, absoluteRoot) || depth <= 0) return;
    DirectoryHandle directory(opendir(absoluteRoot.c_str()),closedir);
    if (!directory) return;
    while (dirent *entry = readdir(directory.get())) {
        const std::string folder = entry->d_name;
        if (folder == "." || folder == "..") continue;
        const std::string base = absoluteRoot + "/" + folder;
        progress.Report(base);
        if (!S_ISDIR(DirectoryEntryMode(*entry,base))) continue;
        ScanWiiURoot(result, updates, base, depth - 1,progress);
    }
}

void AddDiscGame(ScanResult &result, Platform platform, const std::string &path, const std::string &displaySource) {
    GameEntry game;
    game.platform = platform;
    game.absolutePath = path;
    game.folder = displaySource;
    game.titleId = ExtractId(displaySource);
    game.name = CleanDiscName(displaySource);
    if (platform == Platform::Wii) {
        std::string discTitle, discId;
        if (WiiRequest::CheckGame(path, {}, &discTitle, &discId, false).empty()) {
            game.titleId = discId;
            const auto parent = FileName(path.substr(0,path.find_last_of('/')));
            if (ExtractId(parent)==discId) game.name=CleanDiscName(parent);
            else if (game.name.empty() || game.name==discId) game.name=discTitle;
            switch(discId[3]) {
                case 'E': game.region="USA"; break;
                case 'P': game.region="Europe"; break;
                case 'J': game.region="Japan"; break;
                case 'K': game.region="Korea"; break;
            }
        }
    }
    game.storage = path.rfind("usb1:/",0)==0 ? "FAT32 USB" : "SD";
    if (platform == Platform::GameCube) {
        std::string discTitle, discId;
        if (WiiRequest::CheckGameCube(path, {}, &discTitle, &discId).empty()) {
            game.titleId = discId; // real header ID, not an optional folder-name tag
            if (!discTitle.empty()) game.name = discTitle;
        }
    }
    game.coverPath = FindCover(path.substr(0, path.find_last_of('/')), game.titleId);
    result.games.push_back(std::move(game));
}

void ScanDiscRoot(ScanResult &result, Platform platform, const std::string &root, int depth,const ScanReporter &progress) {
    progress.Report(root);
    DirectoryHandle directory(opendir(root.c_str()),closedir);
    if (!directory) return;
    while (dirent *entry = readdir(directory.get())) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        const std::string path = root + "/" + name;
        progress.Report(path);
        const auto mode=DirectoryEntryMode(*entry,path);
        const std::string lower = Lower(name);
        const bool wii = platform == Platform::Wii && lower.size() > 5 && lower.substr(lower.size() - 5) == ".wbfs";
        const bool gameCube = platform == Platform::GameCube && lower.size() > 4 &&
                              lower.substr(lower.size() - 4) == ".iso" && lower != "disc2.iso";
        if (S_ISREG(mode) && (wii || gameCube)) {
            const std::string parent = FileName(root);
            AddDiscGame(result, platform, path,
                        (lower == "game.iso" && !parent.empty()) ? parent : name);
        } else if (depth > 0 && S_ISDIR(mode)) {
            ScanDiscRoot(result, platform, path, depth - 1,progress);
        }
    }
}

std::string FavoriteKey(const GameEntry &game) {
    return std::to_string(static_cast<int>(game.platform)) + "|" + game.absolutePath;
}

std::set<std::string> LoadFavoriteKeys() {
    std::set<std::string> keys;
    std::ifstream input(kFavoritesFile);
    std::string line;
    while (std::getline(input, line)) {
        line = Trim(line);
        if (!line.empty()) keys.insert(line);
    }
    return keys;
}

template <typename T>
bool WriteValue(std::ofstream &output, const T &value) {
    output.write(reinterpret_cast<const char *>(&value), sizeof(value));
    return static_cast<bool>(output);
}

template <typename T>
bool ReadValue(std::ifstream &input, T &value) {
    input.read(reinterpret_cast<char *>(&value), sizeof(value));
    return static_cast<bool>(input);
}

bool WriteCacheString(std::ofstream &output, const std::string &value) {
    if (value.size() > kLibraryCacheMaxString) return false;
    const auto length = static_cast<std::uint32_t>(value.size());
    if (!WriteValue(output, length)) return false;
    output.write(value.data(), static_cast<std::streamsize>(value.size()));
    return static_cast<bool>(output);
}

struct CacheReader {
    std::ifstream input;
    std::size_t payloadBytes = 0;

    bool String(std::string &value) {
        std::uint32_t length = 0;
        if (!ReadValue(input, length) || length > kLibraryCacheMaxString ||
            length > kLibraryCacheMaxBytes - payloadBytes) return false;
        payloadBytes += length;
        value.assign(length, '\0');
        if (length) input.read(value.data(), static_cast<std::streamsize>(length));
        return static_cast<bool>(input);
    }
};

bool WriteCacheGame(std::ofstream &output, const GameEntry &game) {
    if(game.sourceMedia){auto source=game;RestoreSourceMedia(source);return WriteCacheGame(output,source);}
    const auto platform = static_cast<std::uint8_t>(game.platform);
    const auto launcher = static_cast<std::uint8_t>(game.launcher);
    const std::uint8_t flags = (game.installed ? 1 : 0) | (game.favorite ? 2 : 0);
    if (!WriteValue(output, platform) || !WriteValue(output, launcher) || !WriteValue(output, flags) ||
        !WriteValue(output, game.installedTitleId)) return false;
    const std::array<const std::string *, 26> values{{
        &game.libraryId, &game.name, &game.publisher, &game.titleId, &game.folder, &game.absolutePath,
        &game.coverPath, &game.fullCoverPath, &game.backgroundPath, &game.logoPath, &game.previewPath,
        &game.description, &game.developer, &game.genre, &game.region, &game.rating, &game.releaseYear,
        &game.players, &game.rpxRelative, &game.contentRelative, &game.codeRelative, &game.saveRelative,
        &game.storage, &game.backCoverPath, &game.spinePath, &game.defaultSleevePath,
    }};
    for (const auto *value : values) if (!WriteCacheString(output, *value)) return false;
    if(!WriteValue(output,game.defaultBackEnd) || !WriteValue(output,game.defaultFrontStart))return false;
    const uint32_t count=game.installPackages.size();if(count>64||!WriteValue(output,count))return false;
    for(const auto &p:game.installPackages){uint8_t kind=static_cast<uint8_t>(p.kind);
        if(!WriteValue(output,p.titleId)||!WriteValue(output,p.bytes)||!WriteValue(output,p.version)||!WriteValue(output,kind)||
           !WriteCacheString(output,p.path)||!WriteCacheString(output,p.error))return false;
    }
    return WriteCacheString(output,game.vcSystem) && WriteCacheString(output,game.physicalMediaPath) && WriteCacheString(output,game.cartridgeLabelPath);
}

bool ReadCacheGame(CacheReader &reader, GameEntry &game,std::uint32_t version) {
    std::uint8_t platform = 0, launcher = 0, flags = 0;
    if (!ReadValue(reader.input, platform) || !ReadValue(reader.input, launcher) || !ReadValue(reader.input, flags) ||
        !ReadValue(reader.input, game.installedTitleId) || platform > static_cast<std::uint8_t>(Platform::Files) ||
        launcher > static_cast<std::uint8_t>(GameLauncher::USBLoaderGX)) return false;
    game.platform = static_cast<Platform>(platform);
    game.launcher = static_cast<GameLauncher>(launcher);
    game.installed = (flags & 1) != 0;
    game.favorite = (flags & 2) != 0;
    const std::array<std::string *, 26> values{{
        &game.libraryId, &game.name, &game.publisher, &game.titleId, &game.folder, &game.absolutePath,
        &game.coverPath, &game.fullCoverPath, &game.backgroundPath, &game.logoPath, &game.previewPath,
        &game.description, &game.developer, &game.genre, &game.region, &game.rating, &game.releaseYear,
        &game.players, &game.rpxRelative, &game.contentRelative, &game.codeRelative, &game.saveRelative,
        &game.storage, &game.backCoverPath, &game.spinePath, &game.defaultSleevePath,
    }};
    for (auto *value : values) if (!reader.String(*value)) return false;
    if(!ReadValue(reader.input,game.defaultBackEnd) || !ReadValue(reader.input,game.defaultFrontStart))return false;
    if(!((game.defaultBackEnd==0 && game.defaultFrontStart==0) ||
         (game.defaultBackEnd>0 && game.defaultBackEnd<game.defaultFrontStart && game.defaultFrontStart<1)))return false;
    uint32_t count=0;if(!ReadValue(reader.input,count)||count>64)return false;
    for(uint32_t i=0;i<count;++i){TitleInstall::Package p;uint8_t kind;
        if(!ReadValue(reader.input,p.titleId)||!ReadValue(reader.input,p.bytes)||!ReadValue(reader.input,p.version)||!ReadValue(reader.input,kind)||kind>2||
           !reader.String(p.path)||!reader.String(p.error))return false;
        p.kind=static_cast<TitleInstall::Kind>(kind);p.selected=p.error.empty()&&std::none_of(game.installPackages.begin(),game.installPackages.end(),[&](const auto&old){return old.kind==p.kind;});game.installPackages.push_back(std::move(p));
    }
    if(version>=8&&!reader.String(game.vcSystem))return false;
    if(version>=9&&!reader.String(game.physicalMediaPath))return false;
    if(version>=11&&!reader.String(game.cartridgeLabelPath))return false;
    return !game.absolutePath.empty();
}

} // namespace

std::string ReadROMRegion(const GameEntry&game){
    // ROM identity takes precedence over downloaded metadata, including old caches.
    if((game.platform==Platform::Wii||game.platform==Platform::GameCube)&&game.titleId.size()==6){
        switch(game.titleId[3]){case 'E':return "USA";case 'P':case 'D':case 'F':case 'I':case 'S':case 'H':case 'X':case 'Y':return "Europe";case 'J':return "Japan";case 'K':return "Korea";}
    }
    if(game.platform==Platform::WiiU&&!game.absolutePath.empty()){
        const auto native=WiiURegion(ReadTextFile(game.absolutePath+"/meta/meta.xml"));if(!native.empty())return native;
    }
    const auto at=game.absolutePath.find_last_of("/\\");
    auto mask=MediaNameMatch::RegionMask(game.absolutePath.substr(at==std::string::npos?0:at+1));
    if(!mask)mask=MediaNameMatch::RegionMask(game.name);
    if(mask){std::string result;for(const auto&[bit,label]:std::vector<std::pair<unsigned,std::string>>{{1,"USA"},{2,"Europe"},{4,"Japan"},{8,"Korea"}})if(mask&bit){if(!result.empty())result+=" / ";result+=label;}return result;}
    return "";
}
std::string ReadGameRegion(const GameEntry&game){const auto region=ReadROMRegion(game);return region.empty()?game.region:region;}


const char *PlatformName(Platform platform) {
    switch (platform) {
        case Platform::WiiU: return "Nintendo Wii U";
        case Platform::Wii: return "Nintendo Wii";
        case Platform::GameCube: return "Nintendo GameCube";
        case Platform::Files: return "FILES";
    }
    return "UNKNOWN";
}

const char *DefaultLibraryId(Platform platform) {
    switch (platform) {
        case Platform::WiiU: return "wiiu";
        case Platform::Wii: return "wii";
        case Platform::GameCube: return "gamecube";
        case Platform::Files: return "files";
    }
    return "library";
}

std::vector<LibraryDefinition> LoadLibraries() {
    std::vector<LibraryDefinition> libraries;
    auto input=SavedFile::Open(kLibrariesFile); std::string line;
    while (std::getline(input,line)) {
        std::vector<std::string> parts; std::size_t start=0, end;
        while ((end=line.find('\t',start))!=std::string::npos) { parts.push_back(line.substr(start,end-start)); start=end+1; }
        parts.push_back(line.substr(start)); if(parts.size()<7) continue;
        LibraryDefinition library; library.id=Trim(parts[0]); library.name=Trim(parts[1]);
        const auto parser=Lower(parts[2]); library.parser=parser=="wii"?Platform::Wii:parser=="gamecube"?Platform::GameCube:parser=="files"?Platform::Files:Platform::WiiU;
        library.launcher=Lower(parts[3])=="usbloadergx"?GameLauncher::USBLoaderGX:GameLauncher::WiiFlow;
        library.extensions=Trim(parts[4]); try { library.enabled=std::stoi(parts[5])!=0; library.order=std::stoi(parts[6]); } catch(...) { continue; }
        if(parts.size()>7) library.launcherId=Trim(parts[7]);
        const auto extensions=Lower(library.extensions);
        if(!PluginContentTypes::Owned(library.id) && extensions==".nes")library.extensions=VCSystems::Find("nes")->extensions;
        const auto preset=CaseProfiles::For(library.id,library.launcherId,library.extensions);
        library.caseWidthMm=preset.width;library.caseHeightMm=preset.height;library.caseThicknessMm=preset.thickness;
        // Old configurations have no dimensions; retain their platform defaults.
        const auto dimension=[&](std::size_t index,int fallback,int minimum,int maximum) {
            if(parts.size()<=index) return fallback;
            try { std::size_t used=0; const auto value=Trim(parts[index]); int n=std::stoi(value,&used);
                return used==value.size()&&n>=minimum&&n<=maximum?n:fallback;
            } catch(...) { return fallback; }
        };
        library.caseWidthMm=dimension(8,library.caseWidthMm,50,200);
        library.caseHeightMm=dimension(9,library.caseHeightMm,50,250);
        library.caseThicknessMm=dimension(10,library.caseThicknessMm,2,40);
        // Migrate only uFlow's former SNES preset.  A user-authored size remains
        // authoritative, while existing installs gain the sideways carton
        // profile used by the supplied Full Sleeve and Front Cover collections.
        if(preset.sidewaysSleeve && library.caseWidthMm==178 &&
           library.caseHeightMm==125 && library.caseThicknessMm==30) {
            library.caseWidthMm=preset.width;
            library.caseHeightMm=preset.height;
            library.caseThicknessMm=preset.thickness;
        }
        if(parts.size()>12)library.mediaByContentType=Trim(parts[12])=="1";
        if(parts.size()>13&&PreparedModels::Valid(Trim(parts[13]),true))library.boxModel=Trim(parts[13]);
        if(parts.size()>14&&PreparedModels::Valid(Trim(parts[14]),false))library.mediaModel=Trim(parts[14]);
        if(parts.size()>16){const int type=std::atoi(parts[15].c_str()),layout=std::atoi(parts[16].c_str());
            if(type>=0&&type<CoverPresentation::TypeCount&&layout>=0&&layout<CoverPresentation::LayoutCount(type)){library.viewType=type;library.viewLayout=layout;}}
        if(parts.size()>17){try{size_t used=0;const auto field=Trim(parts[17]);const int color=std::stoi(field,&used);
            if(used==field.size()&&color>=-1&&color<=0xffffff)library.boxColor=color;}catch(...){} }
        // A tagged tail is portable across public and console config variants.
        for(size_t i=18;i+3<parts.size();++i)if(parts[i]=="@plugin-defaults-1"){
            library.pluginName=parts[i+1];library.pluginExtensions=parts[i+2];library.pluginLauncher=parts[i+3];break;
        }
        // Older installers wrote DVD dimensions for every system. Upgrade only
        // that legacy tuple; custom sizes and versioned saves remain untouched.
        if(parts.size()<12 && library.caseWidthMm==135 && library.caseHeightMm==190 && library.caseThicknessMm==14) {
            library.caseWidthMm=preset.width;library.caseHeightMm=preset.height;library.caseThicknessMm=preset.thickness;
        }
        if(!library.id.empty()&&!library.name.empty()) libraries.push_back(std::move(library));
    }
    if(!input.is_open()) libraries={{"wiiu","Wii U",Platform::WiiU,GameLauncher::WiiFlow,".rpx",true,0},{"wii","Wii",Platform::Wii,GameLauncher::WiiFlow,".wbfs",true,1},{"gamecube","GameCube",Platform::GameCube,GameLauncher::WiiFlow,".iso,.gcm",true,2}};
    for(auto &library:libraries) library.name=SystemNames::Display(library.id,library.name);
    if(!input.is_open())for(auto &library:libraries){const auto models=PreparedModels::For(library.id);library.boxModel=models.box;library.mediaModel=models.media;}
    if(TitleInstall::Available()&&std::none_of(libraries.begin(),libraries.end(),[](const auto&l){return l.id=="install";}))
        libraries.push_back({"install","Install Content",Platform::WiiU,GameLauncher::WiiFlow,".tmd",true,100,"title-installer"});
    PluginContentTypes::Merge(libraries);
    std::sort(libraries.begin(),libraries.end(),[](const auto&a,const auto&b){return a.order<b.order;}); return libraries;
}

bool SaveLibraries(const std::vector<LibraryDefinition> &libraries,bool invalidateCache,std::string *error) {
    if(error)error->clear();
    const auto fail=[&](const std::string &message,int code=0){if(error)*error=message+(code?": "+std::string(std::strerror(code)):"");return false;};
    std::set<std::string> ids;
    for(const auto &l:libraries) if(l.id.empty() || l.name.empty() || !ids.insert(l.id).second ||
        (l.id+l.name+l.extensions+l.launcherId).find_first_of("\t\r\n")!=std::string::npos ||
        l.caseWidthMm<50||l.caseWidthMm>200||l.caseHeightMm<50||l.caseHeightMm>250||
        l.boxColor< -1||l.boxColor>0xffffff||l.caseThicknessMm<2||l.caseThicknessMm>40||!PreparedModels::Valid(l.boxModel,true)||!PreparedModels::Valid(l.mediaModel,false)||l.viewType< -1||l.viewType>=CoverPresentation::TypeCount||
        (l.viewType>=0&&(l.viewLayout<0||l.viewLayout>=CoverPresentation::LayoutCount(l.viewType)))) return fail("Invalid content type: "+l.name);
    EnsureDirectory(kAppDirectory);
    // Use a fresh staging name: a stale .tmp may be locked or read-only on FAT.
    static unsigned serial=0;std::string temporary;struct stat info{};
    do{temporary=std::string(kLibrariesFile)+".write-"+std::to_string(++serial);}while(stat(temporary.c_str(),&info)==0);
    std::ostringstream output;
    for(const auto &library:libraries){
        output<<library.id<<'\t'<<library.name<<'\t'<<DefaultLibraryId(library.parser)<<'\t'<<(library.launcher==GameLauncher::USBLoaderGX?"usbloadergx":"wiiflow")<<'\t'<<library.extensions<<'\t'<<library.enabled<<'\t'<<library.order<<'\t'<<library.launcherId<<'\t'<<library.caseWidthMm<<'\t'<<library.caseHeightMm<<'\t'<<library.caseThicknessMm<<"\t1\t"<<library.mediaByContentType<<'\t'<<library.boxModel<<'\t'<<library.mediaModel<<'\t'<<library.viewType<<'\t'<<library.viewLayout<<'\t'<<library.boxColor;
        if(!library.pluginName.empty())output<<"\t\t@plugin-defaults-1\t"<<library.pluginName<<'\t'<<library.pluginExtensions<<'\t'<<library.pluginLauncher;
        output<<'\n';
    }
    // Keep customizations for a temporarily uninstalled plugin across unrelated edits.
    auto previous=SavedFile::Open(kLibrariesFile);
    for(std::string line;std::getline(previous,line);){
        auto id=line.substr(0,line.find('\t'));
        if(PluginContentTypes::Owned(id) && !ids.contains(id))output<<line<<'\n';
    }
    previous.close();
    const auto bytes=output.str();errno=0;
    FILE *file=std::fopen(temporary.c_str(),"wb");
    if(!file)return fail("Cannot open content-type staging file",errno);
    bool ok=std::fwrite(bytes.data(),1,bytes.size(),file)==bytes.size();int code=errno;
    if(std::fflush(file)!=0){ok=false;code=errno;}
    if(std::fclose(file)!=0){ok=false;code=errno;}
    if(!ok){std::remove(temporary.c_str());return fail("Cannot write content types",code?code:EIO);}
    errno=0;
    if(!SavedFile::Commit(temporary,kLibrariesFile)){code=errno;std::remove(temporary.c_str());return fail("Cannot replace content types",code?code:EIO);}
    if(invalidateCache)InvalidateLibraryCache();
    return true;
}

std::vector<ContentSource> LoadContentSources() {
    std::vector<ContentSource> sources;
    auto input=SavedFile::Open(kSourcesFile);
    const bool hasSavedConfiguration = static_cast<bool>(input);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto first = line.find('\t');
        const auto second = first == std::string::npos ? std::string::npos : line.find('\t', first + 1);
        const auto third = second == std::string::npos ? std::string::npos : line.find('\t', second + 1);
        if (third == std::string::npos) continue;
        ContentSource source;
        const std::string type = Lower(line.substr(0, first));
        if (type == "wiiu") source.platform = Platform::WiiU;
        else if (type == "wii") source.platform = Platform::Wii;
        else if (type == "gamecube") source.platform = Platform::GameCube;
        else if (type == "files") source.platform = Platform::Files;
        else continue;
        try {
            source.enabled = std::stoi(line.substr(first + 1, second - first - 1)) != 0;
            source.depth = std::clamp(std::stoi(line.substr(second + 1, third - second - 1)), 0, 8);
        } catch (...) {
            continue;
        }
        const auto fourth = line.find('\t', third + 1);
        source.path = Trim(line.substr(third + 1, fourth == std::string::npos ? std::string::npos : fourth-third-1));
        source.libraryId = DefaultLibraryId(source.platform);
        if(fourth != std::string::npos) {
            const auto fifth = line.find('\t', fourth + 1);
            if(Trim(line.substr(fourth+1, fifth == std::string::npos ? std::string::npos : fifth-fourth-1)) == "usbloadergx")
                source.launcher = GameLauncher::USBLoaderGX;
            // Sixth field is optional so old installations keep working unchanged.
            if(fifth != std::string::npos) {
                const auto sixth = line.find('\t', fifth+1);
                const std::string library = Trim(line.substr(fifth+1, sixth==std::string::npos?std::string::npos:sixth-fifth-1));
                if(sixth!=std::string::npos) {
                    const auto seventh=line.find('\t',sixth+1);
                    source.launcherId=Trim(line.substr(sixth+1,seventh==std::string::npos?std::string::npos:seventh-sixth-1));
                    if(seventh!=std::string::npos)source.autoSortVC=Trim(line.substr(seventh+1))=="1";
                }
                if(!library.empty()) source.libraryId = library;
            }
        }
        while (source.path.size() > 1 && source.path.back() == '/') source.path.pop_back();
        if (!source.path.empty()) sources.push_back(std::move(source));
    }
    if (!hasSavedConfiguration) {
        sources = {
            {Platform::WiiU, std::string(kDevice) + "/wiiu/raw-games", true, 3, GameLauncher::WiiFlow, "wiiu"},
            {Platform::WiiU, std::string(kDevice) + "/wiiu/games", true, 3, GameLauncher::WiiFlow, "wiiu"},
            {Platform::Wii, std::string(kDevice) + "/wbfs", true, 3, GameLauncher::WiiFlow, "wii"},
            {Platform::GameCube, std::string(kDevice) + "/games", true, 3, GameLauncher::WiiFlow, "gamecube"},
        };
    }
    if(TitleInstall::Available()&&std::none_of(sources.begin(),sources.end(),[](const auto&s){return s.libraryId=="install";}))
        sources.push_back({Platform::WiiU,std::string(kDevice)+"/install",true,3,GameLauncher::WiiFlow,"install","title-installer"});
    return sources;
}

bool SaveContentSources(const std::vector<ContentSource> &sources,bool invalidateCache) {
    EnsureDirectory(kAppDirectory);
    for(const auto &s:sources)if((s.path+s.libraryId+s.launcherId).find_first_of("\t\r\n")!=std::string::npos)return false;
    const std::string temporary=std::string(kSourcesFile)+".tmp";
    std::ofstream output(temporary, std::ios::trunc);
    for (const auto &source : sources) {
        const char *type = DefaultLibraryId(source.platform);
        output << type << '\t' << (source.enabled ? 1 : 0) << '\t'
               << std::clamp(source.depth, 0, 8) << '\t' << source.path << '\t'
               << (source.launcher == GameLauncher::USBLoaderGX ? "usbloadergx" : "wiiflow") << '\t'
               << (source.libraryId.empty() ? DefaultLibraryId(source.platform) : source.libraryId) << '\t' << source.launcherId << '\t' << source.autoSortVC << '\n';
    }
    output.flush();
    const bool ok=static_cast<bool>(output);output.close();
    const bool saved = ok&&!output.fail()&&SavedFile::Commit(temporary,kSourcesFile);
    if (saved&&invalidateCache) InvalidateLibraryCache();
    return saved;
}

std::vector<std::string> ListDirectories(const std::string &path, const BrowserCancelled &cancelled, std::string *error) {
    std::vector<std::string> directories;
    if(error)error->clear();
    const auto canOpen=[&](const std::string &candidate){
        if(cancelled && cancelled())return false;
        DIR *dir=opendir(candidate.c_str());if(!dir)return false;
        closedir(dir);return true;
    };
    BrowserPath::AddNamespaceEntries(path,directories,canOpen);
    if(cancelled && cancelled())return {};
    DIR *directory = opendir(path.c_str());
    if(!directory && !BrowserPath::Container(path) && error)*error="CANNOT OPEN FOLDER";
    if (directory) {
    while (!cancelled || !cancelled()) {
        errno=0;
        dirent *entry=readdir(directory);
        if(!entry){if(errno && errno!=ENOENT && error)*error="FOLDER READ FAILED";break;}
        const std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        const auto child=BrowserPath::Child(path,name);
        if (S_ISDIR(DirectoryEntryMode(*entry,child))||(BrowserPath::Container(path)&&canOpen(child))) directories.push_back(name);
    }
    closedir(directory);
    }
    if(cancelled && cancelled())return {};
    std::sort(directories.begin(), directories.end(), [](const std::string &left, const std::string &right) {
        return Lower(left) < Lower(right);
    });
    directories.erase(std::unique(directories.begin(),directories.end()),directories.end());
    return directories;
}

bool DirectoryExists(const std::string &path) {
    return IsDirectory(path);
}

static bool MatchesExtension(const std::string &name,const std::string &extensions) {
    const auto dot=name.find_last_of('.');if(dot==std::string::npos)return false;
    const auto ext=Lower(name.substr(dot));std::istringstream list(extensions);std::string candidate;
    while(std::getline(list,candidate,',')){
        candidate=Lower(Trim(candidate));if(!candidate.empty()&&candidate.front()!='.')candidate='.'+candidate;
        if(candidate==ext)return true;
    }
    return false;
}
static void ScanFiles(ScanResult &result,const std::string &path,int depth,const std::string &extensions,const ScanReporter &progress) {
    progress.Report(path);
    DirectoryHandle dir(opendir(path.c_str()),closedir); if(!dir) return;
    std::map<std::string,GameEntry> local;
    while(auto *entry=readdir(dir.get())) {
        std::string name=entry->d_name; if(name=="."||name=="..") continue;
        const auto full=path+"/"+name;
        progress.Report(full,local.size());
        const auto mode=DirectoryEntryMode(*entry,full);
        if(VCPackage::IsPackageName(full)){
            GameEntry source,target;
            if(VCPackage::Load(full,source,target)&&MatchesExtension(source.absolutePath,extensions))local[source.absolutePath]=std::move(source);
            continue; // Never scan ROMs/BIOS from inside a package, even if damaged.
        }
        if(S_ISDIR(mode)) { if(depth>0) ScanFiles(result,full,depth-1,extensions,progress); continue; }
        if(MatchesExtension(name,extensions)&&S_ISREG(mode)){
            if(RomArchive::Ext(name)==".zip"&&extensions.find(".nes")!=std::string::npos&&VCSystems::File(full)!="nes")continue;
            GameEntry game;game.platform=Platform::Files;game.name=name.substr(0,name.find_last_of('.'));game.folder=name;game.absolutePath=full;
            local.emplace(full,std::move(game)); // Package metadata wins in either directory order.
        }
    }
    for(auto &[path,game]:local)result.games.push_back(std::move(game));
}

ScanResult ScanLibrary(const ScanObserver &observer) {
    ScanResult result;
    ScanReporter progress{observer,result,"READING INSTALLED GAMES"};
    progress.Report("");
    UpdateMetadata updates;
    EnsureDirectory(std::string(kDevice) + "/wiiu/raw-saves");
    EnsureDirectory(kAppDirectory);
    ScanInstalledGames(result);
    progress.stage="READING LIBRARY SETTINGS";progress.Report("");
    const auto libraries=LoadLibraries();
    const auto legacyInjections=VCPackage::LegacySources();
    const auto sources=LoadContentSources();
    const auto enabled=std::count_if(sources.begin(),sources.end(),[](const auto &s){return s.enabled;});
    std::size_t sourceIndex=0;
    for (const auto &source : sources) {
        if(source.enabled){progress.stage="SCANNING SOURCE "+std::to_string(++sourceIndex)+" OF "+std::to_string(enabled);progress.Report(source.path);}
        if (!source.enabled || !IsDirectory(source.path)) continue;
        auto definition=std::find_if(libraries.begin(),libraries.end(),[&](const auto &l){return l.id==source.libraryId;});
        if(definition==libraries.end() && PluginContentTypes::Owned(source.libraryId))continue;
        if(definition!=libraries.end()&&!definition->enabled) continue;
        const auto parser=definition==libraries.end()?source.platform:definition->parser;
        const auto firstNew = result.games.size();
        if(source.libraryId=="install") {
            if(!TitleInstall::Available())continue;
            for(auto &group:TitleInstall::Scan(source.path,source.depth)){
                GameEntry g;g.platform=Platform::WiiU;g.libraryId="install";g.titleId=TitleInstall::Id(group.id);g.name=group.name;
                g.folder=group.name;g.absolutePath="install:"+g.titleId;g.storage="SD installation packages";g.installPackages=std::move(group.packages);
                result.games.push_back(std::move(g));
            }
        }
        else if (parser == Platform::WiiU) ScanWiiURoot(result, updates, source.path, source.depth,progress);
        else if(parser==Platform::Files) {
            const auto extensions=definition==libraries.end()?"":definition->extensions;
            ScanFiles(result,source.path,source.depth,extensions,progress);
            auto prefix=source.path;while(!prefix.empty()&&prefix.back()=='/')prefix.pop_back();prefix+='/';
            for(const auto &saved:legacyInjections){
                if(saved.absolutePath.rfind(prefix,0)!=0||!MatchesExtension(saved.absolutePath,extensions))continue;
                const auto tail=saved.absolutePath.substr(prefix.size());
                if(std::count(tail.begin(),tail.end(),'/')>source.depth)continue;
                if(std::none_of(result.games.begin()+firstNew,result.games.end(),[&](const auto &g){return g.absolutePath==saved.absolutePath;}))result.games.push_back(saved);
            }
        }
        else ScanDiscRoot(result, parser, source.path, source.depth,progress);
        for(size_t i=firstNew;i<result.games.size();++i) {
            result.games[i].launcher=source.launcher;
            result.games[i].libraryId=source.libraryId.empty() ? DefaultLibraryId(source.platform) : source.libraryId;
        }
    }

    // One install entry per title even when game/update/DLC use different sources.
    std::vector<GameEntry> merged;std::map<std::string,size_t> installGroups;
    for(auto &g:result.games){
        if(g.installPackages.empty()){merged.push_back(std::move(g));continue;}
        auto [it,inserted]=installGroups.emplace(g.titleId,merged.size());
        if(inserted){merged.push_back(std::move(g));continue;}
        auto &target=merged[it->second];
        if(std::any_of(g.installPackages.begin(),g.installPackages.end(),[](const auto&p){return p.kind==TitleInstall::Kind::Game;}))target.name=g.name;
        for(auto &p:g.installPackages)if(std::none_of(target.installPackages.begin(),target.installPackages.end(),[&](const auto&old){return old.path==p.path;}))target.installPackages.push_back(std::move(p));
    }
    result.games=std::move(merged);
    for(auto &g:result.games)if(!g.installPackages.empty()){
        std::sort(g.installPackages.begin(),g.installPackages.end(),[](const auto&a,const auto&b){return a.kind==b.kind?a.version>b.version:a.kind<b.kind;});
        std::array<bool,3> seen{};for(auto &p:g.installPackages){p.selected=!seen[int(p.kind)]&&p.error.empty();seen[int(p.kind)]=true;}
    }
    progress.stage="RESOLVING GAME METADATA";progress.Report("");
    std::set<std::string> installedIds;
    for (const auto &game : result.games) if (game.installed && !game.titleId.empty()) installedIds.insert(game.titleId);
    result.games.erase(std::remove_if(result.games.begin(), result.games.end(), [&](const GameEntry &game) {
        return game.installPackages.empty() && !game.installed && game.platform == Platform::WiiU && !game.titleId.empty() && installedIds.contains(game.titleId);
    }), result.games.end());

    const auto favorites = LoadFavoriteKeys();
    for (auto &game : result.games) {
        progress.Report(game.absolutePath);
        if (!game.installed && game.platform == Platform::WiiU) {
            const auto update = updates.find(game.titleId);
            if (update != updates.end()) {
                const auto &metadata = update->second.second;
                if (game.name.empty()) game.name = metadata.name;
                if (game.publisher.empty()) game.publisher = metadata.publisher;
                if (game.coverPath.empty()) game.coverPath = metadata.coverPath;
            }
            if (game.name.empty()) game.name = CleanDiscName(game.folder);
        }
        game.favorite = favorites.contains(FavoriteKey(game));
    }
    EnrichLibraryMedia(result.games,observer);
    // Installation packages share the game's existing Wii U artwork/metadata.
    std::vector<GameEntry> installArt;
    for(const auto &g:result.games)if(!g.installPackages.empty()){installArt.push_back(g);installArt.back().libraryId="wiiu";}
    if(!installArt.empty()){
        EnrichLibraryMedia(installArt,observer);size_t index=0;
        for(auto &g:result.games)if(!g.installPackages.empty()){const auto id=g.libraryId;g=std::move(installArt[index++]);g.libraryId=id;}
    }
    progress.stage="SORTING LIBRARY";progress.Report("");
    std::sort(result.games.begin(), result.games.end(), [](const GameEntry &left, const GameEntry &right) {
        const std::string leftName = Lower(left.name);
        const std::string rightName = Lower(right.name);
        if (leftName != rightName) return leftName < rightName;
        return left.absolutePath < right.absolutePath;
    });
    result.games.erase(std::unique(result.games.begin(), result.games.end(), [](const GameEntry &left, const GameEntry &right) {
        return left.absolutePath == right.absolutePath;
    }), result.games.end());
    progress.Report("");
    return result;
}

bool MergeInstalledPackages(std::vector<GameEntry> &games) {
    std::vector<GameEntry> added;
    const auto favorites=LoadFavoriteKeys();
    for(const auto &source:games)for(const auto &p:source.installPackages) {
        if(p.kind!=TitleInstall::Kind::Game || (p.titleId>>32)!=0x50000)continue;
        for(int target=0;target<2;++target) {
            if(p.installedVersion[target]<0)continue;
            const auto id=TitleInstall::Id(p.titleId);
            const auto path=std::string("fs:/vol/storage_")+(target?"usb01":"mlc01")+"/usr/title/00050000/"+id.substr(8);
            const auto exists=[&](const auto &g){return g.installed&&g.installedTitleId==p.titleId&&g.absolutePath==path;};
            if(std::any_of(games.begin(),games.end(),exists)||std::any_of(added.begin(),added.end(),exists))continue;
            // The MCP title/version query is the installation evidence. Access to
            // code/app.xml is not required to add a directly launchable title.
            GameEntry game=source;
            game.libraryId="wiiu";game.platform=Platform::WiiU;
            game.installPackages.clear();game.installed=true;game.installedTitleId=p.titleId;
            game.titleId=id;game.absolutePath=path;game.folder.clear();
            game.vcSystem=DetectVCSystem(path,ReadTextFile(path+"/meta/meta.xml"));
            game.navigationLibraryId.clear();
            game.storage=target?"usb":"mlc";
            game.rpxRelative.clear();game.contentRelative.clear();game.codeRelative.clear();game.saveRelative.clear();
            game.privateInjectionStage=false;
            game.favorite=game.favorite||favorites.contains(FavoriteKey(game));
            for(const auto &old:games)if(old.installPackages.empty()&&old.titleId==id)game.favorite=game.favorite||old.favorite;
            added.push_back(std::move(game));
        }
    }
    if(added.empty())return false;
    // Match the scanner's installed-over-raw preference without touching other titles.
    games.erase(std::remove_if(games.begin(),games.end(),[&](const auto &g){
        return !g.installed&&g.installPackages.empty()&&g.platform==Platform::WiiU&&
            std::any_of(added.begin(),added.end(),[&](const auto &a){return a.titleId==g.titleId;});
    }),games.end());
    for(auto &game:added)games.push_back(std::move(game));
    std::sort(games.begin(),games.end(),[](const auto &a,const auto &b){
        const auto left=Lower(a.name),right=Lower(b.name);
        return left==right?a.absolutePath<b.absolutePath:left<right;
    });
    return true;
}

std::size_t AddDiscoveredGames(std::vector<GameEntry> &games, std::vector<GameEntry> discovered) {
    // Paths identify separate launchable copies; title identity also prevents a
    // swapped USB device's different game at the same path from being discarded.
    const auto key=[](const GameEntry &g) {
        return Lower(g.absolutePath)+"\t"+Lower(g.titleId)+"\t"+std::to_string(g.installedTitleId);
    };
    std::set<std::string> known;
    for(const auto &game:games)known.insert(key(game));
    const auto before=games.size();
    bool repaired=false;
    for(auto &game:discovered) {
        // Repair old Wii scans that stored only the filename, without duplicating
        // the same file or discarding offline entries and user metadata.
        auto old=games.end();
        if(game.platform==Platform::Wii && !game.titleId.empty())
            old=std::find_if(games.begin(),games.end(),[&](const auto &g) {
                return g.platform==Platform::Wii && !g.installed && g.titleId.empty() &&
                    Lower(g.absolutePath)==Lower(game.absolutePath);
            });
        if(old!=games.end()) {
            known.erase(key(*old));
            old->titleId=game.titleId;
            if(old->name.empty() || old->name==CleanDiscName(FileName(old->absolutePath)))old->name=game.name;
            if(old->region.empty())old->region=game.region;
            if(old->storage.empty())old->storage=game.storage;
            known.insert(key(*old));
            SetGameMedia(*old,CaptureGameMedia(game));
            for(auto field:{&GameEntry::publisher,&GameEntry::developer,&GameEntry::description,
                            &GameEntry::genre,&GameEntry::rating,&GameEntry::releaseYear,&GameEntry::players})
                if(((*old).*field).empty())(*old).*field=game.*field;
            repaired=true;
        } else if(known.insert(key(game)).second)games.push_back(std::move(game));
    }
    if(repaired || games.size()!=before)std::stable_sort(games.begin(),games.end(),[](const auto &a,const auto &b) {
        const auto left=Lower(a.name),right=Lower(b.name);
        return left==right?a.absolutePath<b.absolutePath:left<right;
    });
    return games.size()-before;
}

bool RefreshInstalledGames(std::vector<GameEntry> &games, bool keepMissing) {
    ScanResult installed;
    // A failed system query must not discard the last known installed catalog.
    if (!ScanInstalledGames(installed, &games)) return false;
    std::vector<GameEntry> added;
    for (const auto &game : installed.games) {
        if (std::none_of(games.begin(), games.end(), [&](const auto &old) {
            return old.installed && old.installedTitleId == game.installedTitleId && old.absolutePath == game.absolutePath;
        })) added.push_back(game);
    }
    if(keepMissing) {
        if(added.empty())return false;
        EnrichLibraryMedia(added);
        return AddDiscoveredGames(games,std::move(added))!=0;
    }
    const auto oldCount = std::count_if(games.begin(), games.end(), [](const auto &g) { return g.installed; });
    if (added.empty() && static_cast<std::size_t>(oldCount) == installed.games.size()) return false;
    // Existing entries keep their resolved artwork: only new titles need media lookup.
    if (!added.empty()) EnrichLibraryMedia(added);
    for (auto &game : installed.games) {
        const auto enriched = std::find_if(added.begin(), added.end(), [&](const auto &g) { return g.absolutePath == game.absolutePath; });
        if (enriched != added.end()) game = std::move(*enriched);
    }
    std::set<std::string> ids;
    for (const auto &game : installed.games) ids.insert(game.titleId);
    games.erase(std::remove_if(games.begin(), games.end(), [&](const auto &game) {
        return game.installed || (game.installPackages.empty() && game.platform == Platform::WiiU && ids.contains(game.titleId));
    }), games.end());
    const auto favorites = LoadFavoriteKeys();
    for (auto &game : installed.games) {
        game.favorite = favorites.contains(FavoriteKey(game));
        games.push_back(std::move(game));
    }
    std::sort(games.begin(), games.end(), [](const auto &a, const auto &b) {
        const auto left = Lower(a.name), right = Lower(b.name);
        return left == right ? a.absolutePath < b.absolutePath : left < right;
    });
    return true;
}

void RefreshLibraryMedia(std::vector<GameEntry> &games,const ScanObserver &progress) {
    // Work from the existing catalog: no game discovery, sorting or removal.
    for(auto &game:games) {
        RestoreSourceMedia(game);
        if(progress)progress({"UPDATING MEDIA",game.absolutePath,games.size(),0,0});
        const bool wiiu=game.platform==Platform::WiiU && game.installPackages.empty();
        const auto base=wiiu?game.absolutePath:game.absolutePath.substr(0,game.absolutePath.find_last_of('/'));
        game.coverPath=FindCover(base,game.titleId,wiiu?base+"/meta/iconTex.tga":"");
        if(wiiu && game.coverPath==base+"/meta/iconTex.tga") {
            const auto icon=CacheInstalledIcon(game.coverPath,game.titleId);
            if(!icon.empty())game.coverPath=icon;
        }
        game.backgroundPath.clear();
    }
    EnrichLibraryMedia(games,progress);
    std::vector<GameEntry> packages;
    for(const auto &game:games)if(!game.installPackages.empty()) {
        packages.push_back(game);packages.back().libraryId="wiiu";
    }
    if(!packages.empty()) {
        EnrichLibraryMedia(packages,progress);size_t index=0;
        for(auto &game:games)if(!game.installPackages.empty())SetGameMedia(game,CaptureGameMedia(packages[index++]));
    }
}

bool LoadLibraryCache(std::vector<GameEntry> &games) {
    CacheReader reader{SavedFile::Open(kLibraryCacheFile, std::ios::binary)};
    if (!reader.input) return false;
    std::uint32_t magic = 0, version = 0, count = 0;
    if (!ReadValue(reader.input, magic) || !ReadValue(reader.input, version) || !ReadValue(reader.input, count) ||
        magic != kLibraryCacheMagic || (version < 7 || version > kLibraryCacheVersion) || count > kLibraryCacheMaxEntries) return false;
    std::uint32_t language=1;
    if(version>=10&&(!ReadValue(reader.input,language)||language>=12))return false;
    std::vector<GameEntry> cached;
    try {
        cached.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index) {
            GameEntry game;
            if (!ReadCacheGame(reader, game,version)) return false;
            cached.push_back(std::move(game));
        }
    } catch (...) {
        return false;
    }
    const auto favorites = LoadFavoriteKeys();
    for (auto &game : cached) game.favorite = favorites.contains(FavoriteKey(game));
    reader.input.close(); // Release the old cache before committing a migrated file.
    bool migrated=version!=kLibraryCacheVersion;
    if(language!=ConsoleLanguage::Current()) {
        for(auto &game:cached)if(game.platform==Platform::WiiU&&game.installPackages.empty()) {
            const auto meta=ReadTextFile(game.absolutePath+"/meta/meta.xml");
            const auto name=MetaName(meta),publisher=MetaText(meta,"publisher");
            if(!name.empty())game.name=name;
            if(!publisher.empty())game.publisher=publisher;
        }
        migrated=true; // Preserve offline entries instead of dropping the cache.
    }
    for(auto &game:cached)if(game.platform==Platform::WiiU&&game.installPackages.empty()&&game.vcSystem.empty()){
        game.vcSystem=DetectVCSystem(game.absolutePath,ReadTextFile(game.absolutePath+"/meta/meta.xml"));
        migrated=migrated||!game.vcSystem.empty();
    }
    if(version<12)for(auto &game:cached)if(game.platform==Platform::WiiU&&game.vcSystem=="msx"&&game.installPackages.empty()){
        const auto meta=ReadTextFile(game.absolutePath+"/meta/meta.xml");
        if(!meta.empty())game.vcSystem=DetectVCSystem(game.absolutePath,meta);
    }
    games = std::move(cached);
    if(migrated)SaveLibraryCache(games);
    return true;
}

bool SaveLibraryCache(const std::vector<GameEntry> &games) {
    if (games.size() > kLibraryCacheMaxEntries || !EnsureDirectory(std::string(kAppDirectory) + "/cache")) return false;
    const std::string temporary = std::string(kLibraryCacheFile) + ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    const auto count = static_cast<std::uint32_t>(games.size());
    bool ok = WriteValue(output, kLibraryCacheMagic) && WriteValue(output, kLibraryCacheVersion) && WriteValue(output, count)
        && WriteValue(output,ConsoleLanguage::Current());
    for (const auto &game : games) if (ok) ok = WriteCacheGame(output, game);
    output.flush();
    ok = ok && static_cast<bool>(output);
    output.close();
    if (!ok || output.fail() || !SavedFile::Commit(temporary, kLibraryCacheFile)) {
        std::remove(temporary.c_str());
        return false;
    }
    return true;
}

void InvalidateLibraryCache() {
    std::remove(kLibraryCacheFile);
    std::remove((std::string(kLibraryCacheFile)+".bak").c_str());
}

void SaveFavorites(const std::vector<GameEntry> &games) {
    EnsureDirectory(kAppDirectory);
    std::ofstream output(kFavoritesFile, std::ios::trunc);
    for (const auto &game : games) {
        if (game.favorite) output << FavoriteKey(game) << '\n';
    }
}
