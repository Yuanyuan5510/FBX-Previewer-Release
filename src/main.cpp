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

#include "GL.h"
#include <GLFW/glfw3.h>

#include "Camera.h"
#include "Model.h"
#include "Platform.h"
#include "Renderer.h"
#include "TextureLoader.h"
#include "Ui.h"

#include <cstdio>
#include <filesystem>
#include <string>

namespace {

const char* kAppName = "FBX Preview";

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
    std::string title = kAppName;
    if (!status.empty()) title += "  -  " + status;
    glfwSetWindowTitle(app.window, title.c_str());
}

void frameModel(App& app) { app.camera.frame(app.model.center(), app.model.radius()); }

void loadModel(App& app, const std::string& path) {
    const std::string name = std::filesystem::u8path(path).filename().u8string();
    setTitle(app, "loading " + name + "...");

    std::string error;
    app.settings.selectedInstance = -1;
    if (!app.model.load(path, error)) {
        std::fprintf(stderr, "Failed to load '%s': %s\n", path.c_str(), error.c_str());
        setTitle(app, "failed to load " + name + ": " + error);
        return;
    }
    app.camera.resetAngles();
    frameModel(app);

    const ModelInfo& info = app.model.info();
    setTitle(app, name);
    std::printf("Loaded %s: %zu polygons (%zu tris, %zu quads, %zu n-gons), %zu verts, %zu textures, %zu missing, %.0f ms\n",
                name.c_str(), info.totals.polygons(), info.totals.triangles, info.totals.quads, info.totals.ngons,
                info.totals.vertices, info.textures, info.missingTextures, info.loadMs);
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

void onGlfwError(int code, const char* description) { std::fprintf(stderr, "GLFW error %d: %s\n", code, description); }

} // namespace

int main(int argc, char** argv) {
    glfwSetErrorCallback(onGlfwError);
    if (!glfwInit()) return 1;

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    glfwWindowHint(GLFW_SAMPLES, 4);
    glfwWindowHint(GLFW_SRGB_CAPABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);

    App app;
    app.window = glfwCreateWindow(1400, 860, kAppName, nullptr, nullptr);
    if (!app.window) {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(app.window);
    glfwSwapInterval(1);

    if (!gladLoadGL(glfwGetProcAddress)) {
        std::fprintf(stderr, "Failed to load OpenGL functions\n");
        glfwTerminate();
        return 1;
    }
    initTextureCaps();

    std::string error;
    if (!app.renderer.init(error)) {
        std::fprintf(stderr, "Renderer init failed:\n%s\n", error.c_str());
        glfwTerminate();
        return 1;
    }

    glfwSetWindowUserPointer(app.window, &app);
    glfwSetMouseButtonCallback(app.window, onMouseButton);
    glfwSetCursorPosCallback(app.window, onCursorPos);
    glfwSetScrollCallback(app.window, onScroll);
    glfwSetKeyCallback(app.window, onKey);
    glfwSetDropCallback(app.window, onDrop);
    glfwSetWindowRefreshCallback(app.window, onRefresh);
    uiInit(app.window); // after our callbacks, so ImGui chains to them

    const std::vector<std::string> args = commandLineArgsUtf8(argc, argv);
    if (args.size() > 1) app.pendingLoad = args[1];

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
