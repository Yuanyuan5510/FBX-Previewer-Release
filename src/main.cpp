// FBX Preview - a minimal, fast 3D model viewer (FBX, glTF/GLB, OBJ and more).
//
// Controls:
//   Left drag           orbit
//   Right/middle drag   pan (or Shift + left drag)
//   Wheel               zoom
//   Ctrl+O / O          open file          Drag & drop   open file
//   F                   frame model        R             reset view
//   1-9, 0              shading views      W             wireframe off/overlay/only
//   G                   grid               H             info panel
//   Esc                 quit
//
// Command line: fbx_preview [-debug] [-lang <locale>] [model]
//   -debug  attach/allocate a console and print diagnostics (Windows GUI build)
//   -lang   override the automatically detected system language

#include "GL.h"
#include <GLFW/glfw3.h>

#include "Camera.h"
#include "IconData.h"
#include "Localization.h"
#include "Model.h"
#include "PathUtf8.h"
#include "Platform.h"
#include "Renderer.h"
#include "TextureLoader.h"
#include "Ui.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using fbxp::tr;

// Only 64-bit binaries are supported (x86-64 on Windows/Linux, arm64 on
// macOS). A 32-bit build fails here instead of shipping a broken viewer.
static_assert(sizeof(void*) == 8, "FBX Preview only supports 64-bit builds");

namespace {

struct App {
    GLFWwindow* window = nullptr;
    Renderer renderer;
    Model model;
    OrbitCamera camera;
    ViewSettings settings;
    UiState ui;

    std::string pendingLoad; // set by callbacks, consumed in the main loop
    bool openDialogRequested = false;

    bool orbiting = false;
    bool panning = false;
    double lastX = 0.0, lastY = 0.0;
};

void setTitle(App& app, const std::string& status) {
    std::string title = tr("app.title");
    if (!status.empty()) title += "  -  " + status;
    glfwSetWindowTitle(app.window, title.c_str());
}

// The icon is embedded as a PNG byte array, so no asset file needs to ship
// with the executable. On Windows the .ico resource covers the exe/taskbar;
// glfwSetWindowIcon covers the window itself on Windows and X11 (macOS uses
// the bundle icon instead).
void setWindowIcon(GLFWwindow* window) {
#ifdef __APPLE__
    (void)window; // macOS uses the .app bundle icon; GLFW has no per-window icon
#else
    // stb_image's symbols are private to TextureLoader.cpp (STB_IMAGE_STATIC),
    // so decode through the existing image loader rather than including stb.
    DecodedImage icon = decodeImageMemory(fbxp::kIconPng, fbxp::kIconPngSize);
    if (!icon.ok) return;
    GLFWimage image{icon.width, icon.height, icon.rgba.data()};
    glfwSetWindowIcon(window, 1, &image); // GLFW copies the pixels before returning
#endif
}

void frameModel(App& app) { app.camera.frame(app.model.center(), app.model.radius()); }

void loadModel(App& app, const std::string& path) {
    const std::string name = fbxp::pathToUtf8(std::filesystem::u8path(path).filename());
    setTitle(app, tr("app.window.loading", {{"name", name}}));

    std::string error;
    app.settings.selectedInstance = -1;
    if (!app.model.load(path, error)) {
        std::fprintf(stderr, "%s\n",
                     tr("app.console.loadFailed", {{"path", path}, {"error", error}}).c_str());
        setTitle(app, tr("app.window.loadFailed", {{"name", name}, {"error", error}}));
        return;
    }
    app.camera.resetAngles();
    frameModel(app);

    const ModelInfo& info = app.model.info();
    setTitle(app, name);
    char ms[32];
    std::snprintf(ms, sizeof(ms), "%.0f", info.loadMs);
    std::printf("%s\n", tr("app.console.loaded",
                           {{"name", name},
                            {"polygons", std::to_string(info.totals.polygons())},
                            {"tris", std::to_string(info.totals.triangles)},
                            {"quads", std::to_string(info.totals.quads)},
                            {"ngons", std::to_string(info.totals.ngons)},
                            {"verts", std::to_string(info.totals.vertices)},
                            {"textures", std::to_string(info.textures)},
                            {"missing", std::to_string(info.missingTextures)},
                            {"ms", ms}}).c_str());
    std::fflush(stdout);
}

void drawFrame(App& app) {
    int w = 0, h = 0;
    glfwGetFramebufferSize(app.window, &w, &h);
    app.renderer.draw(app.model, app.camera, w, h, app.settings);
    uiDraw(app.ui, app.model, app.settings);
    glfwSwapBuffers(app.window);

    if (app.ui.openRequested) { app.ui.openRequested = false; app.openDialogRequested = true; }
    if (app.ui.frameRequested) { app.ui.frameRequested = false; frameModel(app); }
}

App& appFrom(GLFWwindow* window) { return *static_cast<App*>(glfwGetWindowUserPointer(window)); }

// --- Input callbacks (ImGui's backend chains to these) ----------------------

void onMouseButton(GLFWwindow* window, int button, int action, int mods) {
    App& app = appFrom(window);
    if (action == GLFW_RELEASE) {
        if (button == GLFW_MOUSE_BUTTON_LEFT) app.orbiting = app.panning = false;
        else app.panning = false;
        return;
    }
    if (uiWantsMouse()) return;
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        app.orbiting = !(mods & GLFW_MOD_SHIFT);
        app.panning = (mods & GLFW_MOD_SHIFT) != 0;
    } else if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE) {
        app.panning = true;
    }
    glfwGetCursorPos(window, &app.lastX, &app.lastY);
}

