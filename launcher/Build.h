#pragma once
#include "Toolchain.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <set>
#include <thread>
#include <vector>
namespace launcher {
enum class BuildIssue { None, GameFolder, DataFolder, Package, Runtime, Host, Tool };
struct BuildStatus {
    bool running=false, success=false, cancelled=false;
    bool failed=false;
    BuildIssue issue=BuildIssue::None;
    std::string action;
    int stage=0;
    uint64_t done=0,total=0;
    std::string message="Choose your game files and build folder to begin.";
    std::vector<std::string> log;
    std::filesystem::path output;
    std::filesystem::path guest; // original executable the built game runs
};
// The last successful build, from a data folder; empty if none or its files are gone.
struct PublishedBuild {
    std::filesystem::path executable, guest;
    explicit operator bool() const { return !executable.empty(); }
};
PublishedBuild publishedBuild(const std::filesystem::path& data);
// Environment for processes the launcher starts (compiler, game): the user's own,
// without the AppImage's variables. Caller destroys it.
SDL_Environment* childEnvironment();
// Sets cwd as the working directory of a process started with args and props.
// Returns the arguments to start. On Linux, a shell does the chdir: SDL needs
// posix_spawn_file_actions_addchdir, which the launcher's glibc 2.28 lacks.
std::vector<std::string> inDirectory(SDL_PropertiesID props,const std::string& cwd,std::vector<std::string> args);
// Parallel compile jobs for this machine: half its logical cores, and no more
// than three quarters of the memory available now allows at 1 GiB a job; at least 1.
unsigned buildJobs();
class Build {
public:
    ~Build();
    BuildStatus status() const;
    // discs: CD images for drive D:, in disc order. Non-empty replaces the port's config/cd.c.
    void start(std::filesystem::path port,std::filesystem::path flatlift,
               std::filesystem::path game,std::filesystem::path data,const Toolchain& tools,
               std::vector<std::filesystem::path> discs={});
    void cancel();
private:
    mutable std::mutex mutex_;
    std::mutex processMutex_;
    std::set<SDL_Process*> processes_;
    std::atomic<bool> cancelled_{false};
    std::thread worker_;
    BuildStatus status_;
    std::ofstream* log_=nullptr;
    std::filesystem::path flatliftRoot_; // set by the worker before it runs tools
    std::string liveCode_; // FL_LIVE_CODE for the lifter
    void update(int stage,std::string message,uint64_t done=0,uint64_t total=0);
    void log(std::string line);
    void logBlock(std::vector<std::string> lines);
    // stream: log output as it arrives; otherwise in one block when the tool exits,
    // so parallel compiles do not interleave.
    void command(const std::vector<std::string>& args,const std::filesystem::path& cwd,
                 const std::filesystem::path& tools,const std::filesystem::path& cc,const std::filesystem::path& cxx,
                 bool stream=true);
};
}
