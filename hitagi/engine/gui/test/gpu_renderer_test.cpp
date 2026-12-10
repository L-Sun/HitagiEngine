#include "test_macros.hpp"
import interop.gtest;
import std;
import core;
import gfx;
import gui;
import math;
import utils;

using namespace hitagi;

class UiShaderLayoutTest : public ::testing::TestWithParam<gfx::ShaderTarget> {};
INSTANTIATE_TEST_SUITE_P(Targets, UiShaderLayoutTest,
                         ::testing::Values(gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal));

TEST_P(UiShaderLayoutTest, ReflectValidateAndCompileBothEntries) {
    gfx::ShaderCompiler compiler("UI ABI");
    const auto          program = compiler.LoadProgram({.modules = {{.name = "ui", .path = "engine://shaders/gui/ui.slang"}}}, GetParam());
    EXPECT_NO_THROW(gui::ValidateUiShaderLayouts(*program));
    EXPECT_EQ(program->ReflectStorageStruct("UiPrimitive").stride, 192u);
    EXPECT_EQ(program->ReflectStorageStruct("GpuUiPrimitive").stride, 240u);
    EXPECT_NO_THROW(program->Compile("VSMain", gfx::ShaderType::Vertex));
    EXPECT_NO_THROW(program->Compile("PSMain", gfx::ShaderType::Pixel));
    const auto       layout = program->ReflectStorageStruct("UiFrameConstant");
    const std::array wrong{gfx::ShaderField{.name = "display", .offset = 4, .size = 16}};
    EXPECT_THROW(layout.Validate(wrong, 16), std::invalid_argument);
}

TEST(GlyphAtlasTest, Utf8MeasurementNewlinesTabsAndInvalidSequences) {
    gui::GlyphAtlas atlas(64, 64);
    const auto      version = atlas.Version();
    EXPECT_FLOAT_EQ(atlas.MeasureText("ABC", 16).x, 36);
    EXPECT_FLOAT_EQ(atlas.MeasureText("A\nBC", 16).x, 24);
    EXPECT_FLOAT_EQ(atlas.MeasureText("A\r\nBC", 16).y, atlas.LineHeight(16) * 2);
    EXPECT_FLOAT_EQ(atlas.MeasureText("\tA", 16).x, 60);
    EXPECT_FLOAT_EQ(atlas.MeasureText("\xE2\x96\xBE\xE2\x9C\x93", 16).x, 24);
    EXPECT_FLOAT_EQ(atlas.MeasureText("\xF0\x9F\x98\x80", 16).x, 12);  // unsupported scalar, one fallback glyph
    EXPECT_FLOAT_EQ(atlas.MeasureText("\xC0\xAF", 16).x, 24);          // invalid overlong sequence
    EXPECT_FLOAT_EQ(atlas.MeasureText("\xED\xA0\x80", 16).x, 36);      // invalid surrogate
    EXPECT_FLOAT_EQ(atlas.MeasureText("", 16).y, 0);
    EXPECT_EQ(atlas.Version(), version);
    EXPECT_EQ(atlas.GlyphCount(), 0u);
    EXPECT_THROW(atlas.MeasureText("a", 0), std::invalid_argument);
    EXPECT_THROW(atlas.LineHeight(std::numeric_limits<float>::infinity()), std::invalid_argument);
}