void onCursorPos(GLFWwindow* window, double x, double y) {
    App& app = appFrom(window);
    const float dx = static_cast<float>(x - app.lastX);
    const float dy = static_cast<float>(y - app.lastY);
    app.lastX = x;
    app.lastY = y;
    if (app.orbiting) {
        app.camera.orbit(dx, dy);
    } else if (app.panning) {
        int winW = 0, winH = 0;
        glfwGetWindowSize(window, &winW, &winH);
        app.camera.pan(dx, dy, static_cast<float>(winH));
    }
}

void onScroll(GLFWwindow* window, double, double yoffset) {
    if (uiWantsMouse()) return;
    appFrom(window).camera.zoom(static_cast<float>(yoffset));
}

void onKey(GLFWwindow* window, int key, int scancode, int action, int) {
    if (action != GLFW_PRESS || uiWantsKeyboard()) return;
    App& app = appFrom(window);

    // Digits by physical position (top row works without Shift on AZERTY too) + keypad.
    int digit = -1;
    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) digit = key - GLFW_KEY_0;
    else if (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9) digit = key - GLFW_KEY_KP_0;
    if (digit >= 0) {
        int index = digit == 0 ? 9 : digit - 1;
        if (index < static_cast<int>(ShadingView::Count)) app.settings.view = static_cast<ShadingView>(index);
        return;
    }
    if (key == GLFW_KEY_ESCAPE) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
        return;
    }

    // Letters by the character printed on the key (GLFW key codes are US-layout
    // positions, so on AZERTY the "W" key would otherwise arrive as Z).
    const char* name = glfwGetKeyName(key, scancode);
    char c = (name && name[0] && !name[1]) ? name[0] : 0;
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    switch (c) {
    case 'O': app.openDialogRequested = true; break;
    case 'F': frameModel(app); break;
    case 'R': app.camera.resetAngles(); frameModel(app); break;
    case 'W': app.settings.wire = static_cast<WireMode>((static_cast<int>(app.settings.wire) + 1) % 3); break;
    case 'G': app.settings.showGrid = !app.settings.showGrid; break;
    case 'H': app.ui.showPanel = !app.ui.showPanel; break;
    default: break;
    }
}

void onDrop(GLFWwindow* window, int count, const char** paths) {
    if (count > 0) appFrom(window).pendingLoad = paths[0];
}

void onRefresh(GLFWwindow* window) { drawFrame(appFrom(window)); } // keeps drawing while resizing

void onGlfwError(int code, const char* description) {
    std::fprintf(stderr, "%s\n",
                 tr("app.console.glError", {{"code", std::to_string(code)},
                                            {"description", description ? description : ""}}).c_str());
}

