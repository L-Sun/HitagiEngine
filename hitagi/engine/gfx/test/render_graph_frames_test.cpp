#include "test_macros.hpp"
import interop.gtest;

import std;
import gfx;
import utils;

using namespace hitagi::gfx;
using namespace hitagi::rg;
using namespace testing;
using namespace std::chrono_literals;

namespace hitagi::rg::test {

// The native queues wait on a CPU-signaled fence. The watchdog releases it even
// if an implementation regression blocks ExecuteAsync, keeping failures bounded.
class QueueGate {
public:
    QueueGate(Device& device, CommandQueue& queue)
        : fence(Fence::Create(device)), watchdog([this](std::stop_token stop) {
              std::unique_lock lock(mutex);
              if (!condition.wait_for(lock, stop, 3s, [this] { return opened; })) {
                  timed_out = true;
                  fence->Signal(1);
                  opened = true;
              }
          }) {
        queue.Submit({}, std::array{FenceWaitInfo{.fence = *fence, .value = 1}});
    }
    ~QueueGate() {
        Open();
        watchdog.request_stop();
        condition.notify_all();
    }
    void Open() {
        std::scoped_lock lock(mutex);
        if (!opened) fence->Signal(1);
        opened = true;
        condition.notify_all();
    }
    std::atomic_bool timed_out = false;

private:
    std::shared_ptr<Fence> fence;
    std::mutex mutex;
    std::condition_variable_any condition;
    bool opened = false;
    std::jthread watchdog;
};

struct FrameResources {
    GPUBuffer* buffer = nullptr;
    Texture* texture = nullptr;
};

class RenderGraphFramesTest : public TestWithParam<Device::Type> {
protected:
    void SetUp() override {
        device = create_device(GetParam(), "RenderGraphFrames");
        ASSERT_TRUE(device);
        queues = std::make_unique<CommandQueues>(*device);
        bindings = BindlessUtils::Create(*device);
    }

    auto DeclareFrame(RenderGraph& graph) -> std::shared_ptr<FrameResources> {
        auto result = std::make_shared<FrameResources>();
        const auto buffer = graph.Create(GPUBufferDesc{
            .size = 64, .usages = GPUBufferUsageFlags::StorageRead | GPUBufferUsageFlags::MapWrite});
        const auto texture = graph.Create(TextureDesc{
            .width = 8, .height = 8, .format = Format::R8G8B8A8_UNORM,
            .usages = TextureUsageFlags::SRV});
        ComputePassBuilder pass(graph);
        pass.AllowPassCulling(false);
        pass.Read(buffer, {.element_size = 4, .element_count = 16});
        pass.Read(texture);
        pass.SetExecutor([result, buffer, texture](const RenderGraph&, const ComputePassNode& node) {
            result->buffer = &node.Resolve(buffer);
            result->texture = &node.Resolve(texture);
        });
        pass.Finish();
        if (!graph.Compile()) throw std::runtime_error("Frame compilation failed");
        return result;
    }

    auto Completion() -> std::shared_ptr<Fence> {
        auto fence = Fence::Create(*device);
        queues->Get(CommandType::Compute).Submit({}, {}, std::array{FenceSignalInfo{.fence = *fence, .value = 1}});
        return fence;
    }