TEST(GlyphAtlasTest, ShelfPackingPaddingCacheAndFullAtlas) {
    gui::GlyphAtlas                   atlas(24, 30);
    std::pmr::vector<gui::GlyphEntry> entries;
    for (char32_t cp : U"ABCDEF") {
        if (!cp) continue;
        entries.push_back(atlas.GetGlyph(cp, 8));
    }
    EXPECT_GT(entries.back().y, entries.front().y);
    const auto  version = atlas.Version();
    const auto* entry   = &atlas.GetGlyph(U'A', 8);
    EXPECT_EQ(entry, &atlas.GetGlyph(U'A', 8));
    EXPECT_EQ(atlas.Version(), version);
    atlas.MarkClean(version);
    EXPECT_FALSE(atlas.Dirty());
    const auto pixels = atlas.Pixels();
    for (const auto& glyph : entries) {
        EXPECT_EQ(pixels[(glyph.y - 1) * atlas.Width() + glyph.x], std::byte{0});
        EXPECT_EQ(pixels[glyph.y * atlas.Width() + glyph.x - 1], std::byte{0});
        for (const auto& other : entries) {
            if (glyph.x == other.x && glyph.y == other.y) continue;
            EXPECT_TRUE(glyph.x + glyph.width < other.x || other.x + other.width < glyph.x ||
                        glyph.y + glyph.height < other.y || other.y + other.height < glyph.y);
        }
    }
    EXPECT_THROW(atlas.GetGlyph(U'Z', 40), std::length_error);
    EXPECT_EQ(atlas.Version(), version);
    EXPECT_NO_THROW(atlas.GetGlyph(U'G', 8));
    EXPECT_TRUE(atlas.Dirty());
    // Fill remaining shelf capacity, then preserve existing cache on failure.
    for (char32_t cp = U'H'; cp <= U'I'; ++cp) atlas.GetGlyph(cp, 8);
    EXPECT_THROW(atlas.GetGlyph(U'J', 8), std::length_error);
    EXPECT_EQ(&atlas.GetGlyph(U'A', 8), entry);
}

TEST(GlyphAtlasTest, PrintableAsciiIconsAndFractionalCoverage) {
    gui::GlyphAtlas atlas(512, 512);
    for (char32_t cp = 32; cp <= 126; ++cp) EXPECT_NO_THROW(atlas.GetGlyph(cp, 17.5f));
    for (char32_t cp : {U'\u25BE', U'\u25B8', U'\u2713', U'\u00D7', U'\u25B6', U'\u23F8', U'\u2212'})
        EXPECT_GT(atlas.GetGlyph(cp, 17.5f).width, 0u);
    EXPECT_EQ(atlas.GlyphCount(), 102u);
    EXPECT_TRUE(std::ranges::any_of(atlas.Pixels(), [](std::byte x) { return x != std::byte{0} && x != std::byte{255}; }));
    EXPECT_GT(atlas.GetGlyph(U'A', 32).width, atlas.GetGlyph(U'A', 16).width);
}

TEST(GlyphAtlasTest, EmitTextPreservesClipUvAndReusesAtlas) {
    gui::GlyphAtlas atlas(128, 128);
    gui::UiDrawData data;
    atlas.EmitText(data, "A A\n\xE2\x9C\x93", {10, 20}, 16, math::Color::Cyan(), {2, 3, 90, 80}, {4, 5, 6, 7});
    ASSERT_EQ(data.primitives.size(), 3u);
    EXPECT_EQ(data.primitives[0].kind, static_cast<unsigned>(gui::UiPrimitiveKind::Glyph));
    EXPECT_EQ(data.primitives[0].texture_index, 1u);
    EXPECT_FLOAT_EQ(data.primitives[0].bounds.x, 10);
    EXPECT_FLOAT_EQ(data.primitives[0].bounds.y, 20);
    EXPECT_FLOAT_EQ(data.primitives[1].bounds.x, 34);
    EXPECT_FLOAT_EQ(data.primitives[2].bounds.y, 20 + atlas.LineHeight(16));
    EXPECT_FLOAT_EQ(data.primitives[0].clip_rect.z, 90);
    EXPECT_FLOAT_EQ(data.primitives[0].clip_radius.w, 7);
    EXPECT_FLOAT_EQ(data.primitives[0].fill_color.y, 1);
    EXPECT_FLOAT_EQ(data.primitives[0].uv_rect.x, data.primitives[1].uv_rect.x);
    const auto version = atlas.Version();
    data.Clear();
    atlas.EmitText(data, "AA", {}, 16, math::Color::White());
    EXPECT_EQ(atlas.Version(), version);
    EXPECT_EQ(data.primitives.size(), 2u);
}

