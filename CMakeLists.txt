cmake_minimum_required(VERSION 3.24)
project(FBXPreview VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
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
set(ASSIMP_BUILD_ZLIB                    ON  CACHE BOOL "" FORCE)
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

if(MSVC)
    add_compile_options(/MP) # parallel compilation for the dependencies too
endif()
FetchContent_MakeAvailable(glfw glm assimp imgui)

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
add_executable(fbx_preview
    src/main.cpp
    src/GLLoader.cpp
    src/Shader.cpp
    src/Model.cpp
    src/TextureLoader.cpp
    src/Renderer.cpp
    src/Ui.cpp
    src/Platform.cpp
)

target_include_directories(fbx_preview PRIVATE
    src
    ${glfw_SOURCE_DIR}/deps          # glad/gl.h (header-only OpenGL loader)
    ${assimp_SOURCE_DIR}/contrib/stb # stb_image.h
)

target_compile_definitions(fbx_preview PRIVATE GLFW_INCLUDE_NONE)
target_link_libraries(fbx_preview PRIVATE glfw glm::glm assimp imgui)

if(WIN32)
    target_link_libraries(fbx_preview PRIVATE comdlg32 shell32 ole32 windowscodecs)
    target_compile_definitions(fbx_preview PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(MSVC)
    target_compile_options(fbx_preview PRIVATE /W4 /utf-8 /MP)
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT fbx_preview)
else()
    target_compile_options(fbx_preview PRIVATE -Wall -Wextra)
endif()
