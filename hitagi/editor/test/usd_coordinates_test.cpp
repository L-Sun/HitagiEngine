#include "interop/gtest_macros.hpp"
import interop.gtest;
import interop.usd;
import std;
import editor;
import engine;

namespace usd_coordinates_test {
using namespace hitagi;
using namespace hitagi::asset;
using namespace hitagi::math;

auto Write(std::string_view name, std::string_view source) -> std::filesystem::path {
    const auto path = std::filesystem::path("temp/usd-coordinates") / name;
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path) << source;
    return path;
}

auto Find(const Scene& scene, std::string_view name) -> ecs::Entity {
    for (auto entity : scene.GetWorld().GetEntityManager().GetEntities())
        if (entity.Has<MetaInfo>() && entity.Get<MetaInfo>().name == name) return entity;
    throw std::runtime_error("Missing coordinate fixture entity");
}

void Near(vec3f actual, vec3f expected, const std::source_location location = std::source_location::current()) {
    for (unsigned axis = 0; axis < 3; ++axis)
        EXPECT_NEAR(actual[axis], expected[axis], 2e-5f) << "caller line " << location.line() << ", axis " << axis;
}

void Near(const mat4f& actual, const mat4f& expected, const std::source_location location = std::source_location::current()) {
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned col = 0; col < 4; ++col)
            EXPECT_NEAR(actual[row][col], expected[row][col], 2e-5f) << "caller line " << location.line() << ", row " << row << ", col " << col;
}

auto Source() -> std::string {
    return R"USD(#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Z"
    metersPerUnit = 0.01
    startTimeCode = 24
    endTimeCode = 48
    timeCodesPerSecond = 24
)
def Xform "World" {
    double3 xformOp:translate = (10,20,30)
    float xformOp:rotateZ = 90
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateZ"]
    def SkelRoot "Rig" (prepend apiSchemas = ["SkelBindingAPI"]) {
        double3 xformOp:translate = (100,200,300)
        float3 xformOp:scale = (2,3,4)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:scale"]
        rel skel:skeleton = <Skeleton>
        rel skel:animationSource = </Walk>
        def Skeleton "Skeleton" {
            double3 xformOp:translate = (5,10,15)
            uniform token[] xformOpOrder = ["xformOp:translate"]
            uniform token[] joints = ["Root", "Root/Tip"]
            uniform matrix4d[] bindTransforms = [
                ((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,0,1)),
                ((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,100,1))
            ]
            uniform matrix4d[] restTransforms = [
                ((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,0,1)),
                ((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,100,1))
            ]
        }
        def Mesh "Body" (prepend apiSchemas = ["SkelBindingAPI"]) {
            double3 xformOp:translate = (40,50,60)
            uniform token[] xformOpOrder = ["xformOp:translate"]
            point3f[] points = [(0,0,100),(100,0,100),(0,100,100)]
            normal3f[] normals = [(0,0,1)] (interpolation = "constant")
            int[] faceVertexCounts = [3]
            int[] faceVertexIndices = [0,1,2]
            uniform token[] skel:joints = ["Root/Tip", "Root"]
            int[] primvars:skel:jointIndices = [0] (interpolation = "constant"; elementSize = 1)
            float[] primvars:skel:jointWeights = [1] (interpolation = "constant"; elementSize = 1)
            matrix4d primvars:skel:geomBindTransform = ((2,0,0,0),(0,1,0,0),(0,0,1,0),(10,20,30,1))
        }
    }
    def Mesh "Static" {
        double3 xformOp:translate = (50,60,70)
        uniform token[] xformOpOrder = ["xformOp:translate"]
        point3f[] points = [(0,0,0),(100,0,0),(0,100,0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0,1,2]
    }
    def Camera "Camera" {
        double3 xformOp:translate = (100,200,300)
        float xformOp:rotateX = 30
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateX"]
        float2 clippingRange = (10,10000)
        def Xform "CameraChild" {
            double3 xformOp:translate = (0,0,-100)
            uniform token[] xformOpOrder = ["xformOp:translate"]
        }
    }
    def DistantLight "Light" {
        double3 xformOp:translate = (200,300,400)
        float xformOp:rotateY = 30
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateY"]
    }
}
def SkelAnimation "Walk" {
    uniform token[] joints = ["Root", "Root/Tip"]
    float3[] translations.timeSamples = {
        24: [(0,0,0),(0,0,100)],
        48: [(100,200,0),(0,0,100)]
    }
    quatf[] rotations.timeSamples = {
        24: [(1,0,0,0),(1,0,0,0)],
        48: [(0.70710678,0,0,0.70710678),(0.8660254,0.5,0,0)]
    }
    half3[] scales.timeSamples = {
        24: [(1,1,1),(1,1,1)],
        48: [(1,1,1),(1,2,3)]
    }
}
)USD";
}

