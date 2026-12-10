# Native GPU GUI

The `gui` module exports nine partitions: primitive, ui_types, glyph_atlas, freetype_font,
layout, motion, text_edit, ui_context and gpu_renderer. Controls, layout, input
and animation are C++23; `hitagi/engine/assets/shaders/gui/ui.slang` shades instanced GPU primitives.

The host advances `hid::InputState` once, calls `UiContext::BeginFrame`, declares
controls and consumes their results, then calls `EndFrame`. Hit testing uses the
previous completed layout; actions take effect during the current declaration.
Stable IDs preserve focus, editing, scrolling and motion. Removed controls lose
interaction state. `InputRouter` ownership changes cancel pointer captures and
hold keyboard/pointer input until release. Text sessions protect the ending frame
and do not drain another input owner's events.

Layout and `Controls()` rectangles use logical pixels. Desktop DPI converts them
uniformly to display pixels at emission. `ITextShaper::MeasureText` and
`LineHeight` receive logical font sizes; `EmitText` receives display coordinates,
clip bounds and DPI-scaled font size. `GlyphAtlasTextShaper` forwards these to
`GlyphAtlas`, which rasterizes at that size rather than enlarging a low resolution
glyph. The built-in compact font covers ASCII and common UI symbols; other Unicode
codepoints use a replacement glyph. Applications can supply `IFontRasterizer` for
broader font coverage. `FreeTypeFontRasterizer` accepts owning `core::Buffer`
snapshots in priority order; each face retains its bytes and is destroyed before
its library. Unsupported characters fall back to the built-in face. FreeType is
statically linked through `interop.freetype`. USD Viewer loads SC, JP and Hasklig
through `IOService`; absent or invalid font assets preserve built-in rendering.
Pair kerning is applied consistently during measurement and emission.

`UiContext` supplies the frame DPI with `ITextShaper::SetDpiScale` before layout.
The atlas shaper measures hinted native-size glyphs and converts their extents
back to logical pixels, so fractional DPI does not clip the final characters.
Glyph bitmap coverage is sampled with its transparent atlas padding; it does not
receive a second shape-edge antialiasing mask. The atlas has fixed extent and throws when full; existing
UVs never move.

`UiRenderer::UiPass` copies draw records, snapshots atlas pixels when the version
changes, imports textures and contributes a pass to the host's RenderGraph.
Coordinates are already display pixels and are not multiplied by DPI again.
The application owns scene rendering, execution and presentation. Frame-local
texture handles must come from that same graph and must be refreshed every frame.

USD Viewer declares its layout in `PrepareFrame`, then updates the scene. Its
render builder creates a scene target at the resolved viewport extent, fills the
viewport's texture slot in a copy of the draw data, and composes scene and UI in
one graph. `Snapshot()` remains a test inspection format; UI actions directly
update native viewer state. Deterministic mode uses fixed motion/animation steps,
and the E2E driver compares every state string and encoded PNG byte on replay.
