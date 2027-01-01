cmake_minimum_required(VERSION 3.25)
project(3DConsoleBridge VERSION 1.2.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(WITH_DISPLAYXR "Output through the DisplayXR runtime (downloads the OpenXR loader)" ON)
option(WITH_LEIASR "Glasses-free output on LeiaSR displays (downloads the SDK import libraries)" ON)

if(MSVC)
  add_compile_options(/W3 /Zc:__cplusplus)
endif()
# No runtime to install: everything it needs is in the program.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded$<$<CONFIG:Debug>:Debug>)
add_compile_definitions(APP_VERSION="${PROJECT_VERSION}" NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)

include(FetchContent)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG        v1.93.1
)
FetchContent_MakeAvailable(imgui)

add_executable(3DConsoleBridge WIN32
  src/main.cpp
  src/App.cpp
  src/Capture.cpp
  src/DisplayXr.cpp
  src/LeiaWeaver.cpp
  src/Log.cpp
  src/Recorder.cpp
  src/Renderer.cpp
  src/SignalMonitor.cpp
  src/Sound.cpp
  src/StereoDetector.cpp
  src/UsbSpeed.cpp
  src/VBlankTimer.cpp
  src/VideoEncoder.cpp
  src/app.rc
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(3DConsoleBridge PRIVATE ${imgui_SOURCE_DIR})
target_link_libraries(3DConsoleBridge PRIVATE
  d3d11 d3dcompiler dxgi dxguid mf mfplat mfreadwrite mfuuid strmiids ole32
  avrt cfgmgr32 hid setupapi user32 gdi32 dwmapi advapi32)

if(WITH_LEIASR AND MSVC)
  FetchContent_Declare(srlib
    GIT_REPOSITORY https://github.com/bo3b/SR-lib.git
    GIT_TAG        39de32110ca05842cd0a7b48560e9194c28ef7cb # api_expansion
  )
  # The current SDK. The one above is for the runtimes that came with displays before it.
  FetchContent_Declare(leiasr
    URL      https://github.com/LeiaInc/LeiaSR-Runtime/releases/download/v1.39.2/LeiaSR-SDK-1.39.2-win64.zip
    URL_HASH SHA256=6161cbff8ec6d41ee286ed2e1a5b7f800739aefcfcd24827ad43260b9e22c8e4
  )
  FetchContent_MakeAvailable(srlib leiasr)
  # Linked after SRLib::SDK: both have headers of the old interface, and those have to
  # be the ones of the old SDK.
  add_library(leiasr_sdk INTERFACE)
  target_include_directories(leiasr_sdk INTERFACE ${leiasr_SOURCE_DIR}/include)
  target_link_libraries(leiasr_sdk INTERFACE ${leiasr_SOURCE_DIR}/lib/srSDK_loader.lib)
  target_compile_definitions(3DConsoleBridge PRIVATE HAVE_LEIASR)
  target_link_libraries(3DConsoleBridge PRIVATE SRLib::SDK leiasr_sdk)
  # Without this the program would not even start on PCs without the LeiaSR runtime.
  srlib_apply_delayload(3DConsoleBridge)
  # srSDK_loader.lib is made for the C++ runtime in DLLs. It calls these two functions in a way
  # that lld-link doesn't notice: it removed them, and the program crashed.
  target_link_options(3DConsoleBridge PRIVATE /NODEFAULTLIB:MSVCRT
    /INCLUDE:getenv /INCLUDE:__stdio_common_vsprintf)
endif()

if(WITH_DISPLAYXR)
  set(BUILD_WITH_SYSTEM_JSONCPP OFF CACHE BOOL "" FORCE)
  set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(openxr
    GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
    GIT_TAG        release-1.1.54
  )
  FetchContent_Declare(displayxr_extensions
    GIT_REPOSITORY https://github.com/DisplayXR/displayxr-extensions.git
    GIT_TAG        5e45c96657285974394258337d7e94c62f8b003e
  )
  FetchContent_MakeAvailable(openxr displayxr_extensions)
  # It picks another one for itself.
  set_target_properties(openxr_loader PROPERTIES MSVC_RUNTIME_LIBRARY "${CMAKE_MSVC_RUNTIME_LIBRARY}")
  target_compile_definitions(3DConsoleBridge PRIVATE HAVE_DISPLAYXR)
  target_include_directories(3DConsoleBridge PRIVATE ${displayxr_extensions_SOURCE_DIR}/include)
  target_link_libraries(3DConsoleBridge PRIVATE openxr_loader)
endif()

# Tests: `ctest -C Release`
enable_testing()
add_executable(edid_test tests/edid_test.cpp)
target_include_directories(edid_test PRIVATE src)
add_test(NAME edid COMMAND edid_test)
add_executable(card_test tests/card_test.cpp)
target_include_directories(card_test PRIVATE src)
add_test(NAME card COMMAND card_test)
add_executable(edge_test tests/edge_test.cpp)
target_include_directories(edge_test PRIVATE src)
add_test(NAME edge COMMAND edge_test)
add_executable(pacing_test tests/pacing_test.cpp)
target_include_directories(pacing_test PRIVATE src)
add_test(NAME pacing COMMAND pacing_test)
add_executable(record_test tests/record_test.cpp)
target_include_directories(record_test PRIVATE src)
add_test(NAME record COMMAND record_test)
add_executable(sound_test tests/sound_test.cpp)
target_include_directories(sound_test PRIVATE src)
add_test(NAME sound COMMAND sound_test)
add_executable(detector_test tests/detector_test.cpp src/StereoDetector.cpp)
target_include_directories(detector_test PRIVATE src)
add_test(NAME detector COMMAND detector_test)

add_executable(renderer_test tests/renderer_test.cpp src/Renderer.cpp src/LeiaWeaver.cpp src/Log.cpp
                             src/DisplayXr.cpp
                             src/StereoDetector.cpp)
target_include_directories(renderer_test PRIVATE src)
target_link_libraries(renderer_test PRIVATE d3d11 d3dcompiler dxgi dxguid user32)
add_test(NAME renderer COMMAND renderer_test)
