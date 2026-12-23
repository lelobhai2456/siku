// Minimal native Win32 per-user installer/uninstaller helper for Zephyr AI.
// Zero dependencies, < 150 KB compiled. Installs ZephyrAI.exe to %LOCALAPPDATA%\Programs\ZephyrAI,
// creates Start Menu + Desktop shortcuts, and registers an Add/Remove Programs entry.

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>

static std::wstring get_self_dir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    size_t pos = s.find_last_of(L"\\/");
    return pos != std::wstring::npos ? s.substr(0, pos) : L".";
}

static std::wstring get_install_dir() {
    PWSTR local = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        base = local;
        CoTaskMemFree(local);
    } else {
        base = L"C:\\Users\\Public";
    }
    return base + L"\\Programs\\ZephyrAI";
}

static bool create_shortcut(const std::wstring& lnk_path, const std::wstring& target, const std::wstring& work_dir) {
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&psl))))
        return false;
    psl->SetPath(target.c_str());
    psl->SetWorkingDirectory(work_dir.c_str());
    psl->SetDescription(L"Zephyr AI - Ultra-Fast Lightweight Desktop Assistant");

    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf)))) {
        ok = SUCCEEDED(ppf->Save(lnk_path.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

static void register_uninstaller(const std::wstring& install_dir, const std::wstring& exe_path) {
    HKEY hk = nullptr;
    const wchar_t* subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZephyrAI";
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS)
        return;
    auto set_sz = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(hk, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    set_sz(L"DisplayName", L"Zephyr AI");
    set_sz(L"DisplayVersion", L"1.0.0");
    set_sz(L"Publisher", L"Zephyr AI");
    set_sz(L"InstallLocation", install_dir);
    set_sz(L"DisplayIcon", exe_path);
    set_sz(L"UninstallString", L"\"" + install_dir + L"\\ZephyrSetup.exe\" /uninstall");
    DWORD one = 1;
    RegSetValueExW(hk, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
    RegSetValueExW(hk, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
    RegCloseKey(hk);
}

static int do_uninstall(bool silent) {
    std::wstring dir = get_install_dir();
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &p))) {
        DeleteFileW((std::wstring(p) + L"\\Zephyr AI.lnk").c_str());
        CoTaskMemFree(p);
    }
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p))) {
        DeleteFileW((std::wstring(p) + L"\\Zephyr AI.lnk").c_str());
        CoTaskMemFree(p);
    }
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZephyrAI");
    DeleteFileW((dir + L"\\ZephyrAI.exe").c_str());
    DeleteFileW((dir + L"\\README.md").c_str());
    if (!silent) {
        MessageBoxW(nullptr, L"Zephyr AI has been uninstalled.\n\nYour chat history in %LOCALAPPDATA%\\ZephyrAI was preserved.", L"Zephyr AI Uninstall", MB_OK | MB_ICONINFORMATION);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR cmdLine, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring args = cmdLine ? cmdLine : L"";
    bool silent = args.find(L"/silent") != std::wstring::npos || args.find(L"/S") != std::wstring::npos;
    if (args.find(L"/uninstall") != std::wstring::npos) {
        int rc = do_uninstall(silent);
        CoUninitialize();
        return rc;
    }

    if (!silent) {
        int res = MessageBoxW(
            nullptr,
            L"Install Zephyr AI (Ultra-Fast Lightweight AI Assistant)?\n\n"
            L"Location: %LOCALAPPDATA%\\Programs\\ZephyrAI\n"
            L"Creates Desktop and Start Menu shortcuts.\nNo administrator privileges required.",
            L"Zephyr AI Setup",
            MB_YESNO | MB_ICONQUESTION
        );
        if (res != IDYES) {
            CoUninitialize();
            return 0;
        }
    }

    std::wstring src_dir = get_self_dir();
    std::wstring src_exe = src_dir + L"\\ZephyrAI.exe";
    if (GetFileAttributesW(src_exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (!silent) MessageBoxW(nullptr, L"ZephyrAI.exe was not found next to ZephyrSetup.exe.", L"Zephyr AI Setup", MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    std::wstring dst_dir = get_install_dir();
    CreateDirectoryW((dst_dir.substr(0, dst_dir.find_last_of(L'\\'))).c_str(), nullptr);
    CreateDirectoryW(dst_dir.c_str(), nullptr);

    std::wstring dst_exe = dst_dir + L"\\ZephyrAI.exe";
    if (!CopyFileW(src_exe.c_str(), dst_exe.c_str(), FALSE)) {
        if (!silent) MessageBoxW(nullptr, L"Could not copy ZephyrAI.exe. Please close Zephyr AI if it is running.", L"Zephyr AI Setup", MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    wchar_t self_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self_path, MAX_PATH);
    CopyFileW(self_path, (dst_dir + L"\\ZephyrSetup.exe").c_str(), FALSE);

    std::wstring src_readme = src_dir + L"\\README.md";
    if (GetFileAttributesW(src_readme.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CopyFileW(src_readme.c_str(), (dst_dir + L"\\README.md").c_str(), FALSE);
    }

    // Copy optional local faster-whisper STT worker script
    std::wstring src_stt = src_dir + L"\\tools\\whisper_stt.py";
    if (GetFileAttributesW(src_stt.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CreateDirectoryW((dst_dir + L"\\tools").c_str(), nullptr);
        CopyFileW(src_stt.c_str(), (dst_dir + L"\\tools\\whisper_stt.py").c_str(), FALSE);
    }

    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &p))) {
        create_shortcut(std::wstring(p) + L"\\Zephyr AI.lnk", dst_exe, dst_dir);
        CoTaskMemFree(p);
    }
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p))) {
        create_shortcut(std::wstring(p) + L"\\Zephyr AI.lnk", dst_exe, dst_dir);
        CoTaskMemFree(p);
    }
    register_uninstaller(dst_dir, dst_exe);

    if (!silent) {
        int launch = MessageBoxW(nullptr, L"Zephyr AI installed successfully!\n\nLaunch Zephyr AI now?", L"Zephyr AI Setup", MB_YESNO | MB_ICONINFORMATION);
        if (launch == IDYES) {
            ShellExecuteW(nullptr, L"open", dst_exe.c_str(), nullptr, dst_dir.c_str(), SW_SHOWNORMAL);
        }
    }

    CoUninitialize();
    return 0;
}
