<p align="center">
  <img src="assets/fbx_preview.png" width="128" height="128" alt="FBX Preview icon">
</p>

<h1 align="center">FBX Preview</h1>

<p align="center">
  A small, fast 3D model viewer for a strict, honest glimpse at an asset —<br>
  written in C++20 / OpenGL 3.3.
</p>

<p align="center">
  <a href="https://github.com/Yuanyuan5510/FBX-Previewer-Release/releases/latest">
    <img src="https://img.shields.io/badge/Download-latest_release-2ea44f?style=for-the-badge&logo=github&logoColor=white" alt="Download the latest release">
  </a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white" alt="C++20">
  <img src="https://img.shields.io/badge/OpenGL-3.3-5586A4?logo=opengl&logoColor=white" alt="OpenGL 3.3">
  <img src="https://img.shields.io/badge/CMake-3.24%2B-064F8C?logo=cmake&logoColor=white" alt="CMake 3.24+">
  <img src="https://img.shields.io/badge/GLFW-3.4-000000" alt="GLFW 3.4">
  <img src="https://img.shields.io/badge/GLM-1.0-000000" alt="GLM 1.0">
  <img src="https://img.shields.io/badge/Assimp-5.4-000000" alt="Assimp 5.4">
  <img src="https://img.shields.io/badge/Dear%20ImGui-1.91-000000" alt="Dear ImGui 1.91">
  <img src="https://img.shields.io/badge/CI-GitHub%20Actions-2088FF?logo=githubactions&logoColor=white" alt="GitHub Actions">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Windows-x64-0078D6?logo=windows11&logoColor=white" alt="Windows x64">
  <img src="https://img.shields.io/badge/Linux-x86__64-FCC624?logo=linux&logoColor=black" alt="Linux x86-64">
  <img src="https://img.shields.io/badge/macOS-arm64-000000?logo=apple&logoColor=white" alt="macOS arm64">
  <a href="LICENSE.md"><img src="https://img.shields.io/badge/License-GPLv3-3DA639?logo=gplv3&logoColor=white" alt="GPLv3"></a>
</p>

## Screenshots

| Simplified Chinese (`-lang zh`) | Russian (`-lang ru`) |
|:---:|:---:|
| <img src="assets/desktop-zh.png" alt="FBX Preview with the Simplified Chinese UI" width="640"> | <img src="assets/desktop-ru.png" alt="FBX Preview with the Russian UI" width="640"> |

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