auto Layout(const Scene& scene) -> std::shared_ptr<JointLayout> {
    const std::array                   joints{Find(scene, "Root"), Find(scene, "Tip")};
    const std::array<std::uint32_t, 2> targets{0, 1};
    const std::array                   rest{ReadLocalPose(joints[0].Get<Transform>()), ReadLocalPose(joints[1].Get<Transform>())};
    return std::make_shared<JointLayout>(BuildJointLayout(joints, targets, rest, joints[0].Get<RelationShip>().parent));
}

TEST(UsdCoordinatesTest, ZUpCentimetersSkinPoseRootMotionAndV9RoundTrip) {
    core::IOService files;
    core::JobSystem jobs;
    AssetService    assets(files, jobs);
    const auto      path     = Write("z-up-centimeters.usda", Source());
    auto            imported = UsdSceneImporter{}.Import(jobs, path);
    ASSERT_TRUE(imported);
    const auto world_expected = translate(vec3f(.1f, .3f, -.2f)) * rotate(axis_angle_to_quaternion(vec3f(0, 1, 0), deg2rad(90.0f)));
    Near(Find(*imported, "World").Get<Transform>().world_matrix, world_expected);
    Near(Find(*imported, "Rig").Get<Transform>().world_matrix, world_expected * translate(vec3f(1, 3, -2)) * scale(vec3f(2, 4, 3)));
    auto layout = Layout(*imported);
    Near(layout->GetJoints()[1].rest.position, vec3f(0, 1, 0));
    Near(Find(*imported, "Rig").Get<Transform>().scaling, vec3f(2, 4, 3));
    const auto& mesh = *Find(*imported, "Body").Get<MeshComponent>().mesh;
    Near(mesh.vertices->Span<VertexAttribute::Position>()[1], vec3f(1, 1, 0));
    Near(mesh.vertices->Span<VertexAttribute::Normal>()[0], vec3f(0, 1, 0));
    const auto& static_mesh = *Find(*imported, "Static").Get<MeshComponent>().mesh;
    Near(static_mesh.vertices->Span<VertexAttribute::Normal>()[0], vec3f(0, 1, 0));
    const auto static_points = static_mesh.vertices->Span<VertexAttribute::Position>();
    Near(normalize(cross(static_points[1] - static_points[0], static_points[2] - static_points[0])), vec3f(0, 1, 0));
    auto expected_bind  = mat4f::identity();
    expected_bind[0][0] = 2;
    expected_bind[0][3] = .1f;
    expected_bind[1][3] = -.7f;
    expected_bind[2][3] = -.2f;
    Near(Find(*imported, "Body").Get<SkinnedMesh>().skin->GetInverseBindMatrices()[0], expected_bind);

    const auto       clip        = Find(*imported, "Skeleton").Get<AnimationPlayer>().clip;
    const auto       scene_bytes = CookEditorScene(*imported);
    CookedFileHeader header;
    std::memcpy(&header, scene_bytes.GetData(), sizeof(header));
    EXPECT_EQ(header.version, asset::kCookedVersion);
    auto loaded        = assets.LoadCookedScene(scene_bytes);
    auto loaded_layout = Layout(*loaded);
    Near(loaded_layout->GetJoints()[1].rest.ToMatrix(), layout->GetJoints()[1].rest.ToMatrix());
    Near(Find(*loaded, "Body").Get<SkinnedMesh>().skin->GetInverseBindMatrices()[0], expected_bind);
    auto       definition   = std::make_shared<MotionDefinition>(std::pmr::vector<MotionState>{{.name = "walk", .clip = clip, .root_target = 0}}, std::pmr::vector<MotionTransition>{}, "walk");
    const auto motion_bytes = CookEditorMotion(*definition);
    std::memcpy(&header, motion_bytes.GetData(), sizeof(header));
    EXPECT_EQ(header.version, asset::kCookedVersion);
    auto         loaded_motion = assets.LoadCookedMotion(motion_bytes.Span<const std::byte>());
    MotionPlayer motion(definition, layout), restored_motion(loaded_motion, loaded_layout);
    const auto   expected_root = translate(vec3f(1, 0, -2)) * rotate(axis_angle_to_quaternion(vec3f(0, 1, 0), deg2rad(90.0f)));
    Near(ExtractRootMotion(*clip, 0, layout->GetJoints()[0].rest, 0, 1, false), expected_root);
    Near(ExtractRootMotion(*loaded_motion->State("walk").clip, 0, loaded_layout->GetJoints()[0].rest, 0, 1, false), expected_root);
    Near(ExtractRootMotion(*clip, 0, layout->GetJoints()[0].rest, 0, 2, true), expected_root * expected_root);
    Near(motion.Advance(1).root_motion, expected_root);
    Near(restored_motion.Advance(1).root_motion, expected_root);
    const auto motion_pose = motion.Sample(), restored_motion_pose = restored_motion.Sample();
    for (unsigned i = 0; i < motion_pose.size(); ++i) Near(motion_pose[i].ToMatrix(), restored_motion_pose[i].ToMatrix());

    const auto        stage = pxr::UsdStage::Open(path.generic_string());
    pxr::UsdSkelCache cache;
    ASSERT_TRUE(cache.Populate(pxr::UsdSkelRoot(stage->GetPrimAtPath(pxr::SdfPath("/World/Rig"))), pxr::UsdTraverseInstanceProxies()));
    const auto prim     = stage->GetPrimAtPath(pxr::SdfPath("/World/Rig/Body"));
    const auto skeleton = pxr::UsdSkelBindingAPI(prim).GetInheritedSkeleton();
    const auto query    = cache.GetSkelQuery(skeleton);
    for (double seconds : {0.0, .25, .5, .75, 1.0}) {
        const auto                    time = pxr::UsdTimeCode(24 + seconds * 24);
        pxr::VtArray<pxr::GfMatrix4d> palette;
        pxr::VtArray<pxr::GfVec3f>    points;
        ASSERT_TRUE(query.ComputeSkinningTransforms(&palette, time));
        ASSERT_TRUE(pxr::UsdGeomMesh(prim).GetPointsAttr().Get(&points));
        ASSERT_TRUE(cache.GetSkinningQuery(prim).ComputeSkinnedPoints(palette, &points, time));
        const auto           world = pxr::UsdGeomXformable(skeleton.GetPrim()).ComputeLocalToWorldTransform(time);
        std::array<vec3f, 3> expected;
        for (unsigned i = 0; i < 3; ++i) {
            const auto p = world.Transform(points[i]);
            expected[i]  = vec3f(float(p[0]) * .01f, float(p[2]) * .01f, -float(p[1]) * .01f);
        }
        const auto expected_normal = normalize(cross(expected[1] - expected[0], expected[2] - expected[0]));
        const auto pose            = SamplePose(*clip, seconds, *layout, layout->RestPose());
        Near(pose[0].position, vec3f(float(seconds), 0, -2 * float(seconds)));
        Near(rotate(pose[0].rotation), rotate(axis_angle_to_quaternion(vec3f(0, 1, 0), deg2rad(90.0f * float(seconds)))));
        Near(pose[1].scaling, vec3f(1, 1 + 2 * float(seconds), 1 + float(seconds)));
        const auto restored_pose = SamplePose(*loaded_motion->State("walk").clip, seconds, *loaded_layout, loaded_layout->RestPose());
        for (unsigned i = 0; i < pose.size(); ++i) Near(pose[i].ToMatrix(), restored_pose[i].ToMatrix());
        for (const auto& scene : {imported, loaded}) {
            auto& player                              = Find(*scene, "Skeleton").Get<AnimationPlayer>();
            player.time                               = seconds;
            player.looping                            = false;
            auto entity                               = Find(*scene, "Body");
            entity.Get<SkinnedMesh>().cpu_deformation = true;
            scene->GetWorld().Update(jobs);
            const auto& transform = entity.Get<Transform>().world_matrix;
            const auto  output    = entity.Get<SkinnedMesh>().deformed_vertices;
            const auto  positions = output->Span<VertexAttribute::Position>();
            const auto  normals   = output->Span<VertexAttribute::Normal>();
            for (unsigned i = 0; i < positions.size(); ++i) {
                Near((transform * vec4f(positions[i], 1)).xyz, expected[i]);
                Near(normalize(vec3f((transpose(inverse(transform)) * vec4f(normals[i], 0)).xyz)), expected_normal);
            }
            Near(ReadLocalPose(Find(*scene, "Root").Get<Transform>()).ToMatrix(), pose[0].ToMatrix());
            Near(ReadLocalPose(Find(*scene, "Tip").Get<Transform>()).ToMatrix(), pose[1].ToMatrix());
        }
    }

    // Schema cameras/lights retain their local -Z forward, even on a Z-up stage.
    for (const auto& scene : {imported, loaded}) {
        EXPECT_NEAR(Find(*scene, "Camera").Get<CameraComponent>().near_clip, .1f, 1e-6f);
        EXPECT_NEAR(Find(*scene, "Camera").Get<CameraComponent>().far_clip, 100.0f, 1e-5f);
        for (auto name : {"Static", "Camera", "Camera/CameraChild", "Light"}) {
            const auto usd         = stage->GetPrimAtPath(pxr::SdfPath(std::string("/World/") + name));
            const auto world       = pxr::UsdGeomXformable(usd).ComputeLocalToWorldTransform(pxr::UsdTimeCode(24));
            const auto entity_name = std::string_view(name).substr(std::string_view(name).find_last_of('/') + 1);
            const auto actual      = Find(*scene, entity_name).Get<Transform>().world_matrix;
            const auto p           = world.Transform(pxr::GfVec3f(0, 0, 0));
            Near(get_translation(actual), vec3f(float(p[0]) * .01f, float(p[2]) * .01f, -float(p[1]) * .01f));
            if (entity_name == "Camera" || entity_name == "Light") {
                const auto end = world.Transform(pxr::GfVec3f(0, 0, -1));
                Near(normalize(vec3f((actual * vec4f(0, 0, -1, 0)).xyz)), normalize(vec3f(float(end[0] - p[0]), float(end[2] - p[2]), -float(end[1] - p[1]))));
                const auto up = world.Transform(pxr::GfVec3f(0, 1, 0));
                Near(normalize(vec3f((actual * vec4f(0, 1, 0, 0)).xyz)), normalize(vec3f(float(up[0] - p[0]), float(up[2] - p[2]), -float(up[1] - p[1]))));
            }
        }
    }
}

