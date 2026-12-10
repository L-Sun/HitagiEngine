#include "interop/gtest_macros.hpp"
import std;
import interop.gtest;
import engine;
import editor;

using namespace hitagi;
using namespace hitagi::asset;
using namespace hitagi::math;

namespace cooked_extension_test {

// Example domain extension POD (e.g. a rig constraint referencing two scene nodes).
struct AimConstraintPod {
    std::uint32_t source_node = kCookedInvalidIndex;
    std::uint32_t up_node     = kCookedInvalidIndex;
    float         weight      = 1.0f;
    std::uint32_t _padding    = 0;
};
static_assert(std::is_trivially_copyable_v<AimConstraintPod>);
static_assert(sizeof(AimConstraintPod) == 16);

// Example runtime ECS component hydrated by the extension codec.
struct AimConstraintComponent {
    ecs::Entity source;
    ecs::Entity up;
    float       weight = 1.0f;
};

template <typename T>
auto ToBytes(const T& value) -> std::vector<std::byte> {
    std::vector<std::byte> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

template <typename T>
auto Read(const core::Buffer& bytes, std::uint64_t offset) -> T {
    T value{};
    std::memcpy(&value, bytes.GetData() + offset, sizeof(T));
    return value;
}

template <typename T>
void Write(core::Buffer& bytes, std::uint64_t offset, const T& value) {
    std::memcpy(bytes.GetData() + offset, &value, sizeof(T));
}

auto FindByName(ecs::World& world, std::string_view name) -> ecs::Entity {
    for (auto entity : world.GetEntityManager().GetEntities()) {
        if (entity.Has<MetaInfo>() && entity.Get<MetaInfo>().name == name) return entity;
    }
    throw std::runtime_error(std::format("Missing entity '{}'", name));
}

auto MakeRigScene() -> std::shared_ptr<Scene> {
    auto  scene = std::make_shared<Scene>("rig_ext_scene");
    auto& em    = scene->GetWorld().GetEntityManager();
    auto  root  = em.Create(Transform{}, RelationShip{}, MetaInfo("root"));
    auto  src   = em.Create(Transform(vec3f(1.0f, 0.0f, 0.0f)), RelationShip(root), MetaInfo("source_bone"));
    auto  up    = em.Create(Transform(vec3f(0.0f, 1.0f, 0.0f)), RelationShip(root), MetaInfo("up_bone"));
    auto  tgt   = em.Create(Transform(vec3f(0.0f, 0.0f, 1.0f)), RelationShip(root), MetaInfo("target_bone"));
    tgt.Emplace<AimConstraintComponent>(AimConstraintComponent{.source = src, .up = up, .weight = 0.75f});
    return scene;
}

auto MakeAimConstraintCooker(std::uint32_t version = 1, std::uint32_t flags = kCookedExtensionRequired,
                             std::vector<std::filesystem::path> ext_refs = {}) -> EditorSceneExtensionCooker {
    return [version, flags, ext_refs = std::move(ext_refs)](
               const Scene& scene, const CookedSceneIndexMap& map, std::vector<CookedExtensionInput>& out) {
        for (auto entity : scene.GetWorld().GetEntityManager().GetEntities()) {
            if (!entity.Has<AimConstraintComponent>()) continue;
            const auto&            comp = entity.Get<AimConstraintComponent>();
            const AimConstraintPod pod{
                .source_node = map.NodeIndex(comp.source),
                .up_node     = map.NodeIndex(comp.up),
                .weight      = comp.weight,
            };
            out.push_back({
                .type_id       = "hitagi.test.aim_constraint",
                .version       = version,
                .flags         = flags,
                .target_kind   = ExtensionTargetKind::Node,
                .target_index  = map.NodeIndex(entity),
                .external_refs = ext_refs,
                .payload       = ToBytes(pod),
            });
        }
    };
}

auto MakeAimConstraintCodec(std::uint32_t expected_version = 1) -> CookedExtensionCodec {
    return {
        .type_id = "hitagi.test.aim_constraint",
        .decode  = [expected_version](const CookedExtensionView& view, const CookedAssetRefMap& refs) {
            if (view.version != expected_version) {
                throw std::runtime_error("Unsupported aim_constraint extension version");
            }
            if (view.target_kind != ExtensionTargetKind::Node || view.payload.size() != sizeof(AimConstraintPod)) {
                throw std::runtime_error("Malformed aim_constraint extension payload");
            }
            AimConstraintPod pod{};
            std::memcpy(&pod, view.payload.data(), sizeof(pod));
            auto target = refs.NodeEntity(view.target_index);
            target.Emplace<AimConstraintComponent>(AimConstraintComponent{
                .source = refs.NodeEntity(pod.source_node),
                .up     = refs.NodeEntity(pod.up_node),
                .weight = pod.weight,
            });
        },
        .instantiate = [](ecs::Entity source, ecs::Entity target, const EntityRemapFn& remap) {
            if (!source.Has<AimConstraintComponent>()) return;
            const auto& comp = source.Get<AimConstraintComponent>();
            target.Emplace<AimConstraintComponent>(AimConstraintComponent{
                .source = remap(comp.source),
                .up     = remap(comp.up),
                .weight = comp.weight,
            });
        },
    };
}

}  // namespace cooked_extension_test

TEST(CookedExtensionTest, SceneExtensionRoundTripAndMultiInstanceRemapping) {
    using namespace cooked_extension_test;
    core::Runtime runtime;
    AssetService  assets(runtime.IO(), runtime.Jobs());
    assets.RegisterCookedExtension(MakeAimConstraintCodec());

    auto              scene = MakeRigScene();
    EditorCookOptions opts;
    opts.scene_extension_cookers.push_back(MakeAimConstraintCooker());
    const auto cooked = CookEditorScene(*scene, std::move(opts));

    // Verify 16-byte alignment on payload in blob section.
    const auto header = Read<CookedFileHeader>(cooked, 0);
    EXPECT_EQ(header.version, kCookedVersion);
    EXPECT_EQ(header.extensions.count, 1u);
    const auto rec = Read<ExtensionRecord>(cooked, header.meta.offset + header.extensions.offset);
    EXPECT_EQ(rec.payload.offset % kCookedBlobAlignment, 0u);
    EXPECT_EQ(rec.payload.size, sizeof(AimConstraintPod));

    // Load into template Scene -> extension should be consumed into live AimConstraintComponent.
    auto loaded = assets.LoadCookedScene(cooked);
    ASSERT_NE(loaded, nullptr);
    EXPECT_TRUE(loaded->GetCookedExtensions().Empty());

    auto loaded_tgt = FindByName(loaded->GetWorld(), "target_bone");
    auto loaded_src = FindByName(loaded->GetWorld(), "source_bone");
    auto loaded_up  = FindByName(loaded->GetWorld(), "up_bone");
    ASSERT_TRUE(loaded_tgt.Has<AimConstraintComponent>());
    EXPECT_EQ(loaded_tgt.Get<AimConstraintComponent>().source, loaded_src);
    EXPECT_EQ(loaded_tgt.Get<AimConstraintComponent>().up, loaded_up);
    EXPECT_FLOAT_EQ(loaded_tgt.Get<AimConstraintComponent>().weight, 0.75f);

    // Instantiate TWO independent copies into a shared gameplay World and verify zero Entity cross-talk!
    ecs::World game_world("game");
    const auto inst_a = InstantiateScene(*loaded, game_world, {}, &assets.GetCookedExtensions());
    const auto inst_b = InstantiateScene(*loaded, game_world, {}, &assets.GetCookedExtensions());

    const auto tgt_a = inst_a.entities.at(loaded_tgt);
    const auto src_a = inst_a.entities.at(loaded_src);
    const auto up_a  = inst_a.entities.at(loaded_up);

    const auto tgt_b = inst_b.entities.at(loaded_tgt);
    const auto src_b = inst_b.entities.at(loaded_src);
    const auto up_b  = inst_b.entities.at(loaded_up);

    ASSERT_TRUE(tgt_a.Has<AimConstraintComponent>());
    ASSERT_TRUE(tgt_b.Has<AimConstraintComponent>());
    EXPECT_EQ(tgt_a.Get<AimConstraintComponent>().source, src_a);
    EXPECT_EQ(tgt_a.Get<AimConstraintComponent>().up, up_a);
    EXPECT_EQ(tgt_b.Get<AimConstraintComponent>().source, src_b);
    EXPECT_EQ(tgt_b.Get<AimConstraintComponent>().up, up_b);
    EXPECT_NE(src_a, src_b);
    EXPECT_NE(src_a, loaded_src);
}

TEST(CookedExtensionTest, InstantiateRollbackOnExtensionHookFailure) {
    using namespace cooked_extension_test;
    core::Runtime runtime;
    AssetService  assets(runtime.IO(), runtime.Jobs());
    auto          codec = MakeAimConstraintCodec();
    codec.instantiate   = [](ecs::Entity source, ecs::Entity, const EntityRemapFn&) {
        if (source.Has<AimConstraintComponent>()) {
            throw std::runtime_error("Simulated extension instantiate failure");
        }
    };
    assets.RegisterCookedExtension(std::move(codec));

    auto              scene = MakeRigScene();
    EditorCookOptions opts;
    opts.scene_extension_cookers.push_back(MakeAimConstraintCooker());
    const auto cooked = CookEditorScene(*scene, std::move(opts));
    auto       loaded = assets.LoadCookedScene(cooked);

    ecs::World game_world("rollback_world");
    EXPECT_THROW(InstantiateScene(*loaded, game_world, {}, &assets.GetCookedExtensions()), std::runtime_error);
    EXPECT_TRUE(game_world.GetEntityManager().GetEntities().empty());
}

TEST(CookedExtensionTest, RequiredVsOptionalAndUnconsumedPreservation) {
    using namespace cooked_extension_test;
    core::Runtime runtime;
    AssetService  assets(runtime.IO(), runtime.Jobs());

    // 1. Required extension without registered codec MUST fail fast.
    {
        auto              scene = MakeRigScene();
        EditorCookOptions opts;
        opts.scene_extension_cookers.push_back(MakeAimConstraintCooker(1, kCookedExtensionRequired));
        const auto cooked = CookEditorScene(*scene, std::move(opts));
        EXPECT_THROW(assets.LoadCookedScene(cooked), std::runtime_error);
    }

    // 2. Codec version mismatch MUST fail fast.
    {
        assets.RegisterCookedExtension(MakeAimConstraintCodec(/*expected_version=*/2));
        auto              scene = MakeRigScene();
        EditorCookOptions opts;
        opts.scene_extension_cookers.push_back(MakeAimConstraintCooker(/*version=*/1, kCookedExtensionRequired));
        const auto cooked = CookEditorScene(*scene, std::move(opts));
        EXPECT_THROW(assets.LoadCookedScene(cooked), std::runtime_error);
        assets.UnregisterCookedExtension("hitagi.test.aim_constraint");
    }

    // 3. Optional extension without codec is preserved verbatim on Scene AND survives re-cook!
    {
        auto              scene = MakeRigScene();
        EditorCookOptions opts;
        opts.scene_extension_cookers.push_back(MakeAimConstraintCooker(1, kCookedExtensionOptional, {"shaders/custom.slang"}));
        const auto cooked1 = CookEditorScene(*scene, std::move(opts));

        auto loaded_no_codec = assets.LoadCookedScene(cooked1);
        ASSERT_EQ(loaded_no_codec->GetCookedExtensions().Size(), 1u);
        const auto* raw = loaded_no_codec->GetCookedExtensions().Find("hitagi.test.aim_constraint");
        ASSERT_NE(raw, nullptr);
        EXPECT_EQ(raw->version, 1u);
        EXPECT_EQ(raw->target_kind, ExtensionTargetKind::Node);
        EXPECT_EQ(raw->payload.GetDataSize(), sizeof(AimConstraintPod));
        ASSERT_EQ(raw->external_refs.size(), 1u);
        EXPECT_EQ(raw->external_refs[0].generic_string(), "shaders/custom.slang");

        // Re-cook without registering any cooker -> preserved automatically!
        const auto cooked2 = CookEditorScene(*loaded_no_codec);
        const auto insp2   = InspectCookedAsset(cooked2.Span<const std::byte>());
        ASSERT_EQ(insp2.extensions.size(), 1u);
        EXPECT_EQ(insp2.extensions[0].type_id, "hitagi.test.aim_constraint");
        EXPECT_EQ(insp2.extensions[0].payload_size, sizeof(AimConstraintPod));

        // Now register codec and load cooked2 -> hydrates live AimConstraintComponent!
        assets.RegisterCookedExtension(MakeAimConstraintCodec());
        auto hydrated = assets.LoadCookedScene(cooked2);
        EXPECT_TRUE(hydrated->GetCookedExtensions().Empty());
        EXPECT_TRUE(FindByName(hydrated->GetWorld(), "target_bone").Has<AimConstraintComponent>());

        // Re-cook with preserve_unconsumed_extensions = false drops unconsumed extensions.
        EditorCookOptions drop_opts;
        drop_opts.preserve_unconsumed_extensions = false;
        const auto cooked3                       = CookEditorScene(*loaded_no_codec, std::move(drop_opts));
        EXPECT_TRUE(InspectCookedAsset(cooked3.Span<const std::byte>()).extensions.empty());
    }
}

TEST(CookedExtensionTest, MaterialAndMotionExtensionsAndStaticDependencyInspection) {
    using namespace cooked_extension_test;
    core::Runtime runtime;
    AssetService  assets(runtime.IO(), runtime.Jobs());

    // Material with asset-level extension + external_refs
    auto mat = std::make_shared<Material>(MaterialParameters{}, std::pmr::vector<MaterialPass>{}, "toon_mat");
    EditorCookOptions mat_opts;
    mat_opts.asset_root_path = "tests/fixtures";
    mat_opts.extensions.push_back({
        .type_id       = "app.yachiyo.gurukun",
        .version       = 3,
        .flags         = kCookedExtensionOptional,
        .target_kind   = ExtensionTargetKind::Asset,
        .target_index  = kCookedInvalidIndex,
        .external_refs = {"tests/fixtures/textures/sdf_face.png", "tests/fixtures/textures/matcap.png"},
        .payload       = ToBytes(vec4f(1.0f, 2.0f, 3.0f, 4.0f)),
    });
    const auto mat_cooked = CookEditorMaterial({.material = mat}, mat_opts);
    const auto mat_insp   = InspectCookedAsset(mat_cooked.Span<const std::byte>());
    EXPECT_EQ(mat_insp.asset_type, CookedAssetType::Material);
    ASSERT_EQ(mat_insp.extensions.size(), 1u);
    EXPECT_EQ(mat_insp.extensions[0].type_id, "app.yachiyo.gurukun");
    EXPECT_EQ(mat_insp.extensions[0].version, 3u);
    ASSERT_EQ(mat_insp.external_refs.size(), 2u);
    EXPECT_EQ(mat_insp.external_refs[0], "textures/sdf_face.png");
    EXPECT_EQ(mat_insp.external_refs[1], "textures/matcap.png");

    auto loaded_mat = assets.LoadCookedMaterial(mat_cooked);
    ASSERT_EQ(loaded_mat->GetCookedExtensions().Size(), 1u);
    auto cloned_mat = loaded_mat->Clone("toon_mat_clone");
    ASSERT_EQ(cloned_mat->GetCookedExtensions().Size(), 1u);
    EXPECT_NE(cloned_mat->GetCookedExtensions().Find("app.yachiyo.gurukun"), nullptr);

    // Motion with Clip-targeted extension
    auto clip   = std::make_shared<AnimationClip>(1.0, std::vector<AnimationTrack>{}, "idle_clip");
    auto motion = std::make_shared<MotionDefinition>(
        std::pmr::vector<MotionState>{{.name = "idle", .clip = clip}},
        std::pmr::vector<MotionTransition>{}, "idle", "hero_motion");
    EditorCookOptions mot_opts;
    mot_opts.extensions.push_back({
        .type_id       = "hitagi.audio.footsteps",
        .version       = 1,
        .flags         = kCookedExtensionOptional,
        .target_kind   = ExtensionTargetKind::Clip,
        .target_index  = 0,
        .external_refs = {"audio/step.wav"},
        .payload       = ToBytes(std::uint64_t{42}),
    });
    const auto mot_cooked = CookEditorMotion(*motion, mot_opts);
    const auto mot_insp   = InspectCookedAsset(mot_cooked.Span<const std::byte>());
    EXPECT_EQ(mot_insp.asset_type, CookedAssetType::Motion);
    ASSERT_EQ(mot_insp.extensions.size(), 1u);
    EXPECT_EQ(mot_insp.extensions[0].target_kind, ExtensionTargetKind::Clip);
    EXPECT_EQ(mot_insp.extensions[0].target_index, 0u);
    ASSERT_EQ(mot_insp.external_refs.size(), 1u);
    EXPECT_EQ(mot_insp.external_refs[0], "audio/step.wav");

    auto loaded_mot = assets.LoadCookedMotion(mot_cooked.Span<const std::byte>());
    ASSERT_EQ(loaded_mot->GetCookedExtensions().Size(), 1u);
}

TEST(CookedExtensionTest, RejectsInvalidTargetsFlagsAndCorruptedRecords) {
    using namespace cooked_extension_test;
    core::Runtime runtime;
    AssetService  assets(runtime.IO(), runtime.Jobs());
    auto          scene = MakeRigScene();

    // Cook-time rejections
    {
        EditorCookOptions bad;
        bad.extensions.push_back({.type_id = ""});
        EXPECT_THROW(CookEditorScene(*scene, std::move(bad)), std::invalid_argument);
    }
    {
        EditorCookOptions bad;
        bad.extensions.push_back({.type_id = "bad.flags", .flags = 0x80u});
        EXPECT_THROW(CookEditorScene(*scene, std::move(bad)), std::invalid_argument);
    }
    {
        EditorCookOptions bad;
        bad.extensions.push_back({.type_id = "bad.asset_idx", .target_kind = ExtensionTargetKind::Asset, .target_index = 0});
        EXPECT_THROW(CookEditorScene(*scene, std::move(bad)), std::runtime_error);
    }
    {
        EditorCookOptions bad;
        bad.extensions.push_back({.type_id = "bad.node_idx", .target_kind = ExtensionTargetKind::Node, .target_index = 999});
        EXPECT_THROW(CookEditorScene(*scene, std::move(bad)), std::runtime_error);
    }
    {
        auto              mat = std::make_shared<Material>(MaterialParameters{}, std::pmr::vector<MaterialPass>{}, "m");
        EditorCookOptions bad;
        bad.extensions.push_back({.type_id = "bad.mat_target", .target_kind = ExtensionTargetKind::Node, .target_index = 0});
        EXPECT_THROW(CookEditorMaterial({.material = mat}, bad), std::runtime_error);
    }

    // Load-time / inspection rejections on tampered cooked binary
    EditorCookOptions good;
    good.scene_extension_cookers.push_back(MakeAimConstraintCooker(1, kCookedExtensionOptional));
    const auto valid_buf = CookEditorScene(*scene, std::move(good));
    const auto header    = Read<CookedFileHeader>(valid_buf, 0);
    const auto rec_off   = header.meta.offset + header.extensions.offset;

    // Tamper 1: unknown flag bit
    {
        auto buf = core::Buffer(valid_buf.Span<const std::byte>());
        auto rec = Read<ExtensionRecord>(buf, rec_off);
        rec.flags = 0x40u;
        Write(buf, rec_off, rec);
        EXPECT_THROW(InspectCookedAsset(buf.Span<const std::byte>()), std::runtime_error);
        EXPECT_THROW(assets.LoadCookedScene(buf), std::runtime_error);
    }

    // Tamper 2: out-of-range node target_index
    {
        auto buf = core::Buffer(valid_buf.Span<const std::byte>());
        auto rec = Read<ExtensionRecord>(buf, rec_off);
        rec.target_index = 12345u;
        Write(buf, rec_off, rec);
        EXPECT_THROW(InspectCookedAsset(buf.Span<const std::byte>()), std::runtime_error);
        EXPECT_THROW(assets.LoadCookedScene(buf), std::runtime_error);
    }

    // Tamper 3: unaligned payload offset
    {
        auto buf = core::Buffer(valid_buf.Span<const std::byte>());
        auto rec = Read<ExtensionRecord>(buf, rec_off);
        rec.payload.offset += 1;
        rec.payload.size -= 1;
        Write(buf, rec_off, rec);
        EXPECT_THROW(InspectCookedAsset(buf.Span<const std::byte>()), std::runtime_error);
        EXPECT_THROW(assets.LoadCookedScene(buf), std::runtime_error);
    }
}