**Compilation and translation for releases both run on GitHub Actions CI** (see
[CI](#ci)); neither is done locally as part of the release flow. The commands
below are for local development only.

Requires CMake ≥ 3.24, a C++20 compiler and a **64-bit** target. MSVC,
clang-cl, GCC, Clang and AppleClang are supported; the CI matrix builds all of
them. **Only 64-bit is supported**: Windows x64 (MSVC, clang-cl), Linux x86-64
(GCC, Clang) and macOS arm64 (AppleClang, `.app` bundle). There is no 32-bit
build — CMake refuses to configure one (`CMAKE_SIZEOF_VOID_P`), `src/main.cpp`
rejects it with a `static_assert`, and the startup self-check expects a 64-bit
PE32+/ELF64/Mach-O image. 32-bit would also exhaust the 2 GB user address space
on real scenes.
All dependencies (GLFW, GLM, Assimp, Dear ImGui,
[GeTechG/i18ncpp](https://github.com/GeTechG/i18ncpp)) are fetched on first
configure; i18ncpp also pulls its `nlohmann/json` submodule
(`thirdparty/json`). On Linux GLFW is built with the X11 backend only
(`GLFW_BUILD_WAYLAND OFF`, so no `wayland-scanner` is needed); it also runs on
Wayland desktops through XWayland.

```powershell
cmake -S . -B build
cmake --build build --config Release --parallel
.\build\Release\fbx_preview.exe path\to\model.fbx
```

Use `Release` (or `RelWithDebInfo`): Assimp in Debug is much slower to import.
Set `FBXPREVIEW_DEBUG=1` to print the resolved materials to the console.
On macOS the target is an application bundle (`build/fbx_preview.app`), which
is where the icon and the copied `langs/` and `Font/` folders live.

The executable ships the `langs/` folder next to it. On CI that folder comes
from the translation artifact; locally only `langs/en.json` exists, so the UI is
English unless you supply a `<locale>.json` yourself.

### Command line

```
fbx_preview [-debug] [-lang <locale>] [model]
```

* **`-debug`** — attach (or allocate) a console and print diagnostics. On Windows
  the executable uses the GUI subsystem, so **no console window appears** on a
  normal start; `-debug` is the only way to see stdout/stderr.
* **`-lang zh`** / **`-lang zh-Hant`** — override the automatically detected
  system language with a KAERIS language code.
* **`--help`** — print the usage line.

### Startup checks

Before a window is created the viewer runs a preflight. Any failure shows a
native error dialog — `MessageBoxW` on Windows, `CFUserNotification` on macOS,
`zenity`/`kdialog` on Linux, and always a stderr copy — and exits with status 1
instead of opening a broken UI:

| Check | Dialog key |
|---|---|
| Executable image: PE/ELF/Mach-O headers, machine type, and every section/segment inside the file; plus the embedded icon PNG decodes | `app.error.executable` |
| `langs/en.json` next to the executable exists and loads through i18ncpp | `app.error.langsMissing` |
| Bundled faces needed for the active locale: the `Font/other/` Latin base and the locale's own face (`zh`, `zh-Hant`, `ja`) exist and are TrueType files | `app.error.fontsMissing` |
| GLFW init, OpenGL 3.3 window, GL loader, renderer init | `app.console.*`, `app.error.window` |

The dialog text is translated when the language packs loaded, and falls back to
built-in English when the packs themselves are what is missing
(`fbxp::trOrEnglish`). `-debug` prints the same message to the console. There
is no silent fallback to a system font or a missing language.

## Localization

All user-visible strings live in `langs/<locale>.json`; the C++ sources only
contain keys like `tr("app.ui.polygons")`. Import and processing is done by
[GeTechG/i18ncpp](https://github.com/GeTechG/i18ncpp):

* `i18n::I18N::loadLocaleFromFile` takes the locale from the **file name**
  (`zh-Hant.json` → `zh-Hant`) and flattens nested JSON objects into dotted
  keys, so `{"app": {"ui": {"polygons": "..."}}}` becomes `app.ui.polygons`.
* `setLocale(std::vector<std::string>)` + `setFallbackLocale("en")` gives a
  locale chain with ancestry fallback; `tr(key)` resolves it.
* `fbxp::tr()` adds the `{name}` substitution used by the viewer on top.

At startup the OS language is detected (`GetLocaleInfoEx` on Windows,
`LC_ALL`/`LC_MESSAGES`/`LANG` on Linux/macOS), normalized (e.g. `zh_CN.UTF-8`
→ `zh-CN`) and mapped to the closest pack; English is always loaded as the
fallback. Files are looked up next to the executable, then in the working
directory.

`langs/en.json` is the **only committed** language file. All other files are
generated by the KAERIS translate job on CI and are gitignored.

### Fonts and non-Latin text

ImGui builds a **static** font atlas: codepoints that are not in the atlas are
drawn as `?`. The viewer therefore ships its own UI faces in `Font/`, which
CMake copies next to the executable (and bundles the same way as `langs/`):

| Folder | Face | Used for |
|---|---|---|
| `Font/zh/` | `SourceHanSerifSC-Regular.ttf` (SIL OFL) | Simplified Chinese (`zh`, `zh-CN`, …) |
| `Font/zh-Hant/` | `KatagamiCJKTC-Regular.ttf` | Traditional Chinese (`zh-Hant`, `zh-TW`, `zh-HK`, …) |
| `Font/ja/` | `KatagamiCJKJP-Regular.ttf` | Japanese (`ja`) |
| `Font/other/` | `Inter-VariableFont_opsz,wght.ttf` (SIL OFL, see `Font/other/OFL.txt`) | Every other locale (including `en`, `ru`) |

The Katagami and Source Han Serif faces are static `wght=400` (Regular)
instances of the upstream variable fonts: stb_truetype ignores `fvar` axes and
would render their default instance (Katagami: `wght=100` Thin, Source Han
Serif: `wght=250`, both barely legible at 15 px). Re-instance with
`fonttools varLib.instancer <font> wght=400 --update-name-table` if the fonts
are ever updated. `Font/zh/` ships the **SC** subfamily (font number 2) as a
standalone `.ttf`: the distribution is a `.ttc` collection of five regional
faces whose default weight is 250, and stb_truetype reads neither `fvar` nor a
non-zero collection index unless the loader asks for it. Inter's default
instance is already Regular (`wght=400`), so
its variable file is used as shipped. Italic/oblique files in a font folder
(`Inter-Italic-*.ttf`) are skipped whenever an upright face exists, so they can
never be picked as the base UI face.

Only fonts inside `Font/` are loaded — system fonts are never scanned for CJK
coverage. `uiInit()` uses `Font/other/` as the base face for every locale and
merges the active locale's subfolder into it, so Latin/Cyrillic always come
from Inter while CJK glyphs come from the locale face.
The glyph set is derived from the actual text in `langs/*.json` (including
`\uXXXX` escapes), plus Cyrillic and the 2,500 most common Chinese characters
as a safety net for user-supplied model, material and file names. Adding a
language never requires a C++ change here — the new pack's characters are
picked up automatically at startup. The range array is kept in static storage
because ImGui only stores the pointer and reads it when the atlas is built on
the first frame; a local array there caused missing ASCII glyphs and
occasional startup crashes.

`bundledFontProblem()` checks the required faces before the window opens;
when they are missing or unreadable (for example `Font/` was not deployed next
to the executable, or a face is truncated or CFF-only) the viewer shows an error
dialog and does not start. There is no silent fallback to a system font, and
`uiInit()` returns failure instead of adding ImGui's built-in Latin font.

## Application icon

`assets/fbx_preview.ico` (Windows), `assets/fbx_preview.icns` (macOS bundle)
and `assets/fbx_preview.png` are generated by `tools/make_icon.py`, which draws
an isometric wireframe cube with a UV grid and vertex handles using only the
Python standard library. The 128 px PNG is also embedded as
`src/IconData.h`, so `glfwSetWindowIcon()` can set the window icon at runtime
on Windows and X11 without shipping an extra file.

* Windows: `src/app.rc.in` is configured by CMake into an `.rc` resource, so
  Explorer and the taskbar show the icon on `fbx_preview.exe`.
* macOS: the executable is built as a `.app` bundle with
  `MACOSX_BUNDLE_ICON_FILE = fbx_preview.icns` (the Dock/Finder icon).
* Linux: the runtime `glfwSetWindowIcon()` supplies `_NET_WM_ICON`.

Run `python tools/make_icon.py` after changing the artwork and
`python tools/make_icon.py --check` to verify the committed assets match.

## CI

`.github/workflows/ci.yml` is the whole release pipeline — no local compile or
translate step is needed:

| Stage | What happens |
|---|---|
| `check` | Static Python checks: key sets, `tr()` parameters, locale JSONs, workflow structure, validator self-test, and icon asset sync. No compiler, no secrets. |
| `translate` | `needs: check`. Installs the [KAERIS](https://kaeris.dev/docs/cli) CLI and runs `kaeris translate langs/en.json --langs zh,zh-Hant,ja,de,fr,es,ru --out langs`; API key from the repository secret **`KAERIS`** via `KAERIS_API_KEY`. `--tm kaeris-tm.json` keeps KAERIS's translation memory at the repo root, so `langs/` holds only language packs (`kaeris-tm.json` is ignored by the validator anyway). Then `kaeris check` (offline QA) and the project validator run. Generated `langs/*.json` are uploaded as the **`locales` artifact**. |
| `build` | `needs: translate`. Downloads the `locales` artifact into `langs/` and builds the matrix: Windows (MSVC, clang-cl), Ubuntu (GCC, Clang), macOS (AppleClang). Artifacts contain the executable plus `langs/` and `Font/`. |

The secret is set under *Settings → Secrets and variables → Actions → New
repository secret*, name `KAERIS`. It is never written to disk or logged; the
CLI reads it from the environment. If it is absent (e.g. a PR from a fork),
KAERIS falls back to its free demo limits — 7 targets × a ~5.5 KB source file
fits within the 8-language / 10,000-character demo, so the pipeline still works.

Language codes must be valid KAERIS codes (`kaeris languages`): `zh` is
Simplified Chinese, `zh-Hant` is Traditional Chinese. The translate command also
uses `--keep` for brand/technical terms and `--context`/`--tone` for consistent
wording; `--receipt` records the run's character counts.

Two artifacts are produced: `locales` (the generated language files, consumed by
the build job) and `FBXPreview-<matrix.name>` (executable + `langs/` + `Font/`) for each
matrix entry. The `check` job also asserts that the workflow keeps the
`check → translate → artifact → build` hand-off intact.

### Adding or changing strings

Strings are never edited in a translated file. The flow is:

1. Use `tr("app.some.key")` in the C++ sources (and pass every `{name}` the
   string needs as a `tr()` parameter).
2. Run `python tools/extract_strings.py --update` to add the key to
   `langs/en.json`, then replace the `[TODO]` value with the English text.
3. Run `python tools/check_locales.py` and commit **only** the source changes
   and `langs/en.json`.
4. On push/PR the `translate` job regenerates every other language with KAERIS,
   checks the result and hands it to the build job. Generated files are
   gitignored, so they never appear in a commit.

### Adding a language

1. Pick a code from `kaeris languages` and append it to `KAERIS_LANGS` in
   `.github/workflows/ci.yml` (the same variable drives `kaeris translate` and
   `kaeris check`). Note the free demo limit of 8 languages per run.
2. No C++ change is needed: i18ncpp derives the locale from the file name and
   `initLocalization` falls back from `<lang>-<REGION>` to `<lang>` to `en`.
   Chinese is the one special case (`zh` / `zh-Hant`) handled in
   `localeCandidates()` in `src/Localization.cpp`.
3. The new `<lang>.json` shows up in the `locales` artifact and in the packaged
   `langs/` folder of every build artifact.

### Local checks (no compiler, no translation)

```bash
python tools/extract_strings.py --check    # source keys vs. langs/en.json
python tools/extract_strings.py --update   # add newly introduced keys
python tools/check_locales.py              # key sets, placeholders, CI yaml
python tools/check_locales.py --self-test  # offline unit checks
python tools/make_icon.py --check         # generated icon assets in sync
```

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
| `src/Ui.*`              | Dear ImGui info panel, bundled-font preflight and atlas driven by the active locale |
| `Font/`                 | Bundled UI fonts per language (`zh`, `zh-Hant`, `ja`, `other`) |
| `src/Camera.h`          | Orbit camera |
| `src/Platform.*`        | Native file dialog, UTF-8 command line (Windows), system locale, debug console, startup error dialog, executable self-check |
| `src/Localization.*`    | i18ncpp setup, locale detection/fallback, `{name}` substitution |
| `src/PathUtf8.h`        | `std::filesystem::path` → UTF-8 `std::string` (C++20 `char8_t`) |
| `src/IconData.h`        | Embedded 128 px PNG for the runtime window icon (generated) |
| `src/app.rc.in`         | Windows icon resource template (configured by CMake) |
| `src/Shader.*`, `src/GLLoader.cpp` | GL helpers |
| `langs/en.json`         | English source strings (the only committed locale) |
| `assets/fbx_preview.*`  | Generated `.ico` / `.icns` / `.png` application icons |
| `tools/*.py`            | String extraction, locale & CI checks, icon generator |