    std::unique_ptr<Device> device;
    std::unique_ptr<CommandQueues> queues;
    std::unique_ptr<BindlessUtils> bindings;
};

TEST_P(RenderGraphFramesTest, RejectsZeroCapacityAndReusesAfterWaitIdle) {
    EXPECT_THROW((RenderGraph(*device, *queues, *bindings, "Invalid", 0)), std::invalid_argument);
    RenderGraph graph(*device, *queues, *bindings, "SingleSlot", 1);
    const auto first = DeclareFrame(graph);
    EXPECT_EQ(graph.Execute(), 0u);
    graph.WaitIdle();
    EXPECT_EQ(graph.GetTransientPoolStats().buffer_count, 1u);
    EXPECT_EQ(graph.GetTransientPoolStats().texture_count, 1u);
    const auto second = DeclareFrame(graph);
    EXPECT_EQ(graph.Execute(), 1u);
    graph.WaitIdle();
    EXPECT_EQ(first->buffer, second->buffer);
    EXPECT_EQ(first->texture, second->texture);
}

TEST_P(RenderGraphFramesTest, AsyncRetainsExternalViewsAndImportsUntilReclaim) {
    RenderGraph graph(*device, *queues, *bindings);
    auto texture = Texture::Create(*device, *queues, *bindings, {
        .width = 8, .height = 8, .format = Format::R8G8B8A8_UNORM,
        .usages = TextureUsageFlags::SRV});
    auto view = TextureView::Create(*device, *bindings, {.texture = texture});
    std::weak_ptr<Texture> weak_texture = texture;
    std::weak_ptr<TextureView> weak_view = view;
    const auto target = graph.Create(TextureDesc{
        .width = 8, .height = 8, .format = Format::R8G8B8A8_UNORM,
        .usages = TextureUsageFlags::RenderTarget});
    {
        RenderPassBuilder pass(graph);
        pass.AllowPassCulling(false);
        pass.Read(view);
        pass.SetRenderTarget(target, true);
        pass.SetExecutor([](const RenderGraph&, const RenderPassNode&) {});
        pass.Finish();
    }
    ASSERT_TRUE(graph.Compile());
    texture.reset();
    view.reset();
    graph.Execute();
    graph.ClearImportedResources();
    EXPECT_FALSE(weak_texture.expired());
    EXPECT_FALSE(weak_view.expired());
    graph.WaitIdle();
    EXPECT_TRUE(weak_texture.expired());
    EXPECT_TRUE(weak_view.expired());
    graph.WaitIdle();
}

TEST_P(RenderGraphFramesTest, InFlightResourcesAreDistinctAndCompletedFrameIsReused) {
    RenderGraph graph(*device, *queues, *bindings);
    const auto first = DeclareFrame(graph);
    if (GetParam() == Device::Type::Mock) {
        // Mock Submit signals immediately and ignores waits; exercise its actual
        // immediate-completion contract, not an invented asynchronous backend.
        graph.Execute();
        graph.ReclaimCompleted();
        const auto next = DeclareFrame(graph);
        graph.Execute();
        EXPECT_EQ(first->buffer, next->buffer);
        EXPECT_EQ(first->texture, next->texture);
        graph.WaitIdle();
        return;
    }
    QueueGate first_gate(*device, queues->Get(CommandType::Compute));
    graph.Execute();
    const auto first_done = Completion();
    const auto second = DeclareFrame(graph);
    QueueGate second_gate(*device, queues->Get(CommandType::Compute));
    graph.Execute();
    EXPECT_NE(first->buffer, second->buffer);
    EXPECT_NE(first->texture, second->texture);
    graph.ReclaimCompleted();
    EXPECT_EQ(graph.GetTransientPoolStats().buffer_count, 0u);
    EXPECT_EQ(graph.GetTransientPoolStats().texture_count, 0u);
    first_gate.Open();
    ASSERT_TRUE(first_done->Wait(1, 1s));
    graph.ReclaimCompleted();
    EXPECT_EQ(graph.GetTransientPoolStats().buffer_count, 1u);
    EXPECT_EQ(graph.GetTransientPoolStats().texture_count, 1u);
    const auto third = DeclareFrame(graph);
    graph.Execute();
    EXPECT_EQ(first->buffer, third->buffer);
    EXPECT_EQ(first->texture, third->texture);
    EXPECT_FALSE(first_gate.timed_out);
    EXPECT_FALSE(second_gate.timed_out);
    second_gate.Open();
    graph.WaitIdle();
}

TEST_P(RenderGraphFramesTest, CapacityWaitsForOldestFrameBeforePhysicalAllocation) {
    if (GetParam() == Device::Type::Mock) GTEST_SKIP() << "Mock submissions complete immediately";
    RenderGraph graph(*device, *queues, *bindings, "Backpressure", 2);
    const auto first = DeclareFrame(graph);
    QueueGate first_gate(*device, queues->Get(CommandType::Compute));
    graph.Execute();
    DeclareFrame(graph);
    QueueGate second_gate(*device, queues->Get(CommandType::Compute));
    graph.Execute();
    std::atomic_bool released = false;
    std::jthread release([&] {
        std::this_thread::sleep_for(30ms);
        released = true;
        first_gate.Open();
    });
    const auto third = DeclareFrame(graph);
    graph.Execute();
    EXPECT_TRUE(released);
    EXPECT_EQ(first->buffer, third->buffer);
    EXPECT_EQ(first->texture, third->texture);
    EXPECT_FALSE(first_gate.timed_out);
    EXPECT_FALSE(second_gate.timed_out) << "Backpressure must not wait for the newer frame";
    second_gate.Open();
    graph.WaitIdle();
}

TEST_P(RenderGraphFramesTest, WaitIdleAndDestructorDrainSubmittedWork) {
    for (bool destroy : {false, true}) {
        auto graph = std::make_unique<RenderGraph>(*device, *queues, *bindings);
        QueueGate gate(*device, queues->Get(CommandType::Compute));
        std::array<std::weak_ptr<FrameResources>, 2> retained;
        for (auto& lifetime : retained) {
            auto resources = DeclareFrame(*graph);
            lifetime = resources; // The recorded pass owns the only remaining reference.
            graph->Execute();
        }
        std::atomic_bool released = false;
        std::jthread release([&] {
            std::this_thread::sleep_for(30ms);
            released = true;
            gate.Open();
        });
        if (GetParam() != Device::Type::Mock) {
            EXPECT_FALSE(retained[0].expired());
            EXPECT_FALSE(retained[1].expired());
        }
        if (destroy) graph.reset();
        else graph->WaitIdle();
        if (GetParam() != Device::Type::Mock) EXPECT_TRUE(released);
        EXPECT_TRUE(retained[0].expired());
        EXPECT_TRUE(retained[1].expired());
        EXPECT_FALSE(gate.timed_out);
        if (graph) EXPECT_GE(graph->GetTransientPoolStats().texture_count, 1u);
    }
}

TEST_P(RenderGraphFramesTest, WaitsForAllQueuesBeforeRecyclingSharedResources) {
    RenderGraph graph(*device, *queues, *bindings);
    const auto buffer = graph.Create(GPUBufferDesc{
        .size = 64, .usages = GPUBufferUsageFlags::StorageRead | GPUBufferUsageFlags::StorageWrite});
    const auto texture = graph.Create(TextureDesc{
        .width = 8, .height = 8, .format = Format::R8G8B8A8_UNORM,
        .usages = TextureUsageFlags::RenderTarget | TextureUsageFlags::CopySrc});
    auto readback = GPUBuffer::Create(*device, {.size = 256, .usages = GPUBufferUsageFlags::CopyDst | GPUBufferUsageFlags::MapRead});
    std::weak_ptr<GPUBuffer> retained = readback;
    const auto output = graph.Import(readback);
    readback.reset();
    std::unique_ptr<QueueGate> gate;
    auto graphics_done = Fence::Create(*device);
    {
        ComputePassBuilder compute(graph);
        compute.Write(buffer);
        compute.SetExecutor([](const RenderGraph&, const ComputePassNode&) {});
        compute.Finish();
        RenderPassBuilder render(graph);
        render.Read(buffer, {.element_size = 4, .element_count = 16}, PipelineStage::VertexShader);
        render.SetRenderTarget(texture, true);
        render.SetExecutor([](const RenderGraph&, const RenderPassNode&) {});
        render.Finish();
        CopyPassBuilder copy(graph);
        copy.AllowPassCulling(false);
        copy.TextureToBuffer(texture, output);
        copy.SetExecutor([&](const RenderGraph&, const CopyPassNode& pass) {
            // Earlier layers are already submitted. Stall only the final queue.
            queues->Get(CommandType::Graphics).Submit({}, {}, std::array{FenceSignalInfo{.fence = *graphics_done, .value = 1}});
            gate = std::make_unique<QueueGate>(*device, queues->Get(CommandType::Copy));
            pass.GetCmd().CopyTextureToBuffer(pass.Resolve(texture), {0, 0, 0}, {8, 8, 1}, pass.Resolve(output), 0);
        });
        copy.Finish();
    }
    ASSERT_TRUE(graph.Compile());
    graph.Execute();
    graph.ClearImportedResources();
    ASSERT_TRUE(graphics_done->Wait(1, 1s));
    graph.ReclaimCompleted();
    if (GetParam() != Device::Type::Mock) {
        EXPECT_EQ(graph.GetTransientPoolStats().buffer_count, 0u);
        EXPECT_EQ(graph.GetTransientPoolStats().texture_count, 0u);
        EXPECT_FALSE(retained.expired());
    }
    EXPECT_FALSE(gate->timed_out);
    gate->Open();
    graph.WaitIdle();
    EXPECT_TRUE(retained.expired());
    EXPECT_EQ(graph.GetTransientPoolStats().buffer_count, 1u);
    EXPECT_EQ(graph.GetTransientPoolStats().texture_count, 1u);
}

TEST_P(RenderGraphFramesTest, AsyncCopiesPreservePerFrameCpuUploads) {
    RenderGraph graph(*device, *queues, *bindings);
    std::array<std::shared_ptr<GPUBuffer>, 2> outputs;
    QueueGate gate(*device, queues->Get(CommandType::Copy));
    for (std::uint32_t frame = 0; frame < outputs.size(); ++frame) {
        outputs[frame] = GPUBuffer::Create(*device, {.size = 64, .usages = GPUBufferUsageFlags::CopyDst | GPUBufferUsageFlags::MapRead});
        const auto source = graph.Create(GPUBufferDesc{.size = 64, .usages = GPUBufferUsageFlags::CopySrc | GPUBufferUsageFlags::MapWrite});
        const auto target = graph.Import(outputs[frame]);
        {
            CopyPassBuilder copy(graph);
            copy.AllowPassCulling(false);
            copy.BufferToBuffer(source, target);
            copy.SetExecutor([=](const RenderGraph&, const CopyPassNode& pass) {
                auto& upload = pass.Resolve(source);
                if (GetParam() != Device::Type::Mock) {
                    std::fill_n(upload.Map(), 64, static_cast<std::byte>(frame + 7));
                    upload.UnMap();
                }
                pass.GetCmd().CopyBuffer(upload, 0, pass.Resolve(target), 0, 64);
            });
            copy.Finish();
        }
        ASSERT_TRUE(graph.Compile());
        graph.Execute();
        graph.ClearImportedResources();
    }
    EXPECT_FALSE(gate.timed_out);
    gate.Open();
    graph.WaitIdle();
    if (GetParam() == Device::Type::Mock) return; // Mock records no copy commands.
    for (std::uint32_t frame = 0; frame < outputs.size(); ++frame) {
        const auto* values = outputs[frame]->Map();
        for (std::size_t i = 0; i < 64; ++i) EXPECT_EQ(values[i], static_cast<std::byte>(frame + 7));
        outputs[frame]->UnMap();
    }
}

TEST_P(RenderGraphFramesTest, RecordingFailureDrainsEarlierSubmissionsAndAllowsReuse) {
    RenderGraph graph(*device, *queues, *bindings);
    const auto buffer = graph.Create(GPUBufferDesc{
        .size = 64, .usages = GPUBufferUsageFlags::StorageWrite | GPUBufferUsageFlags::CopySrc});
    const auto target = graph.Create(GPUBufferDesc{.size = 64, .usages = GPUBufferUsageFlags::CopyDst});
    auto token = std::make_shared<int>(1);
    std::weak_ptr<int> retained = token;
    {
        ComputePassBuilder producer(graph);
        producer.Write(buffer);
        producer.SetExecutor([token](const RenderGraph&, const ComputePassNode&) {});
        producer.Finish();
        CopyPassBuilder consumer(graph);
        consumer.AllowPassCulling(false);
        consumer.BufferToBuffer(buffer, target);
        consumer.SetExecutor([](const RenderGraph&, const CopyPassNode&) { throw std::runtime_error("recording failed"); });
        consumer.Finish();
    }
    token.reset();
    ASSERT_TRUE(graph.Compile());
    EXPECT_THROW(graph.Execute(), std::runtime_error);
    EXPECT_TRUE(retained.expired());
    EXPECT_EQ(graph.GetTransientPoolStats().buffer_count, 0u);
    EXPECT_NO_THROW(graph.WaitIdle());
    DeclareFrame(graph);
    EXPECT_NO_THROW(graph.Execute());
}

#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, RenderGraphFramesTest, Values(Device::Type::Mock, Device::Type::DX12, Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, RenderGraphFramesTest, Values(Device::Type::Mock, Device::Type::Vulkan));
#endif

}  // namespace hitagi::rg::test
