#include "ui/main_window.h"
#include <commctrl.h>
#include <objbase.h>
#include <cstring>

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR cmdLine, int nCmdShow) {
    // Enable Per-Monitor DPI v2 programmatically as belt-and-suspenders alongside manifest
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    (void)hr;

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    bool bench_mode = (cmdLine && wcsstr(cmdLine, L"--bench-startup") != nullptr);

    zephyr::ui::MainWindow win;
    if (!win.create(hInst, bench_mode ? SW_SHOWNOACTIVATE : nCmdShow, bench_mode)) {
        MessageBoxW(nullptr, L"Failed to initialize Zephyr AI window or Direct2D renderer.", L"Zephyr AI", MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    int rc = win.run_message_loop();
    CoUninitialize();
    return rc;
}
