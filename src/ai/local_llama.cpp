#include "ai/local_llama.h"
#include "app/utf.h"
#include <windows.h>

namespace zephyr::ai {

LocalLlamaManager::LocalLlamaManager() {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
        job_handle_ = job;
    }
}

LocalLlamaManager::~LocalLlamaManager() {
    stop();
    if (job_handle_) {
        CloseHandle(static_cast<HANDLE>(job_handle_));
        job_handle_ = nullptr;
    }
}

bool LocalLlamaManager::is_running() {
    if (!process_handle_) return false;
    DWORD exit_code = 0;
    if (!GetExitCodeProcess(static_cast<HANDLE>(process_handle_), &exit_code)) {
        return false;
    }
    if (exit_code != STILL_ACTIVE) {
        CloseHandle(static_cast<HANDLE>(process_handle_));
        process_handle_ = nullptr;
        active_port_ = 0;
        return false;
    }
    return true;
}

bool LocalLlamaManager::start(const LocalLlamaSettings& cfg, std::string& error_out) {
    stop();

    if (cfg.server_exe_path.empty()) {
        error_out = "Please specify the path to llama-server.exe.";
        return false;
    }
    if (cfg.model_gguf_path.empty()) {
        error_out = "Please specify the path to a .gguf model file.";
        return false;
    }

    std::wstring exe = utf8_to_wide(cfg.server_exe_path);
    std::wstring model = utf8_to_wide(cfg.model_gguf_path);

    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error_out = "llama-server.exe not found at the specified path.";
        return false;
    }
    if (GetFileAttributesW(model.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error_out = "Model .gguf file not found at the specified path.";
        return false;
    }

    std::wstring cmd = L"\"" + exe + L"\" -m \"" + model +
        L"\" --host 127.0.0.1 --port " + std::to_wstring(cfg.port) +
        L" -c " + std::to_wstring(cfg.ctx_size) +
        L" -t " + std::to_wstring(cfg.threads) +
        L" --no-webui";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    BOOL ok = CreateProcessW(
        exe.c_str(),
        cmd.data(),
        nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, // keep desktop responsive on dual-core CPUs
        nullptr, nullptr, &si, &pi
    );

    if (!ok) {
        error_out = "Failed to launch llama-server.exe (error " + std::to_string(GetLastError()) + ").";
        return false;
    }

    if (job_handle_) {
        AssignProcessToJobObject(static_cast<HANDLE>(job_handle_), pi.hProcess);
    }

    CloseHandle(pi.hThread);
    process_handle_ = pi.hProcess;
    active_port_ = cfg.port;
    return true;
}

void LocalLlamaManager::stop() {
    if (process_handle_) {
        TerminateProcess(static_cast<HANDLE>(process_handle_), 0);
        WaitForSingleObject(static_cast<HANDLE>(process_handle_), 2000);
        CloseHandle(static_cast<HANDLE>(process_handle_));
        process_handle_ = nullptr;
        active_port_ = 0;
    }
}

} // namespace zephyr::ai