TEST(UsdCoordinatesTest, UnanimatedRestTransformsBuildMeterJointLayout) {
    core::JobSystem        jobs;
    auto                   source  = Source();
    const std::string_view binding = "rel skel:animationSource = </Walk>";
    source.erase(source.find(binding), binding.size());
    const auto scene = UsdSceneImporter{}.Import(jobs, Write("rest.usda", source));
    ASSERT_TRUE(scene);
    EXPECT_FALSE(Find(*scene, "Skeleton").Has<AnimationPlayer>());
    const auto layout = Layout(*scene);
    Near(layout->GetJoints()[1].rest.position, vec3f(0, 1, 0));
    const auto matrices = ModelMatrices(*layout, layout->RestPose());
    Near(matrices[1], translate(vec3f(0, 1, 0)));
}

TEST(UsdCoordinatesTest, DefaultUnitsAndYUpMetersAreExplicit) {
    core::JobSystem jobs;
    for (auto [metadata, factor] : std::array<std::pair<std::string_view, float>, 3>{{{"", .01f}, {"(upAxis = \"Y\"; metersPerUnit = 1)", 1}, {"(upAxis = \"Y\"; metersPerUnit = 0.1)", .1f}}}) {
        const auto path  = Write("units.usda", std::string("#usda 1.0\n") + std::string(metadata) + R"(
def Xform "Root" {
    double3 xformOp:translate = (100,200,300)
    uniform token[] xformOpOrder = ["xformOp:translate"]
})");
        auto       scene = UsdSceneImporter{}.Import(jobs, path);
        ASSERT_TRUE(scene);
        Near(Find(*scene, "Root").Get<Transform>().position, vec3f(100, 200, 300) * factor);
    }
}

