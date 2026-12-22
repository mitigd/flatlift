#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

namespace launcher {
struct ToolchainSpec {
    std::string id, version, host, url, sha256;
    uint64_t bytes = 0;
    std::string compiler, cxx;
    static ToolchainSpec currentHost();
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
}
