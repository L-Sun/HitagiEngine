# Hitagi Engine Overall Abstraction Design

Hitagi separates reusable runtime facilities, reusable editing facilities, game runtime policy, and the application that combines them. The four roles are **Engine**, **Editor Framework**, **Game**, and **Game Editor**. The Editor Framework and game share engine abstractions and remain independent of each other; the game editor connects their capabilities for a particular game.

This separation lets a game use its own renderer, material contracts, and asset conversion rules while reusing the engine and editor framework. A runtime distribution needs engine, game, and the required cooked assets and external resource files. Authoring dependencies stay on the editor side.

## Dependency structure

The diagram arranges code responsibilities in layers. Game Editor integrates the two independent branches, Editor Framework and Game; both use Engine as their shared foundation. This is a build-dependency view, not asset data flow or runtime object ownership.

![Layered architecture: Game Editor integrates independent Editor Framework and Game branches above their shared Engine foundation.](../assets/architecture_dependencies.svg)

Equivalently:

```text
Engine <- Editor Framework <- Game Editor
Engine <- Game             <- Game Editor
```

The game editor can also use engine APIs directly. Engine has no dependency on editor or game, and game has no dependency on editor. Game-specific integration belongs at the top, where both sets of APIs are available.

| Role | Owns | Representative code |
| --- | --- | --- |
| engine | Runtime services, ECS, physics, graphics and rendering primitives, GUI, runtime resources and their loading contracts | [`hitagi/engine`](../../hitagi/engine/engine.cppm) and the modules it assembles |
| Editor Framework | USD import, material source metadata, material graph validation, and Cook APIs | [`hitagi/editor`](../../hitagi/editor/editor.cppm) |
| game | Gameplay, resource semantics and rendering policy | To be developed from game requirements |
| game editor | Game-specific asset conversion and tools | To be developed from game requirements |

## Current render architecture

The `gfx` module exports `gfx::GraphicsPlugin` and its `GraphicsContext` resource.
The `render` module exports `render::RenderPlugin` and the concrete
`render::pbr::PbrPlugin`, `render::toon::ToonPlugin`, and
`render::deferred::DeferredPlugin`. They live in interface partitions of their
owning modules, without separate public plugin modules. App depends on core and
ECS; gfx/render plugin code imports app. Engine provides the default combination
and does not re-export render or choose a rendering pipeline.

![Render plugins install pipeline resources into RenderApp; RenderContext owns shared execution and presentation.](../assets/render_architecture.svg)

Install RenderPlugin before the pipeline plugins. RenderPlugin creates a child
App with its own World, exposed by the main World's `render::RenderApp` resource.
Pipeline plugins install renderer resources there. GraphicsContext remains in
the parent World and outlives rendering. The composition root assembles explicit
`asset::ResourceLoadContext` references; gfx does not depend on asset.

```cpp
import engine;
import render;

hitagi::core::Runtime runtime;
hitagi::App app(runtime);
app.AddPlugin(hitagi::DefaultPlugins{.runtime = runtime});
auto& world = app.GetWorld();
auto& graphics = world.GetResource<hitagi::gfx::GraphicsContext>();
app.AddPlugin(hitagi::render::RenderPlugin{
    .device = *graphics.device, .queues = graphics.queues, .bindings = *graphics.bindings,
    .window = &world.GetResource<hitagi::platform::PlatformHost>(),
});
app.AddPlugin(hitagi::render::pbr::PbrPlugin{.resources = {
    .device = *graphics.device, .queues = graphics.queues,
    .bindings = *graphics.bindings, .shader_compiler = graphics.compiler,
}});
auto& render_world = world.GetResource<hitagi::render::RenderApp>().app.GetWorld();
auto& renderer = render_world.GetResource<hitagi::render::pbr::PbrRenderer>();
auto& rendering = render_world.GetResource<hitagi::render::RenderContext>();
rendering.SetFrame(renderer.Capture({})); // replace with camera, draw items and lights
app.Tick();
```

