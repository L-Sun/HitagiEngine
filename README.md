<div align="center">
    <h1> Hitagi Engine</h1>
    <div>
        <a href="https://github.com/L-Sun/HitagiEngine/actions/workflows/build.yaml">
            <img alt="Build Status (Windows and macOS)" src="https://img.shields.io/github/actions/workflow/status/L-Sun/HitagiEngine/build.yaml?style=flat-square">
        </a>
    </div>
    <hr>
</div>

Hitagi Engine is an experimental game engine written with C++23 modules and built with [XMake](https://xmake.io).

## Features

- **Core**: `core::Runtime` bootstraps logging, pmr memory pools, IO and [Taskflow](https://github.com/taskflow/taskflow) jobs; `App` assembles ECS Worlds through plugins with explicit dependency injection
- **Math**: a 3D math library with swizzle support and optional [ISPC](https://github.com/ispc/ispc) acceleration; matrices are row-major on both CPU and GPU
- **Graphics (gfx)**: a graphics API abstraction with DX12, Vulkan, Metal, and mock backends, bindless resources, and a render graph
- **Render**: PBR, Toon and deferred renderer plugins sharing a `RenderContext` in a child App/World for graph execution and presentation; GUI drawing, including atlas text, remains a separate composable utility
- **Asset**: runtime resources (textures, materials, meshes, cameras, lights, scenes) loaded from a cooked binary format, with GPU residency management in `AssetService`
- **ECS**: archetype-based entities, filters, and system scheduling
- **Physics**: integration of [Jolt Physics](https://github.com/jrouwe/JoltPhysics)
- **GUI and input**: native C++23 immediate controls, layout, text editing and Slang GPU rendering and engine HID input
- **Platform**: Win32 on Windows, SDL3 elsewhere
- **Asset authoring**: OpenUSD import, material source metadata, renderer-agnostic material graph compilation against renderer-supplied pass templates, and asset cooking

Platform status: Windows is the primary target. One CI workflow uses a matrix for Windows clang-cl, Windows MSVC and macOS 26 ARM64 clang release builds. It compiles test targets but does not run tests. Linux/Wayland code paths exist for Vulkan and SDL3 but are not regularly validated.

## Repository Layout

| Path | Contents |
| --- | --- |
| [hitagi/engine/](hitagi/engine) | Runtime modules (`core`, `app`, `math`, `gfx`, `render`, `asset`, `ecs`, `physics`, `gui`, `hid`, `platform`, ...), App/plugin composition, and runtime tests |
| [hitagi/editor/](hitagi/editor) | Editor Framework: USD import, material graphs, and asset cooking |
| [hitagi/interop/](hitagi/interop) | Module bridges for third-party dependencies (`interop.<library>`) |
| [hitagi/engine/render/](hitagi/engine/render) | PBR, Toon and deferred renderer resources/plugins; shared render execution and material pass templates |
| [hitagi/engine/assets/](hitagi/engine/assets) | Engine built-in shaders (`core/`, `render/`, `gui/`) and default UI fonts (`engine://`) |
| [examples/](examples) | Self-contained example apps (e.g. `usd-viewer`), each with its own `assets/` (`game://`) |
| [tests/fixtures/](tests/fixtures) | Unit/golden test scenes and image fixtures |
| [docs/](docs) | Architecture, asset, and development documentation |
| [tools/](tools) | Blender extension for static-mesh USD export, import, and validation |
| [xmake/](xmake) | Local package recipes, rules, and build scripts |

## Building

### Requirements (Windows)

1. [Visual Studio](https://visualstudio.microsoft.com/downloads/) (or the Build Tools) with:
    - The latest MSVC toolset and the C++ core features
    - C++ Clang tools for Windows, to build with clang-cl
    - The latest Windows SDK
2. [XMake](https://xmake.io/#/guide/installation)
3. [Vulkan SDK](https://vulkan.lunarg.com/sdk/home)
4. [ISPC](https://github.com/ispc/ispc/releases), available on `PATH` (optional; disable with `--ispc=n`)

Other third-party dependencies are downloaded and built during configuration/build, so keep a network connection available. OpenUSD belongs to the editor authoring target. The native GUI requires no separate script compiler or runtime.

### Configure and Build

For macOS 26 on Apple Silicon, install Homebrew LLVM (validated locally with 23.1.4), ISPC, CMake, Ninja, Rust and Bun, plus the full Vulkan SDK 1.4.363.0. Source the SDK's `setup-env.sh` before configuring; the build needs its Slang and SPIRV-Cross libraries in addition to Vulkan headers and the loader. Use the project's `L-Sun/xmake` `hitagi-engine` branch, as in CI.

```sh
llvm_root="$(brew --prefix llvm)"
xmake f -y -p macosx -a arm64 -m release --toolchain=clang \
  --cc="$llvm_root/bin/clang" --cxx="$llvm_root/bin/clang++" \
  --ispc=y --profile=n --benchmarks=n
xmake build -j 3
```

Use the native `clang` toolchain, preserving its default deployment target; XMake's `llvm` toolchain injects different Xcode target flags. The build workflow installs prerequisites, caches packages by compiler/Rust/SDK versions and package recipes, builds libraries/tests/examples without running tests. It runs for pushes and pull requests to `dev` and can be dispatched manually. These steps require the macOS platform implementation and package recipes to be present in the checked-out revision.

On Windows:

```powershell
git clone https://github.com/L-Sun/HitagiEngine
cd HitagiEngine

# Use -m release for an optimized build; --toolchain=msvc is also supported.
xmake f -m debug --toolchain=clang-cl
xmake build -j 1
```

The repository provides engine libraries, built-in renderers, asset authoring tools and tests. The interactive editor has been removed; the `editor` C++ module / `hitagi_editor` library retains USD import, cook, and material graphs with a shading-model-agnostic compiler. Engine GUI support remains available.

The default build includes enabled libraries and tests. Benchmark targets join it with `--benchmarks=y`.

CI imports platform settings from `.github/configs/windows-clang.conf`, `windows-msvc.conf`, or `macos-arm64.conf`, then runs `xmake` with its default verbosity and parallelism. For example: `xmake f -y --import=.github/configs/macos-arm64.conf`. Put Homebrew LLVM on `PATH` before using the macOS configuration.

| Option | Default | Description |
| --- | --- | --- |
| `--profile=y` | `n` | Enable [Tracy](https://github.com/wolfpld/tracy) profiling |
| `--benchmarks=y` | `n` | Enable the `memory_benchmark` and `ecs_benchmark` targets |
| `--ispc=n` | `y` | Disable ISPC acceleration in the math library |

### Testing

```powershell
xmake build unit_tests
xmake r unit_tests --gtest_list_tests
xmake r unit_tests --gtest_filter="SuiteName.*"
xmake r unit_tests --jobs=8  # run in parallel shards; add --verbose to enable engine logs

xmake build asset_pipeline_tests
xmake r asset_pipeline_tests
```

## Documentation

- [Overall abstraction design](docs/architecture/overview.md): Engine, Editor Framework, Game, and Game Editor responsibilities and integration
- [Dependency injection](docs/architecture/dependency_injection.md)
- [GUI architecture](docs/architecture/gui.md): native controls, DPI-aware atlas text and GPU rendering
- [Asset module](docs/assets/README.md): resource lifecycle, materials, and the cooked binary format
- [Interop boundaries](docs/development/interop.md)
- [Debugging on Windows](docs/development/debugging.md)
- [AGENT.md](AGENT.md): contribution conventions, architecture boundaries, and validation guidance

## License

See [LICENSE](LICENSE).
