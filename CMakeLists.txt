cmake_minimum_required(VERSION 3.20)
project(ZephyrAI VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Force static MSVC runtime (/MT) in Release for zero external DLL dependency
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(
        /utf-8
        /W4
        /permissive-
        /Zc:__cplusplus
        "$<$<CONFIG:Release>:/O2>"
        "$<$<CONFIG:Release>:/Os>"
        "$<$<CONFIG:Release>:/GL>"
        "$<$<CONFIG:Release>:/Gy>"
        "$<$<CONFIG:Release>:/Gw>"
        "$<$<CONFIG:Release>:/DNDEBUG>"
    )
    add_link_options(
        "$<$<CONFIG:Release>:/LTCG>"
        "$<$<CONFIG:Release>:/OPT:REF>"
        "$<$<CONFIG:Release>:/OPT:ICF>"
        "$<$<CONFIG:Release>:/INCREMENTAL:NO>"
    )
endif()

add_definitions(-DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0A00)

set(CORE_SOURCES
    src/app/utf.h
    src/app/types.h
    src/json/json.h
    src/json/json.cpp
    src/storage/crypto.h
    src/storage/crypto.cpp
    src/storage/config.h
    src/storage/config.cpp
    src/storage/database.h
    src/storage/database.cpp
    src/ai/providers.h
    src/ai/providers.cpp
    src/ai/ai_client.h
    src/ai/ai_client.cpp
    src/ai/local_llama.h
    src/ai/local_llama.cpp
    src/ai/pc_actions.h
    src/ai/pc_actions.cpp
    src/ai/scheduler.h
    src/ai/scheduler.cpp
    src/voice/voice_engine.h
    src/voice/voice_engine.cpp
    src/markdown/md_parser.h
    src/markdown/md_parser.cpp
    src/markdown/highlighter.h
    src/markdown/highlighter.cpp
)

add_library(zephyr_core STATIC ${CORE_SOURCES})
target_include_directories(zephyr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    "C:/Program Files (x86)/Windows Kits/10/Include/10.0.26100.0/um/winsqlite"
)
target_link_libraries(zephyr_core PUBLIC
    winsqlite3
    winhttp
    crypt32
    advapi32
    shell32
    ole32
    sapi
    windowscodecs
    winmm
    uuid
)

add_executable(ZephyrAI WIN32
    src/main.cpp
    src/app/app_state.h
    src/app/app_state.cpp
    src/ui/theme.h
    src/ui/icons.h
    src/ui/chat_view.h
    src/ui/chat_view.cpp
    src/ui/settings_dlg.h
    src/ui/settings_dlg.cpp
    src/ui/main_window.h
    src/ui/main_window.cpp
    assets/app.rc
)

target_link_libraries(ZephyrAI PRIVATE
    zephyr_core
    d2d1
    dwrite
    dwmapi
    comctl32
    comdlg32
    gdi32
    user32
    psapi
)

add_executable(zephyr_tests
    tests/core_tests.cpp
)
target_link_libraries(zephyr_tests PRIVATE zephyr_core)
if(MSVC)
    target_link_options(zephyr_tests PRIVATE /SUBSYSTEM:CONSOLE)
endif()

add_executable(ZephyrSetup WIN32
    installer/Setup.cpp
)
set_target_properties(ZephyrAI PROPERTIES OUTPUT_NAME "Siku")
set_target_properties(ZephyrSetup PROPERTIES OUTPUT_NAME "SikuSetup")
target_link_libraries(ZephyrSetup PRIVATE
    shell32
    ole32
    advapi32
    comctl32
    user32
    gdi32
)
if(MSVC)
    target_link_libraries(ZephyrAI PRIVATE delayimp)
    target_link_options(ZephyrAI PRIVATE
        /SUBSYSTEM:WINDOWS
        /MANIFEST:NO
        /DELAYLOAD:winhttp.dll
        /DELAYLOAD:comdlg32.dll
        /DELAYLOAD:sapi.dll
        /DELAYLOAD:windowscodecs.dll
    )
    target_link_options(ZephyrSetup PRIVATE /SUBSYSTEM:WINDOWS)
endif()
