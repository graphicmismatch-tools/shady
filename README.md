# Shady

[![build](https://github.com/graphicmismatch-tools/shady/actions/workflows/build.yml/badge.svg)](https://github.com/graphicmismatch-tools/shady/actions/workflows/build.yml)

Shady is a small desktop workbench for live-testing `.slang` shaders: compute writes an instance buffer,
vertex and fragment draw it, and an optional pass processes the image. Add your own parameters, textures and FBX, glTF or OBJ meshes, and keep it all in `.shady` projects. No geometry shaders, no node graph. Bridge plugins for Unity, Unreal and Godot
receive a shader with one click and set it up as an object to drag into a scene. AI tools can use it through MCP. Exports templates for Unity URP,
Unreal Engine and Godot 4.

C++20, CMake, SDL3 (`SDL_GPU`: Vulkan, D3D12, Metal), Dear ImGui. `slangc` runs as a subprocess.

## Download

Tagged versions are on the [releases page](https://github.com/graphicmismatch-tools/shady/releases);
every [build](https://github.com/graphicmismatch-tools/shady/actions/workflows/build.yml) also attaches
packages (GitHub sign-in needed). They include `slangc`, the engine plugins and the documentation: unpack and run `shady`.
`shady-engine-plugins.zip` has only the plugins, for installing them by hand.
The binaries are not signed, so on macOS run `xattr -dr com.apple.quarantine <folder>` first, and on
Windows choose *More info > Run anyway*.

## Build from source

```sh
./build.sh --run                                          # Linux, macOS
powershell -ExecutionPolicy Bypass -File build.ps1 -Run   # Windows
```

These install missing build tools (asking for sudo or using winget), download `slangc`, configure,
build and start the app. Use `--test` / `-Test` to run the smoke test instead, and `NO_INSTALL=1` /
`-NoInstall` to leave system packages alone. The rest of this section is the same thing by hand.

## 1. Get slangc

The quick way, on any OS, downloads a pinned, checksummed release into `tools/slang/` (and, on
Windows, the DXC libraries needed for D3D12):

```sh
cmake -P cmake/get_slangc.cmake
```

Or unpack a [release](https://github.com/shader-slang/slang/releases) yourself (developed against
v2026.24.2) so that `tools/slang/bin/slangc` exists. CMake looks
there first, then on `PATH`. To use another copy, configure with `-DSLANGC_EXECUTABLE=/path/to/slangc`,
or set the `SLANGC` environment variable when you run the app.

- **Linux**: take the `linux-x86_64` (or `aarch64`) archive.
- **macOS**: take the `macos-aarch64` (or `x86_64`) archive. If Gatekeeper blocks it, run
  `xattr -dr com.apple.quarantine tools/slang`.
- **Windows**: take the `windows-x86_64` archive. D3D12 also needs `dxcompiler.dll` and `dxil.dll`
  from a [DXC release](https://github.com/microsoft/DirectXShaderCompiler/releases) next to
  `slangc.exe`; without them the app uses Vulkan. Force either with
  `set SDL_GPU_DRIVER=vulkan` or `direct3d12`.

## 2. Build

Needs CMake 3.24+ and a C++20 compiler. The presets use Ninja.

```sh
cmake --preset linux        # or: windows, macos, macos-xcode
cmake --build --preset linux
./build/linux/shady [project.shady | shader.slang]
./build/linux/shady --render project.shady image.png   # no window; see --help
```

Without Ninja: `cmake -S . -B build && cmake --build build`.

- **Windows**: run from an "x64 Native Tools" prompt.
- **macOS**: install the Xcode command line tools (`macos-xcode` needs full Xcode).
- **Linux**: SDL is built from source and needs window-system headers. Debian/Ubuntu:

  ```sh
  sudo apt install build-essential ninja-build pkg-config libx11-dev libxext-dev libxrandr-dev \
    libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev \
    libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libdbus-1-dev
  ```

  If one is missing, SDL's configure error names the `-DSDL_...=OFF` flag that skips that feature.

### Offline builds

SDL3, Dear ImGui, ufbx and cgltf are pinned to exact commits in `CMakeLists.txt`. Either:

- **Use local source trees.** Nothing is downloaded:

  ```sh
  cmake -S . -B build -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    -DFETCHCONTENT_SOURCE_DIR_SDL3=/path/to/SDL -DFETCHCONTENT_SOURCE_DIR_IMGUI=/path/to/imgui \
    -DFETCHCONTENT_SOURCE_DIR_UFBX=/path/to/ufbx -DFETCHCONTENT_SOURCE_DIR_CGLTF=/path/to/cgltf
  ```

- **Reuse a download.** Configure once online with `-DFETCHCONTENT_BASE_DIR=$PWD/deps`, then
  configure any other build directory offline with the same flag plus
  `-DFETCHCONTENT_FULLY_DISCONNECTED=ON`.

## Editor

Syntax highlighting, code completion and parameter hints are built in. They come from `slangd`, the
language server shipped with Slang: it runs locally and uses no AI.

## Documentation

Press `F1` in the app. The help works offline and covers Shady itself plus the official Slang user
guide that comes with `slangc`. `Shift+F1` looks up the word under the text cursor. Shady's own pages
are also readable here:

- [Getting started](docs/1-getting-started.md)
- [Shader contract](docs/2-shader-contract.md)
- [Exporting](docs/3-exporting.md)
- [Slang quick reference](docs/4-slang-reference.md)
- [Recipes](docs/5-recipes.md)
- [Troubleshooting](docs/6-troubleshooting.md)
- [The .shady format](docs/7-shady-format.md)
- [AI tools (MCP)](docs/8-mcp.md)
- [Templates](docs/9-templates.md)

New to shaders? [Shaders from Scratch](book/README.md) is a textbook that starts at zero: 30 chapters of step by step
tutorials, from a red square to oceans, planets and ray marching.

## Test

`ctest --test-dir build/linux` compiles, renders, breaks a shader on purpose, and exports. It needs
slangc and a display; on a headless Linux machine use `xvfb-run` with a software Vulkan driver.

## Releasing

Push a tag such as `v1.0.0`. The pipeline builds and tests all three platforms and publishes a GitHub
release. It runs only for tags, so run the test above before you push one.

## License

MIT, see [LICENSE](LICENSE). Packages also contain SDL3 (zlib), Dear ImGui (MIT), ufbx (MIT), cgltf (MIT), Slang (Apache 2.0
with LLVM exception) and, on Windows, DXC; their licenses are included.
