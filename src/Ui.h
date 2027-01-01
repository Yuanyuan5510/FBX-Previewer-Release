#pragma once
#include "Model.h"
#include "Renderer.h"

#include <string>

struct GLFWwindow;

struct UiState {
    bool showPanel = true;
    bool openRequested = false;  // "Open..." button clicked
    bool frameRequested = false; // "Frame" button clicked
};

// Startup preflight: checks that the bundled Font/ faces required for the
// active locale (Font/other as Latin/Cyrillic base, plus the locale's own CJK
// face) exist and are usable TrueType files. Returns an empty string when
// everything is in place, otherwise a short description of what is missing.
std::string bundledFontProblem();

// Creates the ImGui context and loads the bundled faces. Returns false when
// none could be loaded; the caller reports the failure and does not start.
bool uiInit(GLFWwindow* window);
void uiShutdown();
void uiDraw(UiState& state, const Model& model, ViewSettings& settings); // builds and renders the UI
bool uiWantsMouse();
bool uiWantsKeyboard();