TEST(FreeTypeFontTest, OwnsMemoryFallbackChainAndMeasuresLatinAndCjk) {
    auto                       font = std::make_shared<gui::FreeTypeFontRasterizer>();
    gui::BuiltinFontRasterizer builtin;
    EXPECT_FALSE(font->AddFont({}));
    EXPECT_FALSE(font->AddFont(core::Buffer(16)));
    EXPECT_FLOAT_EQ(font->Advance(U'A', 18), builtin.Advance(U'A', 18));
    {
        core::IOService files;
        // The primary Latin-only face must fall back to SC for Chinese.
        ASSERT_TRUE(font->AddFont(files.SyncOpenAndReadBinary("engine://fonts/Hasklig-Regular.otf")));
        ASSERT_TRUE(font->AddFont(files.SyncOpenAndReadBinary("engine://fonts/NotoSansSC-Regular.otf")));
        ASSERT_TRUE(font->AddFont(files.SyncOpenAndReadBinary("engine://fonts/NotoSansJP-Regular.otf")));
    }  // IO snapshots/cache have been destroyed; faces must still own their bytes.
    gui::GlyphAtlas atlas(512, 512, font);
    const auto      metrics = font->Metrics(18);
    EXPECT_GT(metrics.ascent, 0);
    EXPECT_GT(metrics.descent, 0);
    EXPECT_GE(metrics.line_gap, 0);
    const auto latin    = atlas.MeasureText("USD Viewer", 18);
    const auto combined = atlas.MeasureText("USD Viewer 场景", 18);
    EXPECT_GT(combined.x, latin.x + 30);
    EXPECT_FLOAT_EQ(combined.y, atlas.LineHeight(18));
    for (auto cp : {U'A', U'g', U'场', U'景'}) {
        const auto bitmap = font->Rasterize(cp, 18);
        EXPECT_GT(bitmap.width, 0u);
        EXPECT_GT(bitmap.height, 0u);
        EXPECT_LT(bitmap.bearing.y, 0);
        EXPECT_FLOAT_EQ(bitmap.advance, font->Advance(cp, 18));
        EXPECT_TRUE(std::ranges::any_of(bitmap.pixels.Span<std::uint8_t>(), [](auto x) { return x > 0 && x < 255; }));
    }
    // Unsupported scalar uses the existing zero-asset fallback rather than .notdef.
    const auto missing  = font->Rasterize(U'\U0010FFFF', 18);
    const auto fallback = builtin.Rasterize(U'\U0010FFFF', 18);
    EXPECT_EQ(missing.width, fallback.width);
    EXPECT_TRUE(std::ranges::equal(missing.pixels.Span<std::byte>(), fallback.pixels.Span<std::byte>()));
    EXPECT_EQ(font->Rasterize(U' ', 18).width, 0u);
    EXPECT_THROW(font->Metrics(0), std::invalid_argument);
    EXPECT_THROW(font->Rasterize(U'A', std::numeric_limits<float>::infinity()), std::invalid_argument);
    // Both measurement and emission apply the same pair adjustments.
    gui::UiDrawData data;
    atlas.EmitText(data, "AV", {0, 0}, 18, math::Color::White());
    ASSERT_EQ(data.primitives.size(), 2u);
    const auto& v = atlas.GetGlyph(U'V', 18);
    EXPECT_FLOAT_EQ(data.primitives.back().bounds.x - v.bearing.x + v.advance, atlas.MeasureText("AV", 18).x);
}

class UiGpuRenderTest : public ::testing::TestWithParam<gfx::Device::Type> {
protected:
    std::unique_ptr<gfx::Device>        device = gfx::create_device(GetParam());
    gfx::CommandQueues                  queues{*device};
    std::unique_ptr<gfx::BindlessUtils> bindings = gfx::BindlessUtils::Create(*device);
    gfx::ShaderCompiler                 compiler{"UI GPU test"};
    gui::UiRenderer                     renderer{*device, *bindings, compiler};
    gfx::Format                         format = gfx::Format::R8G8B8A8_UNORM;
    core::Buffer                        pixels;

