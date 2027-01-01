#pragma once
#include "GL.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

enum class AlphaMode { Opaque, Mask, Blend };

enum TexSlot : int {
    SlotBaseColor,
    SlotMetallic,
    SlotRoughness,
    SlotNormal,
    SlotOcclusion,
    SlotEmissive,
    SlotOpacity,
    SlotCount
};
std::string texSlotName(int slot);

struct TextureBinding {
    GLuint texture = 0;
    int uvIndex = 0;   // 0 or 1
    int channel = 0;   // r,g,b,a for scalar maps
    bool invert = false; // glossiness used as roughness, transparency as opacity...
    glm::vec2 uvScale{1.0f}, uvOffset{0.0f};
};

// What happened to each texture reference, for the UI.
struct TextureReport {
    std::string reference; // as written in the file (empty = slot unused)
    std::string resolved;  // "embedded" or the path it was loaded from
    std::string format;
    int width = 0, height = 0;
    bool missing = false;     // not found / failed to decode
    bool substituted = false; // found with a different extension
    std::string note;         // error or remark
};

struct Material {
    std::string name;
    std::string shading; // "PBR metal/rough", "Phong (converted)", "Unlit"...
    glm::vec4 baseColor{0.8f, 0.8f, 0.8f, 1.0f};
    float metallic = 0.0f;
    float roughness = 0.6f;
    glm::vec3 emissive{0.0f};
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    bool unlit = false;
    bool doubleSided = true;
    bool useVertexColor = false;
    bool useBaseTextureAlpha = true; // false when the alpha channel isn't declared as opacity (FBX/OBJ)
    bool normalTwoChannel = false; // BC5 normal maps: rebuild Z in the shader
    TextureBinding tex[SlotCount];
    TextureReport report[SlotCount];
};

struct PolyStats {
    size_t triangles = 0;     // source polygons with 3 sides
    size_t quads = 0;         // ... 4 sides
    size_t ngons = 0;         // ... 5+ sides
    size_t renderTriangles = 0;
    size_t vertices = 0;      // unique positions (what a DCC tool reports)
    size_t edges = 0;
    size_t gpuVertices = 0;   // after splitting on normals/UVs
    size_t linesPoints = 0;   // non-polygon primitives (not drawn)

    size_t polygons() const { return triangles + quads + ngons; }
    void add(const PolyStats& o) {
        triangles += o.triangles; quads += o.quads; ngons += o.ngons; renderTriangles += o.renderTriangles;
        vertices += o.vertices; edges += o.edges; gpuVertices += o.gpuVertices; linesPoints += o.linesPoints;
    }
};

struct GpuMesh {
    std::string name;
    GLuint vao = 0, vbo = 0, ebo = 0;
    GLsizei triangleIndexCount = 0;
    GLsizei edgeIndexCount = 0; // line indices stored after the triangles in the same buffer
    unsigned materialIndex = 0;
    glm::vec3 localMin{0.0f}, localMax{0.0f};
    PolyStats stats;
    bool hasNormals = false, hasUV0 = false, hasUV1 = false, hasColors = false, hasTangents = false;
};

struct MeshInstance {
    unsigned meshIndex = 0;
    std::string nodeName;
    glm::mat4 world{1.0f};
    glm::mat3 normalMatrix{1.0f};
};

struct ModelInfo {
    std::string fileName;
    std::string format;
    uintmax_t fileSize = 0;
    double loadMs = 0.0;
    PolyStats totals; // summed over instances
    size_t textures = 0;
    size_t missingTextures = 0;
    float unitToMeters = 0.0f; // 0 = unknown
    std::vector<std::string> warnings;
};

// A model loaded from disk and uploaded to the GPU.
// Requires a current OpenGL context for load() and release().
class Model {
public:
    Model() = default;
    ~Model() { release(); }
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    bool load(const std::string& pathUtf8, std::string& error);
    void release();

    bool empty() const { return instances_.empty(); }
    const std::vector<GpuMesh>& meshes() const { return meshes_; }
    const std::vector<MeshInstance>& instances() const { return instances_; }
    const std::vector<Material>& materials() const { return materials_; }
    const ModelInfo& info() const { return info_; }

    glm::vec3 boundsMin() const { return boundsMin_; }
    glm::vec3 boundsMax() const { return boundsMax_; }
    glm::vec3 center() const { return (boundsMin_ + boundsMax_) * 0.5f; }
    float radius() const { return glm::length(boundsMax_ - boundsMin_) * 0.5f; }

private:
    std::vector<GpuMesh> meshes_;
    std::vector<MeshInstance> instances_;
    std::vector<Material> materials_;
    std::vector<GLuint> textures_;
    ModelInfo info_;
    glm::vec3 boundsMin_{-1.0f};
    glm::vec3 boundsMax_{1.0f};
};

// File extensions the importer is built with (lowercase, no dot).
const std::vector<std::string>& supportedModelExtensions();
