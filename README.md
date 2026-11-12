# FBX Preview

A small, fast 3D model viewer for a strict, honest glimpse at an asset —
written in C++17 / OpenGL 3.3.

## Formats

**Models** (via Assimp): fbx, glb/gltf (incl. Draco), obj, dae, 3ds, stl, ply, off, x,
lwo/lws, ac, ase, 3mf, amf, ms3d, dxf, b3d, smd, md2/md3/md5mesh, mdl, iqm, ogex,
cob, xgl, nff, irrmesh, ogre mesh.xml, pmx.
The empty-state panel lists the exact extensions compiled in.

**Textures**: png, jpg, tga, bmp, psd, gif, hdr (stb_image) · DDS BC1–BC7 kept
GPU-compressed · TIFF, WebP, JPEG-XR, HEIF… through Windows Imaging Component.
Textures decode in parallel. Embedded textures (GLB, FBX) are supported.

Missing textures are searched next to the model, in sub-folders and in the parent
folder (absolute paths from the author's machine are common in FBX files), and by
the same name with another extension. Anything not found is listed in red.

## Materials

Metal/roughness PBR (GGX, procedural studio lighting, ACES tone mapping):
base color, metallic, roughness, normal, occlusion, emissive, opacity maps;
packed ORM textures; glTF alpha modes (opaque / mask / blend, sorted);
KHR_materials_unlit, emissive strength, texture transforms, UV sets 0/1, vertex colors.
FBX PBR from 3ds Max (Physical), Maya (Stingray / Standard Surface) and Blender
exports are mapped; legacy Phong/Lambert materials are converted.

## Info panel

- True polygon counts measured **before triangulation**: triangles, quads, n-gons,
  plus triangulated count, vertices (unique positions, like a DCC tool), edges.
- Per-object table, material/texture report (size, format, where it was found).
- Shading views: Lit, Clay, Base color, Metallic, Roughness, Normals, Occlusion,
  Emissive, UV checker, Vertex color.
- Wireframe shows the real polygon edges (quads stay quads), overlay or alone.

## Build

Requires CMake ≥ 3.24 and a C++17 compiler (Visual Studio 2022/2026 on Windows).
All dependencies (GLFW, GLM, Assimp, Dear ImGui) are downloaded on first configure.

```powershell
cmake -S . -B build
cmake --build build --config Release --parallel
.\build\Release\fbx_preview.exe path\to\model.fbx
```

Use `Release` (or `RelWithDebInfo`): Assimp in Debug is much slower to import.
Set `FBXPREVIEW_DEBUG=1` to print the resolved materials to the console.

## Controls

Open a model by command line, drag & drop, or **Ctrl+O**. Letter shortcuts follow
the printed key (AZERTY/QWERTZ friendly).

| Input                                | Action                          |
|--------------------------------------|---------------------------------|
| Left drag                            | Orbit                           |
| Right / middle drag, Shift+Left drag | Pan                             |
| Mouse wheel                          | Zoom                            |
| 1 … 9, 0                             | Shading view                    |
| W                                    | Wireframe: off → overlay → only |
| F / R                                | Frame model / reset view        |
| G                                    | Grid                            |
| H                                    | Info panel                      |
| O / Ctrl+O                           | Open file                       |
| Esc                                  | Quit                            |

## Code layout

| File                    | Role |
|-------------------------|------|
| `src/main.cpp`          | Window, input, event-driven main loop (idle = 0% CPU) |
| `src/Model.*`           | Import, polygon stats, mesh build/dedup, materials, texture resolution |
| `src/TextureLoader.*`   | DDS / stb / WIC decoding, parallel decode, GL upload |
| `src/Renderer.*`        | PBR shader, inspection views, wireframe, alpha sorting, grid |
| `src/Ui.*`              | Dear ImGui info panel |
| `src/Camera.h`          | Orbit camera |
| `src/Platform.*`        | Native file dialog, UTF-8 command line (Windows) |
| `src/Shader.*`, `src/GLLoader.cpp` | GL helpers |