    void Render(gui::UiDrawData& data, const gui::GlyphAtlas* atlas = nullptr, bool scene = false) {
        rg::RenderGraph        graph{*device, queues, *bindings};
        const gfx::TextureDesc desc{
            .name        = "ui-readback",
            .width       = 128,
            .height      = 128,
            .format      = format,
            .clear_value = math::Color::Black(),
            .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::CopySrc | gfx::TextureUsageFlags::CopyDst,
        };
        auto output = gfx::Texture::Create(*device, queues, *bindings, desc);
        if (scene) {
            const auto            texture = graph.Create(gfx::TextureDesc{
                .width       = 8,
                .height      = 8,
                .format      = gfx::Format::R8G8B8A8_UNORM,
                .clear_value = math::Color::Green(),
                .usages      = gfx::TextureUsageFlags::RenderTarget | gfx::TextureUsageFlags::SRV,
            });
            rg::RenderPassBuilder scene_pass(graph);
            scene_pass.SetName("UiTestScene");
            scene_pass.SetRenderTarget(texture, true);
            scene_pass.SetExecutor([](const rg::RenderGraph&, const rg::RenderPassNode&) {});
            scene_pass.Finish();
            data.texture_slots.push_back({.type = gui::UiTextureSlot::Type::RenderGraph, .rg_texture = texture});
        }
        const auto target = graph.Create(desc);
        renderer.UiPass(graph, target, data, atlas, true);
        // CPU draw data is a snapshot: clear it before graph execution.
        data.Clear();
        graph.QueueTextureExtraction(target, output);
        ASSERT_TRUE(graph.Compile());
        graph.Execute();
        graph.WaitIdle();
        pixels = gfx::readback_texture(*device, queues, *bindings, *output);
        graph.ClearImportedResources();
    }
    auto Pixel(unsigned x, unsigned y, unsigned channel) const -> unsigned {
        if (format == gfx::Format::B8G8R8A8_UNORM && channel < 3) channel = 2 - channel;
        return std::to_integer<unsigned>(pixels.GetData()[(y * 128 + x) * 4 + channel]);
    }
};
#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, UiGpuRenderTest, ::testing::Values(gfx::Device::Type::DX12, gfx::Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, UiGpuRenderTest, ::testing::Values(gfx::Device::Type::Vulkan));
#endif

TEST_P(UiGpuRenderTest, FreeTypeLatinAndChineseCoverageMatchesGpuReadback) {
    core::IOService files;
    auto            font = std::make_shared<gui::FreeTypeFontRasterizer>();
    ASSERT_TRUE(font->AddFont(files.SyncOpenAndReadBinary("engine://fonts/NotoSansSC-Regular.otf")));
    gui::GlyphAtlas atlas(256, 256, font);
    gui::UiDrawData data{.display_size = {128, 128}};
    atlas.EmitText(data, "USD Viewer\n场景", {4, 4}, 18, math::Color::White());
    const auto primitives = data.primitives;
    Render(data, &atlas);
    unsigned opaque = 0, antialiased = 0;
    // Each texel at 1:1 placement must survive upload, sampling and blending.
    for (const auto& glyph : primitives) {
        const auto ax = unsigned(std::round(glyph.uv_rect.x * atlas.Width()));
        const auto ay = unsigned(std::round(glyph.uv_rect.y * atlas.Height()));
        for (unsigned y = 0; y < unsigned(glyph.bounds.w); ++y)
            for (unsigned x = 0; x < unsigned(glyph.bounds.z); ++x) {
                const auto expected = std::to_integer<unsigned>(atlas.Pixels()[(ay + y) * atlas.Width() + ax + x]);
                const auto actual   = Pixel(unsigned(glyph.bounds.x) + x, unsigned(glyph.bounds.y) + y, 0);
                EXPECT_NEAR(actual, expected, 2);
                opaque += actual > 240;
                antialiased += actual > 10 && actual < 230;
            }
    }
    EXPECT_GT(opaque, 20u);
    EXPECT_GT(antialiased, 50u);
    EXPECT_EQ(Pixel(0, 0, 0), 0u);
}

