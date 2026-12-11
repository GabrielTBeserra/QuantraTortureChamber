# cmake/FindOrFetchWebView2.cmake
include(FetchContent)

set(WEBVIEW2_VERSION "1.0.3240.44" CACHE STRING "Microsoft WebView2 NuGet SDK version")

if(NOT TARGET Microsoft::WebView2)
    message(STATUS "Fetching Microsoft Edge WebView2 SDK v${WEBVIEW2_VERSION}...")
    FetchContent_Declare(
        webview2_nuget
        URL "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${WEBVIEW2_VERSION}/microsoft.web.webview2.${WEBVIEW2_VERSION}.nupkg"
        DOWNLOAD_NAME "microsoft.web.webview2.${WEBVIEW2_VERSION}.zip"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(webview2_nuget)

    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
            set(WEBVIEW2_ARCH "arm64")
        else()
            set(WEBVIEW2_ARCH "x64")
        endif()
    else()
        set(WEBVIEW2_ARCH "x86")
    endif()

    set(WEBVIEW2_INCLUDE_DIR "${webview2_nuget_SOURCE_DIR}/build/native/include")
    set(WEBVIEW2_LIB "${webview2_nuget_SOURCE_DIR}/build/native/${WEBVIEW2_ARCH}/WebView2Loader.dll.lib")
    set(WEBVIEW2_DLL "${webview2_nuget_SOURCE_DIR}/build/native/${WEBVIEW2_ARCH}/WebView2Loader.dll")

    if(NOT EXISTS "${WEBVIEW2_INCLUDE_DIR}/WebView2.h")
        message(FATAL_ERROR "WebView2.h not found in extracted package at: ${WEBVIEW2_INCLUDE_DIR}")
    endif()

    add_library(Microsoft::WebView2 INTERFACE IMPORTED GLOBAL)
    target_include_directories(Microsoft::WebView2 INTERFACE "${WEBVIEW2_INCLUDE_DIR}")
    target_link_libraries(Microsoft::WebView2 INTERFACE "${WEBVIEW2_LIB}")

    set_target_properties(Microsoft::WebView2 PROPERTIES
        WEBVIEW2_INCLUDE_DIR "${WEBVIEW2_INCLUDE_DIR}"
        WEBVIEW2_LIB "${WEBVIEW2_LIB}"
        WEBVIEW2_DLL "${WEBVIEW2_DLL}"
    )
    set_property(GLOBAL PROPERTY QUANTRA_WEBVIEW2_DLL "${WEBVIEW2_DLL}")

    message(STATUS "WebView2 SDK configured successfully for arch: ${WEBVIEW2_ARCH}")
endif()