`RenderContext` owns the common RenderGraph, optional SwapChain, window target,
retained window builder and one-shot offscreen submissions. `SetFrame(builder)`
replaces the window composition; without a builder no window frame is rendered.
`Submit(builder, target)` queues one offscreen composition. Each render tick
consumes those submissions and then presents at most one window composition.
Window resize, minimization and final presentation are handled centrally.

A renderer's `Capture(frame)` copies views, draw items and lights into an owning
builder that borrows the renderer. It retains shared assets without deep-copying
mesh/material contents. Keep the renderer and its dependencies alive through
execution. Calls and shared-resource mutation remain host-serialized. Deferred
Capture also accepts a debug view. A failed composition discards the graph;
subsequent ticks can rebuild it. Shutdown drains GPU work and clears graph and
builder captures before renderer resources are destroyed.

All three renderers retain `Build(graph, request)` for explicit graph composition.
They own shading state and add passes; they have no window, frame queue or
ConfigureSchedule method. Execute the graph before building another frame with
the same renderer. PBR owns PBRForward, Toon owns ToonForward/ToonOutline, and
deferred owns its debug views and IDeferredRenderExtension. See the
[Toon contract](toon_renderer.md).

Main and render Worlds currently run sequentially on the calling thread. App's
optional extraction callback can transfer data before a child update; this is
not a parallel render pipeline or an automatic scene extractor. USDViewer queues
its composition in the main World, then RenderApp builds scene and GUI passes
into one graph and presents once. Its final publish task runs in the render
World after rendering. The viewer and its GUI state outlive these callbacks.
GUI remains opt-in; `gui::UiRenderer` contributes native C++23/Slang drawing passes to the same graph.
`UiContext` owns immediate controls and logical layout; `GlyphAtlasTextShaper`
rasterizes text at display DPI. See [GUI architecture](gui.md).

## Current authoring library

The interactive editor has been removed. The retained `editor` C++ module is an asset authoring library, built as `hitagi_editor`. It exports `UsdImportPlugin` to install a `SceneImportService` into a host App, alongside directly callable import, Cook and material compilation APIs. It has no editor executable, UI bundle, viewport, command stack or Play mode. See [authoring plugin ownership](dependency_injection.md#optional-authoring-plugins) for policy and document lifetimes.

```text
hitagi_editor -> engine + hitagi_interop_editor
asset_pipeline_tests -> hitagi_editor + test bridge
```

The engine build target contains the runtime render implementations. The Editor Framework's material graph compiler knows no shading model: it lowers a graph into a Slang material module and specializes an `asset::MaterialPassTemplate` supplied by a renderer, such as `render::pbr::PbrForwardPassTemplate()`. A host supplies `UsdImportPolicy::material_processor` (or the direct importer's callback) to convert source materials to its contracts, without adding game policy to the importer.

## Shared runtime objects and authoring metadata

Both branches use `asset::Scene`, `Mesh`, `Material` and `Texture`, plus scene entities with `CameraComponent`, `LightComponent` and `Transform`. Source import produces these assets and components directly, so authoring tools can render and manipulate them before cooking. Runtime cooked loading reconstructs the same types. Sharing the model means sharing APIs and semantics; loading a cooked file creates new objects rather than restoring process pointers or editor object identity.

Editor-specific provenance is attached outside the runtime material:

```cpp
struct EditorMaterial {
    std::shared_ptr<asset::Material> material;
    MaterialSourceInfo source_info;
};
```

`MaterialSourceInfo` records source paths, source shader identifiers, source parameters, and unsupported inputs or nodes. `EditorCookContext` associates that information with material objects. The runtime `Material` carries parameter values and `MaterialPass` descriptions. Its resource representation does not require the source document or editable graph.

A `MaterialPass` specifies a pass contract, pipeline, ordered typed bindings with mandatory defaults, and packed material data. Cook rejects missing or mistyped final parameters. Runtime warns and uses contract defaults without changing field layout. The game renderer selects a compatible pass; the asset layer manages its representation and resource loading. This keeps a game-specific shading model out of the generic asset type. See [Materials](../assets/material.md) for the binding contract and shared storage ABI details.

