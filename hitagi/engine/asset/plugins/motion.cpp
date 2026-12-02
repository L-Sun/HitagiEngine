export module asset.plugins:motion;
import std;
import ecs;
import asset.base;

export namespace hitagi::asset {
// Clock advancement stays with the host, which consumes movement/events at
// simulation boundaries. This optional stage publishes the resulting pose.
struct MotionSystem {
    static void ConfigureSchedule(ecs::Schedule& schedule) {
        schedule.Request("sample_motion_poses", [](ecs::Query<const MotionPlayer&, AnimationPose&> query) {
            query.Each([](const MotionPlayer& player, AnimationPose& output) {
                if (&player.Layout() != &output.binding.GetLayout())
                    throw std::invalid_argument("Motion player and output use different joint layouts");
                output.pose = player.Sample();
            });
        });
        schedule.SetOrder("animate_targets", "sample_motion_poses");
        schedule.SetOrder("sample_motion_poses", "apply_animation_poses");
    }
};
struct MotionPlugin {
    void Build(ecs::World& world) const { world.RegisterSystem<MotionSystem>(); }
};
}  // namespace hitagi::asset
