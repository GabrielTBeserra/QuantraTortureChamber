cmake_minimum_required(VERSION 3.25)
project(my-app LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static MSVC runtime — packaged exe runs on clean Windows installs
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Quantra framework — vendored locally, no framework downloads required.
# (Only the Microsoft WebView2 SDK is fetched via NuGet on first Windows build.)
add_subdirectory(quantra)

add_executable(my-app
    main.cpp
    raymarch.cpp
)

# Windows app manifest (DPI awareness, common-controls v6) + VERSIONINFO + icon.
# RC include path lets app.rc resolve "res/app.ico" from any build dir.
if(WIN32)
    set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} /i\"${CMAKE_CURRENT_SOURCE_DIR}\"")
    target_sources(my-app PRIVATE res/app.rc res/app.manifest)
endif()

target_link_libraries(my-app
    PRIVATE
        quantra_core
)

# Native Windows APIs: PDH counters, DXGI/NVML GPU telemetry, D3D11 raymarcher,
# WIC JPEG encoding + COM for the frame stream
if(WIN32)
    target_link_libraries(my-app PRIVATE pdh dxgi d3d11 d3dcompiler windowscodecs ole32)
endif()

if(MSVC)
    target_compile_options(my-app PRIVATE /W4)
    target_compile_definitions(my-app PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

if(WIN32)
    quantra_copy_webview2_dll(my-app)
endif()