int fbxPreviewMain(const std::vector<std::string>& args) {
    // Parse first: -debug must be known before anything writes to stdout/stderr.
    bool debug = false;
    bool help = false;
    std::string localeOverride;
    std::string modelPath;
    std::string errorKey;
    std::string errorOption;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "-debug" || a == "--debug" || a == "/debug") {
            debug = true;
        } else if (a == "-lang" || a == "--lang") {
            if (i + 1 >= args.size()) errorKey = "app.cli.langMissing";
            else localeOverride = args[++i];
        } else if (a == "-h" || a == "--help") {
            help = true;
        } else if (!a.empty() && a[0] == '-') {
            errorKey = "app.cli.unknownOption";
            errorOption = a;
        } else if (modelPath.empty()) {
            modelPath = a;
        }
    }

    if (debug) enableDebugConsole(); // global helper in Platform.h

    const std::string title = "FBX Preview";
    // Fatal startup failure: a GUI build has no console, so tell the user with
    // a native dialog and leave without opening a window.
    const auto fatal = [&title](const std::string& message) {
        std::fprintf(stderr, "%s\n", message.c_str());
        std::fflush(stderr);
        showErrorDialog(title, message);
    };

    // --- Preflight: damaged executable, missing language packs, missing fonts.
    std::string detail;
    if (!checkExecutableIntegrity(detail)) {
        fatal(fbxp::trOrEnglish(
            "app.error.executable",
            "FBX Preview cannot start.\n\nThe program file is damaged or incomplete.\n\n{detail}\n\nDownload and extract the release package again.",
            {{"detail", detail}}));
        return 1;
    }
    if (!decodeImageMemory(fbxp::kIconPng, fbxp::kIconPngSize).ok) {
        fatal(fbxp::trOrEnglish(
            "app.error.executable",
            "FBX Preview cannot start.\n\nThe program file is damaged or incomplete.\n\n{detail}\n\nDownload and extract the release package again.",
            {{"detail", "the embedded icon resource is unreadable"}}));
        return 1;
    }

    const bool langsOk = fbxp::initLocalization(localeOverride, debug);
    if (!langsOk) {
        std::string where = "langs/en.json";
        const std::string exeDir = executableDir();
        if (!exeDir.empty())
            where = fbxp::pathToUtf8(std::filesystem::u8path(exeDir) / "langs" / "en.json");
        fatal(fbxp::trOrEnglish(
            "app.error.langsMissing",
            "FBX Preview cannot start.\n\nThe language files are missing or unreadable.\n\n{detail}\n\nDownload and extract the release package again.",
            {{"detail", where}}));
        return 1;
    }

    const std::string fontProblem = bundledFontProblem();
    if (!fontProblem.empty()) {
        fatal(fbxp::trOrEnglish(
            "app.error.fontsMissing",
            "FBX Preview cannot start.\n\nThe UI font files are missing or unreadable.\n\n{detail}\n\nDownload and extract the release package again.",
            {{"detail", fontProblem}}));
        return 1;
    }

    if (!errorKey.empty()) {
        fatal(tr(errorKey.c_str(), {{"option", errorOption}}) + "\n\n" + tr("app.cli.usage"));
        return 1;
    }
    if (help) {
        std::printf("%s\n", tr("app.cli.usage").c_str());
        return 0;
    }

    glfwSetErrorCallback(onGlfwError);
    if (!glfwInit()) {
        fatal(tr("app.console.glInitFailed"));
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_SAMPLES, 4);
    glfwWindowHint(GLFW_SRGB_CAPABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);

    App app;
    app.window = glfwCreateWindow(1400, 860, tr("app.title").c_str(), nullptr, nullptr);
    if (!app.window) {
        glfwTerminate();
        fatal(fbxp::trOrEnglish(
            "app.error.window",
            "FBX Preview cannot start.\n\nCreating an OpenGL 3.3 window failed.\nThe program file may be damaged, or the graphics driver does not support OpenGL 3.3."));
        return 1;
    }
    setWindowIcon(app.window);
    glfwMakeContextCurrent(app.window);
    glfwSwapInterval(1);

    if (!gladLoadGL(glfwGetProcAddress)) {
        glfwTerminate();
        fatal(tr("app.console.glLoaderFailed"));
        return 1;
    }
    initTextureCaps();

    std::string error;
    if (!app.renderer.init(error)) {
        glfwTerminate();
        fatal(tr("app.console.rendererInitFailed", {{"error", error}}));
        return 1;
    }

    glfwSetWindowUserPointer(app.window, &app);
    glfwSetMouseButtonCallback(app.window, onMouseButton);
    glfwSetCursorPosCallback(app.window, onCursorPos);
    glfwSetScrollCallback(app.window, onScroll);
    glfwSetKeyCallback(app.window, onKey);
    glfwSetDropCallback(app.window, onDrop);
    glfwSetWindowRefreshCallback(app.window, onRefresh);
    if (!uiInit(app.window)) { // after our callbacks, so ImGui chains to them
        app.renderer.shutdown();
        glfwDestroyWindow(app.window);
        glfwTerminate();
        fatal(fbxp::trOrEnglish(
            "app.error.fontsMissing",
            "FBX Preview cannot start.\n\nThe UI font files are missing or unreadable.\n\n{detail}\n\nDownload and extract the release package again.",
            {{"detail", "the bundled font files could not be loaded"}}));
        return 1;
    }

    if (!modelPath.empty()) app.pendingLoad = modelPath;

    // Event-driven loop: after each input, draw a couple of extra frames so
    // ImGui can settle (hover, auto-resize), then sleep until the next event.
    int extraFrames = 2;
    while (!glfwWindowShouldClose(app.window)) {
        if (extraFrames > 0) {
            glfwPollEvents();
            --extraFrames;
        } else {
            glfwWaitEvents();
            extraFrames = 2;
        }

        if (!app.pendingLoad.empty()) {
            std::string path;
            path.swap(app.pendingLoad);
            loadModel(app, path);
            extraFrames = 2;
        }
        if (app.openDialogRequested) {
            app.openDialogRequested = false;
            app.orbiting = app.panning = false; // button releases are lost while the dialog is open
            if (auto path = openModelFileDialog(app.window, supportedModelExtensions())) loadModel(app, *path);
            extraFrames = 2;
        }
        drawFrame(app);
    }

    app.model.release(); // GL objects must go before the context does
    uiShutdown();
    app.renderer.shutdown();
    glfwDestroyWindow(app.window);
    glfwTerminate();
    return 0;
}

} // namespace

#ifdef _WIN32
// WIN32 subsystem: no console window on startup. -debug attaches one.
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return fbxPreviewMain(commandLineArgsUtf8(0, nullptr));
}
#else
int main(int argc, char** argv) {
    return fbxPreviewMain(commandLineArgsUtf8(argc, argv));
}
#endif