## Cooking and runtime loading

The authoring and runtime sides meet at two contracts: the shared resource model in memory, and the HTGC format used to deliver cooked resources.

```text
Source assets
    -> Generic editor importer + game editor material processing
    -> asset::Scene / Material / Mesh ...
    -> Editor Cook API
    -> HTGC bytes + referenced external files
    -> AssetService cooked loader
    -> asset::Scene / Material / Mesh ...
    -> Game renderer
```

The Editor Framework provides `CookEditorScene` and `CookEditorMaterial`, which return a `core::Buffer`. Writer and reader share the POD layout declarations in `asset:cooked_format`. The caller chooses output paths, persists the result, and arranges required external files. Texture pixels remain in referenced image files; shader descriptors can carry paths or source text. Source metadata and editable material graphs are not serialized into HTGC.

Callers assemble the required services, import source resources, invoke Cook APIs and write the returned buffer. There is currently no bundled cook executable or editable-scene save workflow. HTGC is a runtime delivery format, not a lossless authoring document format.

See [Cooked binary format](../assets/cooked_binary_format.md) for the file layout and reader/writer contract.

## Shader ABI and optional rendering policy

Engine owns bindless descriptors, handles, residency, and the raw-storage shader layout API. Each renderer owns its pass shaders: the PBR frame, instance, and draw records are mirrored by hand in `hitagi/engine/assets/shaders/render/pbr_forward.slang`, like the Toon and deferred shaders. Renderer initialization checks every shared record field and size/stride against Slang scalar-storage reflection; the same validators run in `unit_tests` for DXIL, SPIR-V and Metal shader targets. Deferred lighting validates its header prefix and light-array stride separately. Material shader fields are generated from the same typed defaults that govern runtime packing. A game chooses what a draw references, but does not manage descriptor indices.

Applications explicitly import `render` to select a built-in renderer or implement their own system. The built-ins own their frame/request/result types and rendering policy. Their source files are in `hitagi/engine/render/`, collected by the engine build target; the `engine` C++ module does not import or re-export `render`. This keeps App's assembly independent of specific renderer APIs without creating a circular target dependency.

The material graph compiler lives in `hitagi/editor/material_compiler.cppm` and depends only on engine; PBR lighting stays in the renderer's Slang shell. Generic USD import does not depend on PBR; game editor supplies the conversion adapter. The former material cache and hot-reload placeholder API are removed rather than presented as completed facilities.

## Service composition and resource lifetime

`core::Runtime` owns logging, memory, IOService and background jobs. `App` borrows
Runtime and installs optional plugins into its World. DefaultPlugins supplies
platform, input, graphics, assets, time and debug; GUI and physics are opt-in.
Plugins describe assembly; resources own persistent state and systems declare work.
A tool can use Runtime without a platform or App. Configuration persistence belongs
to the host. See [Dependency injection](dependency_injection.md) for dependency
boundaries, resource access and destruction order.

AssetService provides lookup, texture deduplication, and loading policy through weak-reference registries. Actual resource ownership follows `shared_ptr` relationships, such as Scene components holding Mesh objects and SubMesh objects holding Materials. GPU residency is controlled by `Resource::Load` and `Unload`, independently of whether the consumer is an editor preview or a running game. See [Resource lifecycle](../assets/resource_lifecycle.md) for asynchronous texture decode and unload coordination.

## Placing new functionality

Use the information a feature must understand to decide its home:

| A feature needs to understand | Place it in |
| --- | --- |
| Generic runtime resources, graphics operations, ECS, or scheduling | engine |
| Generic authoring operations, source import, editor interaction, or cooking mechanics | Editor Framework |
| A game's runtime behavior, shading semantics, or render-pass policy | game |
| Both editor APIs and game-specific rules, including source conversion and custom inspectors | game editor |

Keep editor-only dependencies out of runtime targets. Add a narrow extension point to a reusable layer when its caller must supply game policy, as with `MaterialProcessor`; let game editor provide the implementation. Reuse the shared resource model where its semantics fit, and retain authoring-only state at the editor boundary.
