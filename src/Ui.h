#pragma once
#include "Model.h"
#include "Renderer.h"

struct GLFWwindow;

struct UiState {
    bool showPanel = true;
    bool openRequested = false;  // "Open..." button clicked
    bool frameRequested = false; // "Frame" button clicked
};

void uiInit(GLFWwindow* window);
void uiShutdown();
void uiDraw(UiState& state, const Model& model, ViewSettings& settings); // builds and renders the UI
bool uiWantsMouse();
bool uiWantsKeyboard();
