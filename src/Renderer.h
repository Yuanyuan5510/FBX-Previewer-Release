#pragma once
#include "Camera.h"
#include "GL.h"
#include "Model.h"
#include <string>

enum class ShadingView : int {
    Lit, Clay, BaseColor, Metallic, Roughness, Normals, Occlusion, Emissive, UVs, VertexColor, Count
};
const char* shadingViewName(ShadingView v);

enum class WireMode : int { Off, Overlay, Only };

struct ViewSettings {
    ShadingView view = ShadingView::Lit;
    WireMode wire = WireMode::Off;
    bool showGrid = true;
    bool flipNormalY = false; // DirectX-style normal maps
    float exposure = 1.0f;
    int selectedInstance = -1;
};

class Renderer {
public:
    bool init(std::string& error);
    void shutdown();
    void draw(const Model& model, const OrbitCamera& camera, int framebufferWidth, int framebufferHeight,
              const ViewSettings& settings);

private:
    void drawMesh(const Model& model, const MeshInstance& inst, bool highlight);
    void drawGrid(const Model& model, const glm::mat4& viewProj);

    GLuint meshProgram_ = 0;
    struct {
        GLint viewProj, model, normalMat, camPos, keyDir, fillDir, viewMode, flipNormalY, exposure;
        GLint baseColor, metallic, roughness, emissive, normalScale, occStrength, alphaMode, alphaCutoff;
        GLint unlit, useVertexColor, useBaseAlpha, normalTwoChannel, highlight;
        GLint texFlags, texChannel, texXform;
    } u_{};

    GLuint edgeProgram_ = 0;
    GLint uEdgeViewProj_ = -1, uEdgeModel_ = -1, uEdgeColor_ = -1;

    GLuint gridProgram_ = 0;
    GLint uGridMvp_ = -1, uGridColor_ = -1, uGridExtent_ = -1;
    GLuint gridVao_ = 0, gridVbo_ = 0;
    GLsizei gridVertexCount_ = 0;
    static constexpr int kGridHalfCells = 10;
};