TEST_P(UiGpuRenderTest, RoundedBorderShadowGradientAndRoundedClip) {
    gui::UiDrawData data{.display_size = {128, 128}};
    data.primitives.push_back({.bounds = {16, 16, 40, 40}, .corner_radius = {12, 12, 12, 12}, .fill_color = {1, 0, 0, 1}, .border_color = {0, 1, 0, 1}, .shadow_color = {0, 0, 1, 1}, .style_params = {3, 6, 8, 0}});
    data.primitives.push_back({.bounds = {72, 8, 48, 56}, .clip_rect = {80, 16, 112, 48}, .clip_radius = {8, 8, 8, 8}, .fill_color = {1, 1, 1, 1}});
    data.primitives.push_back({.bounds = {16, 80, 40, 32}, .fill_color = {1, 0, 0, 1}, .fill_color_end = {0, 0, 1, 1}, .extra_params = {0, 1, 0.5f, 0}});
    Render(data);
    ASSERT_FALSE(pixels.Empty());
    EXPECT_EQ(Pixel(16, 16, 0), 0u);
    EXPECT_EQ(Pixel(16, 16, 1), 0u);
    EXPECT_EQ(Pixel(36, 36, 0), 255u);
    EXPECT_EQ(Pixel(17, 36, 1), 255u);
    EXPECT_GT(Pixel(61, 36, 2), Pixel(65, 36, 2));
    EXPECT_GT(Pixel(65, 36, 2), 0u);
    EXPECT_LT(Pixel(61, 36, 2), 255u);
    EXPECT_EQ(Pixel(71, 36, 2), 0u);
    EXPECT_EQ(Pixel(80, 16, 0), 0u);
    EXPECT_EQ(Pixel(96, 32, 0), 255u);
    EXPECT_EQ(Pixel(114, 32, 0), 0u);
    EXPECT_GT(Pixel(32, 82, 0), Pixel(32, 108, 0));
    EXPECT_LT(Pixel(32, 82, 2), Pixel(32, 108, 2));
    EXPECT_NEAR(Pixel(32, 96, 0) + Pixel(32, 96, 2), 128u, 2);
}

TEST_P(UiGpuRenderTest, SkewAndSignedRadialSweeps) {
    gui::UiDrawData data{.display_size = {128, 128}};
    data.primitives.push_back({.bounds = {24, 16, 24, 32}, .fill_color = {1, 0, 0, 1}, .extra_params = {0.5f, 0, 1, 0}});
    data.primitives.push_back({.bounds = {64, 8, 48, 48}, .fill_color = {0, 1, 0, 1}, .extra_params = {0, std::numbers::pi_v<float> / 2, 0, 0}, .kind = 4});
    data.primitives.push_back({.bounds = {64, 72, 48, 48}, .fill_color = {0, 0, 1, 1}, .extra_params = {0, -std::numbers::pi_v<float>, 0.4f, 0}, .kind = 4});
    Render(data);
    EXPECT_EQ(Pixel(20, 19, 0), 255u);  // outside unskewed bounds, inside shear
    EXPECT_EQ(Pixel(47, 19, 0), 0u);
    EXPECT_EQ(Pixel(50, 44, 0), 255u);
    EXPECT_EQ(Pixel(25, 44, 0), 0u);
    EXPECT_EQ(Pixel(100, 44, 1), 255u);
    EXPECT_EQ(Pixel(76, 44, 1), 0u);
    EXPECT_EQ(Pixel(100, 20, 1), 0u);
    EXPECT_EQ(Pixel(76, 20, 1), 0u);
    EXPECT_EQ(Pixel(100, 84, 2), 255u);
    EXPECT_EQ(Pixel(76, 84, 2), 255u);
    EXPECT_EQ(Pixel(100, 108, 2), 0u);
    EXPECT_EQ(Pixel(88, 96, 2), 0u);  // ring hole
}