TEST(UsdCoordinatesTest, GeneratedNormalsDoNotDependOnStageUnits) {
    core::JobSystem jobs;
    for (double units : {.01, .0001, 1000.0}) {
        const auto path  = Write("small-geometry.usda", std::format("#usda 1.0\n(upAxis = \"Z\"; metersPerUnit = {})\n", units) + R"(
def Mesh "Triangle" {
    point3f[] points = [(0,0,0),(1,0,0),(0,1,0)]
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0,1,2]
}
)");
        const auto scene = UsdSceneImporter{}.Import(jobs, path);
        ASSERT_TRUE(scene);
        const auto vertices = Find(*scene, "Triangle").Get<MeshComponent>().mesh->vertices;
        Near(vertices->Span<VertexAttribute::Normal>()[0], vec3f(0, 1, 0));
        Near(vertices->Span<VertexAttribute::Position>()[2], vec3f(0, 0, -float(units)));
    }
}

TEST(UsdCoordinatesTest, RejectsInvalidUnitsAxesAndNoncanonicalPhysics) {
    core::JobSystem jobs;
    for (auto metadata : {"upAxis = \"X\"", "metersPerUnit = 0", "metersPerUnit = -1", "metersPerUnit = 1e100"}) {
        const auto path = Write("invalid.usda", std::string("#usda 1.0\n(") + metadata + ")\ndef Xform \"Root\" {}\n");
        EXPECT_THROW(UsdSceneImporter{}.Import(jobs, path), std::runtime_error);
    }
    for (auto metadata : {"upAxis = \"Z\"; metersPerUnit = 1", "upAxis = \"Y\"; metersPerUnit = 0.01"}) {
        const auto path = Write("physics.usda", std::string("#usda 1.0\n(") + metadata + R"()
def SkelRoot "Rig" {
    def Skeleton "Skeleton" {
        uniform token[] joints = ["Root"]
        uniform matrix4d[] bindTransforms = [((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,0,1))]
        uniform matrix4d[] restTransforms = [((1,0,0,0),(0,1,0,0),(0,0,1,0),(0,0,0,1))]
        custom int[] hitagi:rig:bodies = []
    }
}
)");
        try {
            UsdSceneImporter{}.Import(jobs, path);
            FAIL() << "Noncanonical physics must be rejected";
        } catch (const std::runtime_error& error) {
            EXPECT_NE(std::string_view(error.what()).find("rigid rig metadata requires"), std::string_view::npos);
        }
    }
}
}  // namespace usd_coordinates_test
