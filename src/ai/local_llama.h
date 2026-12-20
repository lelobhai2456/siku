#pragma once
#include "app/types.h"
#include <string>

namespace zephyr::ai {

// Manages an optional local llama-server.exe child process.
// Uses a Windows Job Object so closing Zephyr AI cleanly kills llama-server.exe
// and never leaves orphaned processes consuming RAM.
class LocalLlamaManager {
public:
    LocalLlamaManager();
    ~LocalLlamaManager();

    LocalLlamaManager(const LocalLlamaManager&) = delete;
    LocalLlamaManager& operator=(const LocalLlamaManager&) = delete;

    bool start(const LocalLlamaSettings& cfg, std::string& error_out);
    void stop();
    bool is_running();
    int active_port() const { return active_port_; }

private:
    void* job_handle_ = nullptr;     // HANDLE
    void* process_handle_ = nullptr; // HANDLE
    int active_port_ = 0;
};

} // namespace zephyr::ai
