cmake_minimum_required(VERSION 3.20)

if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)

project(KiwamiMahjongAdvisor LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

include(FetchContent)

# 1. MinHook (static library compiled directly for guaranteed /MT runtime)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)
FetchContent_GetProperties(minhook)
if(NOT minhook_POPULATED)
    FetchContent_Populate(minhook)
endif()

add_library(minhook_static STATIC
    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${minhook_SOURCE_DIR}/src/hde/hde64.c
)
target_include_directories(minhook_static PUBLIC ${minhook_SOURCE_DIR}/include)
target_compile_options(minhook_static PRIVATE $<$<C_COMPILER_ID:MSVC>:/W0>)

# 2. Dear ImGui (DX11 + Win32 backends, static library)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.8
    GIT_SHALLOW TRUE
)
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
    FetchContent_Populate(imgui)
endif()

add_library(imgui_static STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui_static PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_compile_options(imgui_static PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W0 /EHsc>)

# 3. Mahjong Core Logic (platform-independent, testable)
add_library(mahjong_core STATIC
    src/core/tiles.cpp
    src/core/shanten.cpp
    src/core/yaku_scorer.cpp
    src/core/advisor.cpp
    src/core/live_verifier.cpp
    src/core/mjai_tracker.cpp
    src/core/mortal_engine.cpp
)
target_include_directories(mahjong_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(mahjong_core PRIVATE /W4 /EHsc /utf-8)
endif()

# 4. Unit Test Executable
add_executable(mahjong_tests
    tests/mahjong_tests.cpp
)
target_link_libraries(mahjong_tests PRIVATE mahjong_core)
if(MSVC)
    target_compile_options(mahjong_tests PRIVATE /W4 /EHsc /utf-8)
endif()

# 4b. Mortal AI Integration Test Executable
add_executable(mortal_tests
    tests/mortal_tests.cpp
)
target_link_libraries(mortal_tests PRIVATE mahjong_core)
if(MSVC)
    target_compile_options(mortal_tests PRIVATE /W4 /EHsc /utf-8)
endif()

# 5. ASI Plugin DLL (KiwamiMahjongAdvisor.asi)
add_library(KiwamiMahjongAdvisor SHARED
    src/dllmain.cpp
    src/config.cpp
    src/log.cpp
    src/memory/kiwami_memory.cpp
    src/overlay/dx11_hook.cpp
    src/overlay/ui.cpp
)
set_target_properties(KiwamiMahjongAdvisor PROPERTIES
    PREFIX ""
    SUFFIX ".asi"
    OUTPUT_NAME "KiwamiMahjongAdvisor"
)
target_include_directories(KiwamiMahjongAdvisor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(KiwamiMahjongAdvisor PRIVATE
    mahjong_core
    minhook_static
    imgui_static
    d3d11
    dxgi
    user32
)
if(MSVC)
    target_compile_options(KiwamiMahjongAdvisor PRIVATE /W4 /EHsc /utf-8)
endif()

# 6. Standalone DX11 Smoke Test Host
add_executable(dx11_smoke_host
    tests/dx11_smoke_host.cpp
)
target_link_libraries(dx11_smoke_host PRIVATE
    d3d11
    dxgi
    user32
    gdi32
)
if(MSVC)
    target_compile_options(dx11_smoke_host PRIVATE /W4 /EHsc /utf-8)
endif()
