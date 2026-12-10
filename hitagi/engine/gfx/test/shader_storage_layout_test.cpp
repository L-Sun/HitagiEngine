#include <cstddef>
#include "test_macros.hpp"
import interop.gtest;
import std;
import gfx;
import math;
import utils;

using namespace hitagi;

TEST(ShaderLayoutTest, ReflectsScalarStorageFieldsAndOwnsResults) {
    struct Record {
        float                      value;
        math::vec3f                direction;
        math::mat4f                transform;
        std::array<math::vec2f, 2> samples;
    };
    const std::array fields{
        gfx::MakeShaderField<float>("value", offsetof(Record, value)),
        gfx::MakeShaderField<math::vec3f>("direction", offsetof(Record, direction)),
        gfx::MakeShaderField<math::mat4f>("transform", offsetof(Record, transform)),
        gfx::ShaderField{.name = "samples", .offset = offsetof(Record, samples), .size = sizeof(Record::samples)},
    };
    for (const auto target : {gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal}) {
        gfx::ShaderStructLayout layout;
        {
            gfx::ShaderCompiler compiler("Storage reflection");
            const auto          program = compiler.LoadProgram({.modules = {{.source_code = R"(
                struct Record {
                    float value;
                    float3 direction;
                    row_major float4x4 transform;
                    float2 samples[2];
                };
            )"}}},
                                                               target);
            layout                      = program->ReflectStorageStruct("Record");
            EXPECT_THROW(program->ReflectStorageStruct("MissingRecord"), std::invalid_argument);
            EXPECT_THROW(program->ReflectStorageStruct("float"), std::invalid_argument);
        }
        ASSERT_EQ(layout.fields.size(), fields.size());
        EXPECT_NO_THROW(layout.Validate(fields, sizeof(Record)));
        EXPECT_EQ(layout.size, sizeof(Record));
        EXPECT_EQ(layout.stride, sizeof(Record));
        EXPECT_EQ(layout.fields[1].offset, 4u);
        EXPECT_EQ(layout.fields[1].size, 12u);
    }
}

TEST(ShaderLayoutTest, RejectsMismatchMissingAndDuplicateFieldsWithDiagnostics) {
    gfx::ShaderCompiler compiler("Storage diagnostics");
    const auto          program = compiler.LoadProgram({.modules = {{.source_code = "struct Record { float first; float second; };"}}}, gfx::ShaderTarget::SPIRV);
    const auto          layout  = program->ReflectStorageStruct("Record");
    const std::array    fields{gfx::MakeShaderField<float>("first", 0), gfx::MakeShaderField<float>("second", 4)};
    auto                expect_error = [&](std::span<const gfx::ShaderField> expected, std::size_t size, std::string_view text) {
        try {
            layout.Validate(expected, size);
            FAIL() << "Expected layout rejection";
        } catch (const std::invalid_argument& error) {
            EXPECT_NE(std::string_view(error.what()).find("Record"), std::string_view::npos);
            EXPECT_NE(std::string_view(error.what()).find(text), std::string_view::npos) << error.what();
        }
    };
    auto invalid      = fields;
    invalid[1].offset = 8;
    expect_error(invalid, 8, "field second: expected offset 8 size 4, actual offset 4 size 4");
    invalid         = fields;
    invalid[1].size = 8;
    expect_error(invalid, 8, "field second: expected offset 4 size 8, actual offset 4 size 4");
    invalid         = fields;
    invalid[1].name = "absent";
    expect_error(invalid, 8, "field absent not found");
    invalid[1].name = "first";
    expect_error(invalid, 8, "duplicate CPU field first");
    expect_error(std::span(fields).first(1), 8, "CPU description missing field second");
    expect_error(fields, 12, "expected size/stride 12, actual size 8 stride 8");
}

TEST(ShaderLayoutTest, BindlessHandleAndMetadataMatchShaderRecords) {
    const std::array handle_fields{
        gfx::MakeShaderField<std::uint32_t>("index", offsetof(gfx::BindlessHandle, index)),
        gfx::ShaderField{.name = "type", .offset = offsetof(gfx::BindlessHandle, type), .size = sizeof(gfx::BindlessHandle::type)},
        gfx::MakeShaderField<std::uint32_t>("writeable", offsetof(gfx::BindlessHandle, writable)),
        gfx::MakeShaderField<std::uint32_t>("version", offsetof(gfx::BindlessHandle, version)),
    };
    const std::array meta_fields{
        gfx::MakeShaderField<gfx::BindlessHandle>("handle", offsetof(gfx::BindlessMetaInfo, handle)),
        gfx::MakeShaderField<std::uint32_t>("record_index", offsetof(gfx::BindlessMetaInfo, record_index)),
        gfx::MakeShaderField<std::uint32_t>("record_stride", offsetof(gfx::BindlessMetaInfo, record_stride)),
    };
    gfx::ShaderCompiler compiler("Bindless record ABI");
    for (const auto target : {gfx::ShaderTarget::DXIL, gfx::ShaderTarget::SPIRV, gfx::ShaderTarget::Metal}) {
        const auto program = compiler.LoadProgram({.modules = {{.name = "bindless", .path = "engine://shaders/core/bindless.slang"}}}, target);
        EXPECT_NO_THROW(program->ReflectStorageStruct("hitagi::BindlessHandle").Validate(handle_fields, sizeof(gfx::BindlessHandle)));
        EXPECT_NO_THROW(program->ReflectStorageStruct("hitagi::BindlessMetaInfo").Validate(meta_fields, sizeof(gfx::BindlessMetaInfo)));
    }
}

class ShaderStorageGpuTest : public testing::TestWithParam<gfx::Device::Type> {};
#ifdef _WIN32
INSTANTIATE_TEST_SUITE_P(Backends, ShaderStorageGpuTest, testing::Values(gfx::Device::Type::DX12, gfx::Device::Type::Vulkan));
#elif defined(__APPLE__)
INSTANTIATE_TEST_SUITE_P(Backends, ShaderStorageGpuTest, testing::Values(gfx::Device::Type::Metal, gfx::Device::Type::Vulkan));
#else
INSTANTIATE_TEST_SUITE_P(Backends, ShaderStorageGpuTest, testing::Values(gfx::Device::Type::Vulkan));
#endif

TEST_P(ShaderStorageGpuTest, ReflectionMatchesByteAddressBufferLoadsAndArrayStride) {
    using namespace gfx;
    auto                    device = create_device(GetParam(), "Storage ABI readback");
    CommandQueues           queues(*device);
    auto                    bindings = BindlessUtils::Create(*device);
    ShaderCompiler          compiler("Storage ABI readback");
    const ShaderProgramDesc desc{.modules = {{.source_code = R"(
        import bindless;
        struct Record {
            float value;
            float3 direction;
            row_major float4x4 transform;
            float2 samples[2];
        };
        struct Arguments { hitagi::SimpleBuffer input; hitagi::RWSimpleBuffer output; };
        [numthreads(1, 1, 1)]
        void main(uint3 id : SV_DispatchThreadID) {
            Arguments args = hitagi::load_bindless<Arguments>();
            Record record = args.input.load<Record>(id.x * sizeof(Record));
            uint base = id.x * 96;
            args.output.store<float>(record.value, base);
            for (uint c = 0; c < 3; ++c)
                args.output.store<float>(record.direction[c], base + (1 + c) * 4);
            for (uint r = 0; r < 4; ++r)
                for (uint c = 0; c < 4; ++c)
                    args.output.store<float>(record.transform[r][c], base + (4 + r * 4 + c) * 4);
            for (uint r = 0; r < 2; ++r)
                for (uint c = 0; c < 2; ++c)
                    args.output.store<float>(record.samples[r][c], base + (20 + r * 2 + c) * 4);
        }
    )"}}};
    const auto              target = GetParam() == Device::Type::DX12 ? ShaderTarget::DXIL : GetParam() == Device::Type::Metal ? ShaderTarget::Metal
                                                                                                                               : ShaderTarget::SPIRV;
    const auto              layout = compiler.LoadProgram(desc, target)->ReflectStorageStruct("Record");
    ASSERT_EQ(layout.size, 96u);
    ASSERT_EQ(layout.stride, 96u);
    ASSERT_EQ(layout.fields[1].offset, 4u);
    // Unique values expose vector packing, matrix transposition, array packing,
    // and the stride used to load the second record.
    std::array<float, 48> values;
    std::iota(values.begin(), values.end(), 1.0f);
    auto input  = GPUBuffer::Create(*device, {.size = sizeof(values), .usages = GPUBufferUsageFlags::StorageRead | GPUBufferUsageFlags::MapWrite}, std::as_bytes(std::span(values)));
    auto output = GPUBuffer::Create(*device, {.size = sizeof(values), .usages = GPUBufferUsageFlags::StorageWrite | GPUBufferUsageFlags::CopySrc});
    struct Arguments {
        BindlessHandle input;
        BindlessHandle output;
    };
    auto                   arguments = GPUBuffer::Create(*device, {.size = sizeof(Arguments), .usages = GPUBufferUsageFlags::StorageRead | GPUBufferUsageFlags::MapWrite});
    auto                   shader    = Shader::Create(*device, compiler, {.type = ShaderType::Compute, .entry = "main", .program = desc});
    auto                   pipeline  = ComputePipeline::Create(*device, *bindings, {}, shader);
    rg::RenderGraph        graph(*device, queues, *bindings);
    const auto             input_handle    = graph.Import(input);
    const auto             output_handle   = graph.Import(output);
    const auto             argument_handle = graph.Import(arguments);
    rg::ComputePassBuilder builder(graph);
    builder.AllowPassCulling(false);
    const auto input_access    = builder.Read(input_handle, {.element_size = layout.size, .element_count = 2, .element_stride = layout.stride});
    const auto output_access   = builder.Write(output_handle, {.element_size = sizeof(float), .element_count = values.size()});
    const auto argument_access = builder.Read(argument_handle, {.element_size = sizeof(Arguments), .element_count = 1});
    builder.SetExecutor([&](const rg::RenderGraph&, const rg::ComputePassNode& pass) {
        {
            auto data    = pass.Resolve(argument_access).GetMappedSpan<Arguments>();
            data.front() = {.input = pass.Resolve(input_access).GetBindlessHandle(), .output = pass.Resolve(output_access).GetBindlessHandle()};
        }
        auto& cmd = pass.GetCmd();
        cmd.SetPipeline(*pipeline);
        cmd.PushBindlessMetaInfo({.handle = pass.Resolve(argument_access).GetBindlessHandle()});
        cmd.Dispatch({2, 1, 1});
        cmd.ResourceBarrier({}, std::array{output->Transition(BarrierAccess::CopySrc, PipelineStage::Copy)});
    });
    builder.Finish();
    ASSERT_TRUE(graph.Compile());
    graph.Execute();
    queues.WaitIdle();
    auto readback = GPUBuffer::Create(*device, {.size = sizeof(values), .usages = GPUBufferUsageFlags::CopyDst | GPUBufferUsageFlags::MapRead});
    auto copy     = CopyCommandContext::Create(*device, queues);
    copy->Begin();
    copy->ResourceBarrier({}, std::array{output->Transition(BarrierAccess::CopySrc, PipelineStage::Copy), readback->Transition(BarrierAccess::CopyDst, PipelineStage::Copy)});
    copy->CopyBuffer(*output, 0, *readback, 0, sizeof(values));
    copy->End();
    auto& queue = queues.Get(CommandType::Copy);
    queue.Submit({{*copy}});
    queue.WaitIdle();
    const auto view   = GPUBufferView::Create(*device, *bindings, {.buffer = readback, .element_size = sizeof(float), .element_count = values.size()});
    auto       result = view->GetMappedSpan<const float>();
    ASSERT_EQ(result.size(), values.size());
    for (std::size_t i = 0; i < values.size(); ++i)
        EXPECT_FLOAT_EQ(result[i], values[i]) << "word " << i;
}
