#pragma once
#include "library.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace UFlowPlugins {
struct Toggle { std::string id,label; bool enabled; };
struct MenuAction { std::string id, label; };
struct Prompt { std::string title, text; std::vector<MenuAction> choices; };
struct UtilityControl {
    std::atomic<bool> cancel{false};
    enum class Phase { Working, Cancelled, Committing };
    std::atomic<Phase> phase{Phase::Working};
    std::function<void(int,const std::string &)> report;
};
using PluginState = std::map<std::string,std::string>;
struct ActionContext {
    const std::vector<GameEntry> &games;
    const std::vector<size_t> &visible;
    size_t selected; // zero-based position in visible
    std::string language;
};
struct ActionResult { std::string message; size_t select = 0; }; // one-based, zero keeps selection
struct Package {
    std::string id, name, version, action;
    std::filesystem::path path;
    std::vector<Toggle> settings;
    std::vector<MenuAction> actions, filters, sorts, subtitles, jobs;
    std::map<std::string,Prompt> prompts;
    std::vector<LibraryDefinition> contentTypes;
    bool HasMedia() const { return !action.empty(); }
};
class Store {
public:
    explicit Store(std::filesystem::path appDirectory);
    std::vector<Package> Installed() const;
    std::vector<std::filesystem::path> Inbox() const;
    Package Install(const std::filesystem::path &source);
    void Set(const Package &,const std::string &key,bool enabled);
    void Uninstall(const Package &package);
    ActionResult RunAction(const Package &,const std::string &id,const ActionContext &,const std::string &choice={},UtilityControl *job=nullptr) const;
private:
    std::filesystem::path root, inbox;
};
// Applies one library extension atomically; callers keep the built-in order on failure.
void ApplyLibraryRule(const Package &, const std::string &id, bool filter,
                      const std::vector<GameEntry> &, std::vector<size_t> &indices,
                      std::chrono::steady_clock::time_point deadline=std::chrono::steady_clock::time_point::max());
class VM;
class SubtitleRenderer {
    std::shared_ptr<VM> vm;
public:
    void Reset(){vm.reset();}
    std::string Render(const Package &,const std::string &id,const GameEntry &);
};
class UtilityJob {
public:
    struct Status { bool busy=false; std::string plugin,id,message; int percent=0; };
    ~UtilityJob();
    void Start(Store,Package,std::string id,const ActionContext &,std::string choice);
    void Cancel();
    bool Retired();
    Status Poll() const;
private:
    mutable std::mutex mutex;
    Status status;
    UtilityControl control;
    std::thread thread;
};
struct Title {
    std::string platform, titleId, directory, library, mediaLibrary;
    std::string existingFront, existingSleeve, existingMetadata;
    Platform parser;
};
std::vector<Title> Titles(const std::vector<GameEntry> &games);
struct Status {
    bool busy=false;
    unsigned done=0, total=0, images=0, metadata=0, missing=0, failures=0;
    std::string current, message;
};
class Job {
public:
    ~Job();
    void Start(Package plugin, std::vector<Title> titles, std::vector<MediaSource> sources, std::string language);
    void Cancel();
    bool Retired();
    Status Poll() const;
    bool TakeRefresh();
private:
    void Run(const Package &,const std::vector<Title> &,const std::vector<MediaSource> &,const std::string &);
    mutable std::mutex mutex;
    Status state;
    std::atomic<bool> cancel{false};
    bool refresh=false;
    std::thread worker;
};
}
