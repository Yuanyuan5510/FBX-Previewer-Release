#pragma once
#include "GL.h"
#include <glm/glm.hpp>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

enum class AlphaUsage { None, Mask, Blend }; // what the alpha channel of an image looks like

// A decoded image, ready to upload. Either RGBA8 pixels or pre-compressed
// mip levels (DDS). Rows are stored top-first (shaders flip V accordingly).
struct DecodedImage {
    bool ok = false;
    std::string error;
    std::string format; // human readable, e.g. "PNG", "DDS BC7", "TIFF (WIC)"
    int width = 0, height = 0;

    std::vector<unsigned char> rgba; // uncompressed RGBA8

    bool compressed = false;
    GLenum glFormatLinear = 0, glFormatSrgb = 0;
    std::vector<std::vector<unsigned char>> levels; // compressed mip chain
    int channels = 4;                               // 1/2 for BC4/BC5 (normal maps need Z rebuilt)

    AlphaUsage alpha = AlphaUsage::None;
    glm::vec3 averageColor{0.5f};
};

struct TextureCaps {
    bool s3tc = false, rgtc = true, bptc = false;
    float maxAnisotropy = 1.0f;
};

void initTextureCaps(); // call once after the GL context is ready
const TextureCaps& textureCaps();

DecodedImage decodeImageMemory(const unsigned char* data, size_t size);
DecodedImage decodeImageFile(const std::filesystem::path& path);

// Decodes many jobs in parallel. Each job is either a file or a memory blob.
struct DecodeJob {
    std::filesystem::path file;
    const unsigned char* memory = nullptr;
    size_t memorySize = 0;
    DecodedImage result;
};
void decodeParallel(std::vector<DecodeJob>& jobs);

// GL upload (main thread). wrapS/T: GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT.
GLuint uploadImage(const DecodedImage& image, bool srgb, GLenum wrapS = GL_REPEAT, GLenum wrapT = GL_REPEAT);
