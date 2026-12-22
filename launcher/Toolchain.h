#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace launcher {
struct ToolchainSpec {
    std::string id, version, host, url, sha256;
    uint64_t bytes = 0;
    std::string compiler, cxx; // files the archive must provide; cxx is optional
    static ToolchainSpec currentHost();
    // Flatlift's prebuilt runtime for this host (tools/port/package-runtime.sh): the
    // flatlift CLI, runtime libraries and sources, and the Wine DLLs. Empty until pinned.
    static std::optional<ToolchainSpec> runtimeForHost();
    static ToolchainSpec load(const std::filesystem::path& path);
    void validate() const;
};
enum class ToolState { Missing, Waiting, Downloading, Verifying, Extracting, Ready, Cancelled, Failed };
struct ToolStatus {
    ToolState state = ToolState::Missing;
    uint64_t done = 0, total = 0;
    std::string message;
    bool busy() const;
};
std::filesystem::path flatliftHome();
class Toolchain {
public:
    Toolchain(ToolchainSpec spec, std::filesystem::path home);
    ~Toolchain();
    Toolchain(const Toolchain&) = delete;
    Toolchain& operator=(const Toolchain&) = delete;
    ToolStatus status() const;
    bool detect();
    void install();
    void cancel();
    std::filesystem::path directory() const;
    std::filesystem::path compiler() const;
    std::filesystem::path cxx() const;
    const ToolchainSpec& spec() const { return spec_; }
private:
    ToolchainSpec spec_;
    std::filesystem::path home_;
    mutable std::mutex mutex_;
    ToolStatus status_;
    std::atomic<bool> cancelled_{false};
    std::thread worker_;
    void update(ToolState state, uint64_t done, uint64_t total, std::string message);
    void checkCancelled() const;
    bool installed() const;
    void acquire();
};
// Everything a build downloads, shown to the player as one set of build tools: the
// compiler, and Flatlift's runtime when no local Flatlift folder is used.
class BuildTools {
public:
    BuildTools(ToolchainSpec compiler, std::optional<ToolchainSpec> runtime, std::filesystem::path home);
    ToolStatus status() const;
    void install();
    void cancel();
    const Toolchain& compiler() const { return *compiler_; }
    const Toolchain* runtime() const { return runtime_.get(); }
    uint64_t bytes() const; // download size of the parts not yet installed
private:
    std::unique_ptr<Toolchain> compiler_, runtime_;
};
}
