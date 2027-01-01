cmake_minimum_required(VERSION 3.24)
project(FBXPreview VERSION 0.1.0 LANGUAGES C CXX)

# 64-bit only: the runtime self-check and the bundled fonts assume a 64-bit
# PE32+/ELF64/Mach-O image, and 32-bit builds exhaust the 2 GB address space on
# real scenes. Refuse to configure a 32-bit toolchain early.
if(CMAKE_SIZEOF_VOID_P LESS 8)
    message(FATAL_ERROR "FBX Preview only supports 64-bit builds (got ${CMAKE_SIZEOF_VOID_P}-byte pointers).")
endif()

# GeTechG/i18ncpp needs C++20 (std::span, std::format or the {fmt} fallback).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Some third-party CMake files declare very old minimum versions; CMake 4 refuses them otherwise.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

include(FetchContent)

# ---------------------------------------------------------------------------
# GLFW (window + input). Its source tree also ships a header-only glad GL loader.
# ---------------------------------------------------------------------------
set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
# GLFW 3.4 enables Wayland by default on Linux and then hard-requires
# wayland-scanner + wayland/xkbcommon dev packages. Build the X11 backend only:
# it works through XWayland on Wayland desktops and needs fewer CI packages.
set(GLFW_BUILD_WAYLAND  OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_X11      ON  CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
    URL https://github.com/glfw/glfw/archive/refs/tags/3.4.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# ---------------------------------------------------------------------------
# GLM (math)
# ---------------------------------------------------------------------------
FetchContent_Declare(glm
    URL https://github.com/g-truc/glm/archive/refs/tags/1.0.1.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# ---------------------------------------------------------------------------
# Assimp (model import) - a curated set of importers, no exporters/tools.
# ---------------------------------------------------------------------------
set(FBXPREVIEW_IMPORTERS
    FBX GLTF OBJ COLLADA 3DS STL PLY OFF X LWO LWS AC ASE 3MF AMF MS3D DXF
    B3D SMD MD2 MD3 MD5 MDL IQM OPENGEX COB XGL NFF IRRMESH OGRE MMD)
foreach(importer IN LISTS FBXPREVIEW_IMPORTERS)
    set(ASSIMP_BUILD_${importer}_IMPORTER ON CACHE BOOL "" FORCE)
endforeach()
set(BUILD_SHARED_LIBS                    OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_TESTS                   OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS            OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL                       OFF CACHE BOOL "" FORCE)
set(ASSIMP_NO_EXPORT                     ON  CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS            OFF CACHE BOOL "" FORCE)
# Assimp's bundled zlib is too old for the macOS 15 SDK (it redefines fdopen as
# NULL, breaking <stdio.h>); Apple uses the system zlib instead.
if(APPLE)
    set(ASSIMP_BUILD_ZLIB                OFF CACHE BOOL "" FORCE)
else()
    set(ASSIMP_BUILD_ZLIB                ON  CACHE BOOL "" FORCE)
endif()
set(ASSIMP_INJECT_DEBUG_POSTFIX          OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_DRACO_STATIC            ON  CACHE BOOL "" FORCE) # Draco-compressed glTF/GLB
FetchContent_Declare(assimp
    URL https://github.com/assimp/assimp/archive/refs/tags/v5.4.3.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# ---------------------------------------------------------------------------
# Dear ImGui (stats panel)
# ---------------------------------------------------------------------------
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# ---------------------------------------------------------------------------
# GeTechG/i18ncpp (JSON import, key flattening, locale fallback, interpolation).
# It is C++20 and its nlohmann/json dependency lives in the "json" submodule,
# which FetchContent must clone explicitly via GIT_SUBMODULES.
# ---------------------------------------------------------------------------
FetchContent_Declare(i18ncpp
    GIT_REPOSITORY https://github.com/GeTechG/i18ncpp.git
    GIT_TAG c2a1722b84eee113d995e44f9f5576ca232e87d4 # master @ 2026-04-13, v0.4.2
    # Path (not the submodule name) as it appears in .gitmodules:
    # [submodule "json"] path = thirdparty/json
    GIT_SUBMODULES thirdparty/json)

if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    add_compile_options(/MP) # cl.exe only; clang-cl does not understand /MP
endif()
FetchContent_MakeAvailable(glfw glm assimp imgui i18ncpp)

message(STATUS "FBX Preview: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} / ${CMAKE_SYSTEM_NAME}")

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui PUBLIC glfw)

# ---------------------------------------------------------------------------
# Viewer executable
# ---------------------------------------------------------------------------
# WIN32 = GUI subsystem: no console window is created on Windows. The -debug
# flag attaches/allocates one at runtime (see Platform::enableDebugConsole).
add_executable(fbx_preview WIN32
    src/main.cpp
    src/GLLoader.cpp
    src/Shader.cpp
    src/Model.cpp
    src/TextureLoader.cpp
    src/Renderer.cpp
    src/Ui.cpp
    src/Platform.cpp
    src/Localization.cpp
)

target_include_directories(fbx_preview PRIVATE
    src
    ${glfw_SOURCE_DIR}/deps          # glad/gl.h (header-only OpenGL loader)
    ${assimp_SOURCE_DIR}/contrib/stb # stb_image.h
)

target_compile_definitions(fbx_preview PRIVATE GLFW_INCLUDE_NONE)
# i18ncpp.h includes <nlohmann/json.hpp>, but i18ncpp links nlohmann_json
# PRIVATE, so consumers must request its include directories themselves.
target_link_libraries(fbx_preview PRIVATE glfw glm::glm assimp imgui i18ncpp nlohmann_json)

if(WIN32)
    target_link_libraries(fbx_preview PRIVATE comdlg32 shell32 ole32 windowscodecs)
    target_compile_definitions(fbx_preview PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

    # Windows executable icon (.ico resource). configure_file gives rc.exe an
    # absolute path with forward slashes, independent of its working directory.
    enable_language(RC)
    set(FBXPREVIEW_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/fbx_preview.ico")
    file(TO_CMAKE_PATH "${FBXPREVIEW_ICON}" FBXPREVIEW_ICON)
    configure_file(src/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/fbx_preview.rc" @ONLY)
    target_sources(fbx_preview PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fbx_preview.rc")
endif()

if(APPLE)
    # A real .app bundle is the only way to get a Dock/Finder icon on macOS.
    set_target_properties(fbx_preview PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "dev.fbxpreview.viewer"
        MACOSX_BUNDLE_BUNDLE_NAME "FBX Preview"
        MACOSX_BUNDLE_ICON_FILE "fbx_preview.icns")
    set(ICON_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/fbx_preview.icns")
    set_source_files_properties("${ICON_FILE}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(fbx_preview PRIVATE "${ICON_FILE}")

    # CFUserNotificationDisplayAlert (showErrorDialog) lives in CoreFoundation.
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_link_libraries(fbx_preview PRIVATE ${COREFOUNDATION_FRAMEWORK})
endif()

if(MSVC)
    # MSVC and clang-cl share the /-style flags; /MP is cl.exe-only.
    target_compile_options(fbx_preview PRIVATE /W4 /utf-8)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(fbx_preview PRIVATE /MP)
    endif()
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT fbx_preview)
else()
    target_compile_options(fbx_preview PRIVATE -Wall -Wextra)
endif()

# Ship the JSON languages next to the executable (i18ncpp reads them at startup).
# On CI these files come from the KAERIS translate job's artifact.
add_custom_command(TARGET fbx_preview POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/langs $<TARGET_FILE_DIR:fbx_preview>/langs
    COMMENT "Copying localization JSONs next to the executable"
    VERBATIM)

# Ship the bundled UI fonts (Font/) next to the executable: the viewer loads
# only these faces and refuses to start (with an error dialog) when they are
# missing or unreadable.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Font")
    add_custom_command(TARGET fbx_preview POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Font" "$<TARGET_FILE_DIR:fbx_preview>/Font"
        COMMENT "Copying bundled fonts next to the executable"
        VERBATIM)
endif()