TEST_P(UiGpuRenderTest, GlyphResourcesNineSliceSceneAndFormatSwitchInOneBatch) {
    gui::GlyphAtlas atlas(128, 128);
    for (unsigned frame = 0; frame < 3; ++frame) {
        format = frame == 1 ? gfx::Format::B8G8R8A8_UNORM : gfx::Format::R8G8B8A8_UNORM;
        gui::UiDrawData data{.display_size = {128, 128}};
        auto            image = std::make_shared<gui::UiTextureData>();
        image->id             = 7;
        image->width = image->height = 3;
        image->linear                = false;
        image->pixels                = core::Buffer(36);
        for (unsigned i = 0; i < 9; ++i) image->pixels.Span<math::R8G8B8A8Unorm>()[i] = {255, 0, 0, 255};
        image->pixels.Span<math::R8G8B8A8Unorm>()[4] = frame ? math::R8G8B8A8Unorm{0, 0, 255, 255} : math::R8G8B8A8Unorm{255, 255, 255, 255};
        data.textures.push_back(image);
        data.texture_slots.push_back({.resource_id = image->id});
        data.primitives.push_back({.bounds = {4, 4, 28, 28}, .fill_color = {1, 0, 0, 1}});
        atlas.EmitText(data, frame ? "AB" : "A", {40, 4}, 16, math::Color::Cyan());
        data.primitives.push_back({.bounds = {4, 40, 24, 24}, .fill_color = {1, 1, 1, 1}, .uv_rect = {0, 0, 1, 1}, .kind = 2, .texture_index = 2});
        data.primitives.push_back({.bounds = {40, 40, 24, 24}, .fill_color = {1, 1, 1, 1}, .uv_rect = {0, 0, 1, 1}, .extra_params = {1, 1, 1, 1}, .kind = 3, .texture_index = 2});
        data.primitives.push_back({.bounds = {76, 40, 24, 24}, .corner_radius = {6, 6, 6, 6}, .fill_color = {1, 1, 1, 1}, .uv_rect = {0, 0, 1, 1}, .kind = 2, .texture_index = 3});
        data.primitives.push_back({.bounds = {76, 76, 24, 24}, .fill_color = {0, 0, 1, 1}, .extra_params = {0, std::numbers::pi_v<float> * 2, 0, 0}, .kind = 4});
        Render(data, &atlas, true);
        EXPECT_EQ(Pixel(16, 16, 0), 255u);
        EXPECT_EQ(Pixel(44, 4, 0), 0u);
        EXPECT_EQ(Pixel(44, 4, 1), 255u);
        EXPECT_EQ(Pixel(44, 4, 2), 255u);
        EXPECT_EQ(Pixel(40, 4, 1), 0u);  // A's empty top-left pixel
        EXPECT_EQ(Pixel(16, 52, 2), 255u);
        EXPECT_EQ(Pixel(16, 52, 0), frame ? 0u : 255u);
        EXPECT_EQ(Pixel(40, 52, 0), 255u);  // one-pixel nine-slice border
        EXPECT_EQ(Pixel(42, 52, 2), 255u);  // stretched center starts after margin
        EXPECT_EQ(Pixel(52, 52, 0), frame ? 0u : 255u);
        EXPECT_EQ(Pixel(88, 52, 1), 255u);  // graph-produced scene texture
        EXPECT_EQ(Pixel(76, 40, 1), 0u);    // rounded image corner
        EXPECT_EQ(Pixel(88, 88, 2), 255u);
    }
}

TEST_P(UiGpuRenderTest, OneDimensionalImageSamplingAndDisplayOrigin) {
    gui::UiDrawData data{.display_pos = {10, 20}, .display_size = {128, 128}, .dpi_scale = 2};
    auto            image                        = std::make_shared<gui::UiTextureData>();
    image->id                                    = 3;
    image->width                                 = 2;
    image->height                                = 1;
    image->pixels                                = core::Buffer(8);
    image->pixels.Span<math::R8G8B8A8Unorm>()[0] = {255, 0, 0, 255};
    image->pixels.Span<math::R8G8B8A8Unorm>()[1] = {0, 0, 255, 255};
    data.textures.push_back(image);
    data.texture_slots.push_back({.resource_id = 3});
    data.primitives.push_back({.bounds = {10, 20, 64, 32}, .fill_color = {1, 1, 1, 1}, .uv_rect = {0, 0, 1, 1}, .kind = 2, .texture_index = 2});
    data.primitives.push_back({.bounds = {10, 60, 64, 32}, .fill_color = {1, 1, 1, 1}, .uv_rect = {0, 0, 1, 1}, .kind = 2, .texture_index = 2, .sampler_nearest = 1});
    Render(data);
    EXPECT_EQ(Pixel(8, 8, 0), 255u);
    EXPECT_EQ(Pixel(56, 8, 2), 255u);
    EXPECT_NEAR(Pixel(31, 8, 0), 131u, 2);
    EXPECT_EQ(Pixel(31, 48, 0), 255u);
    EXPECT_EQ(Pixel(32, 48, 2), 255u);
}
