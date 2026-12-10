export module gfx.base:shader_compiler;
#if !defined(__ANDROID__)
import interop.slang;
#endif
import interop.spdlog;
import interop.magic_enum;
import std;
import utils;
import core;
import :types;
import :gpu_resource;
import :utils;
import :shader_layout;

namespace hitagi::gfx {
#if !defined(__ANDROID__)
namespace sl = interop::slang;
template <typename T>
using SlangPtr = interop::SlangPtr<T>;
#endif

struct ShaderCompilerState {
    std::mutex mutex;
#if !defined(__ANDROID__)
    SlangPtr<sl::IGlobalSession> global;
#endif
    std::shared_ptr<spdlog::logger> logger;
    const core::IOService*          io              = nullptr;
    std::filesystem::path           precompiled_dir = core::IOService::DefaultEngineAssetRoot() / "shaders/precompiled";

    [[nodiscard]] auto ResolvePath(const std::filesystem::path& path) const -> std::filesystem::path {
        if (io) return io->ResolvePath(path);
        const auto generic = path.generic_string();
        const auto sep     = generic.find("://");
        if (sep == std::string::npos || sep < 2) return path;
        const std::string_view scheme(generic.data(), sep);
        if (scheme != "engine") {
            throw std::invalid_argument(std::format("ShaderCompiler has no IOService mounted to resolve '{}://'", scheme));
        }
        std::string_view rel(generic.data() + sep + 3, generic.size() - (sep + 3));
        while (!rel.empty() && rel.front() == '/') rel.remove_prefix(1);
        const auto root = core::IOService::DefaultEngineAssetRoot();
        return rel.empty() ? root : (root / std::filesystem::path(rel)).lexically_normal();
    }

#if !defined(__ANDROID__)
    void Check(int result, const SlangPtr<sl::IBlob>& diagnostics, std::string_view operation) const {
        std::string message;
        if (diagnostics && diagnostics->getBufferSize())
            message.assign(static_cast<const char*>(diagnostics->getBufferPointer()), diagnostics->getBufferSize());
        if (interop::SlangFailed(result))
            throw std::runtime_error(std::format("Slang {}: {}", operation, message));
        if (!message.empty())
            logger->warn("Slang {}: {}", operation, message);
    }
#endif
};
}  // namespace hitagi::gfx

export namespace hitagi::gfx {

class ShaderProgram {
public:
    ~ShaderProgram();
    ShaderProgram(const ShaderProgram&)            = delete;
    ShaderProgram& operator=(const ShaderProgram&) = delete;
    auto           Compile(
        std::string_view                  entry,
        ShaderType                        stage,
        std::span<const std::pmr::string> specialization_types = {}) const -> CompiledShader;

    auto ReflectStorageStruct(std::string_view name) const -> ShaderStructLayout;

private:
    friend class ShaderCompiler;
#if !defined(__ANDROID__)
    auto Link(
        std::string_view                  entry,
        ShaderType                        stage,
        std::span<const std::pmr::string> specialization_types) const -> SlangPtr<sl::IComponentType>;
    SlangPtr<sl::ISession>    m_Session;
    std::vector<sl::IModule*> m_Modules;
#endif
    explicit ShaderProgram(std::shared_ptr<ShaderCompilerState> state) : m_State(std::move(state)) {}
    std::shared_ptr<ShaderCompilerState> m_State;
    std::vector<std::string>             m_ModuleNames;
};

class ShaderCompiler {
public:
    explicit ShaderCompiler(std::string_view name, const core::IOService* io = nullptr);

    [[nodiscard]] bool HasLiveCompiler() const noexcept {
#if defined(__ANDROID__)
        return false;
#else
        return true;
#endif
    }

    void SetPrecompiledDir(std::filesystem::path dir);
    auto LoadProgram(const ShaderProgramDesc& desc, ShaderTarget target, bool force_optimize = false) const -> std::shared_ptr<ShaderProgram>;
    auto ReflectVertexLayout(const ShaderDesc& desc) const -> VertexLayout;

    // Deterministic filename stem for a shader entry point & specialization set.
    static auto PrecompiledKey(std::span<const std::string> module_names,
                               std::string_view entry, ShaderType stage,
                               std::span<const std::pmr::string> specialization_types) -> std::string;
    static auto PrecompiledKey(const ShaderDesc& desc) -> std::string;

    // Offline SPIR-V export (desktop) & binary loader (Android/precompiled runtime).
    void        ExportPrecompiledSpirv(const ShaderDesc& desc, const std::filesystem::path& out_dir) const;
    static auto LoadPrecompiledFile(const std::filesystem::path& path) -> CompiledShader;

private:
    std::shared_ptr<ShaderCompilerState> m_State;
};
}  // namespace hitagi::gfx

namespace hitagi::gfx {

namespace hspv {

inline constexpr std::array<char, 4> kMagic{'H', 'S', 'P', 'V'};
inline constexpr std::uint32_t       kVersion = 1;

template <typename T>
void WritePod(std::ofstream& out, const T& val) {
    out.write(reinterpret_cast<const char*>(&val), sizeof(T));
}

template <typename T>
auto ReadPod(std::ifstream& in) -> T {
    T val{};
    if (!in.read(reinterpret_cast<char*>(&val), sizeof(T)))
        throw std::runtime_error("Truncated HSPV precompiled shader file");
    return val;
}

auto SanitizeToken(std::string_view sv) -> std::string {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
            out.push_back(c);
        else
            out.push_back('_');
    }
    return out;
}

}  // namespace hspv

auto ShaderCompiler::PrecompiledKey(std::span<const std::string> module_names,
                                    std::string_view entry, ShaderType stage,
                                    std::span<const std::pmr::string> specialization_types) -> std::string {
    std::string key;
    for (std::size_t i = 0; i < module_names.size(); ++i) {
        if (i > 0) key.push_back('+');
        key += hspv::SanitizeToken(module_names[i]);
    }
    key += "__";
    key += hspv::SanitizeToken(magic_enum::enum_name(stage));
    key += "__";
    key += hspv::SanitizeToken(entry);
    for (const auto& sp : specialization_types) {
        key += "__";
        key += hspv::SanitizeToken(sp);
    }
    return key;
}

auto ShaderCompiler::PrecompiledKey(const ShaderDesc& desc) -> std::string {
    std::vector<std::string> names;
    names.reserve(desc.program.modules.size());
    for (std::size_t i = 0; i < desc.program.modules.size(); ++i) {
        const auto& m = desc.program.modules[i];
        names.push_back(m.name.empty() ? std::format("module_{}", i) : std::string(m.name));
    }
    return PrecompiledKey(names, desc.entry, desc.type, desc.specialization_types);
}

auto ShaderCompiler::LoadPrecompiledFile(const std::filesystem::path& path) -> CompiledShader {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Precompiled shader not found: " + path.string());
    const auto magic   = hspv::ReadPod<std::array<char, 4>>(in);
    const auto version = hspv::ReadPod<std::uint32_t>(in);
    if (magic != hspv::kMagic || version != hspv::kVersion)
        throw std::runtime_error("Invalid HSPV header: " + path.string());

    CompiledShader res;
    const auto     entry_len = hspv::ReadPod<std::uint32_t>(in);
    std::string    entry(entry_len, '\0');
    if (entry_len && !in.read(entry.data(), entry_len)) throw std::runtime_error("Truncated HSPV entry");
    res.entry = std::pmr::string(entry);

    res.thread_group_size = hspv::ReadPod<std::array<std::uint32_t, 3>>(in);
    const auto attr_count = hspv::ReadPod<std::uint32_t>(in);
    res.vertex_layout.reserve(attr_count);
    for (std::uint32_t i = 0; i < attr_count; ++i) {
        const auto  sem_len = hspv::ReadPod<std::uint32_t>(in);
        std::string sem(sem_len, '\0');
        if (sem_len && !in.read(sem.data(), sem_len)) throw std::runtime_error("Truncated HSPV semantic");
        const auto format       = static_cast<Format>(hspv::ReadPod<std::uint32_t>(in));
        const auto binding      = hspv::ReadPod<std::uint32_t>(in);
        const auto offset       = hspv::ReadPod<std::uint64_t>(in);
        const auto stride       = hspv::ReadPod<std::uint64_t>(in);
        const auto per_instance = hspv::ReadPod<std::uint32_t>(in) != 0;
        const auto location     = hspv::ReadPod<std::uint32_t>(in);
        res.vertex_layout.push_back({
            .semantic     = std::pmr::string(sem),
            .format       = format,
            .binding      = binding,
            .offset       = offset,
            .stride       = stride,
            .per_instance = per_instance,
            .location     = location,
        });
    }
    const auto code_size = hspv::ReadPod<std::uint64_t>(in);
    if (code_size == 0) throw std::runtime_error("Empty SPIR-V payload in HSPV: " + path.string());
    res.bytecode = core::Buffer(static_cast<std::size_t>(code_size));
    if (!in.read(reinterpret_cast<char*>(res.bytecode.GetData()), static_cast<std::streamsize>(code_size)))
        throw std::runtime_error("Truncated SPIR-V payload in HSPV: " + path.string());
    return res;
}

void ShaderCompiler::SetPrecompiledDir(std::filesystem::path dir) {
    std::scoped_lock lock(m_State->mutex);
    m_State->precompiled_dir = std::move(dir);
}

#if !defined(__ANDROID__)
auto SlangStage(ShaderType stage) {
    switch (stage) {
        case ShaderType::Vertex:
            return interop::slang_vertex;
        case ShaderType::Pixel:
            return interop::slang_fragment;
        case ShaderType::Geometry:
            return interop::slang_geometry;
        case ShaderType::Compute:
            return interop::slang_compute;
        default:
            throw std::invalid_argument("Unsupported shader stage");
    }
}

auto VertexFormat(sl::TypeReflection* type) -> Format {
    if (type->getKind() != sl::TypeReflection::Kind::Scalar && type->getKind() != sl::TypeReflection::Kind::Vector)
        throw std::invalid_argument("Vertex inputs must be scalar or vector values");
    const auto count = type->getKind() == sl::TypeReflection::Kind::Vector ? type->getColumnCount() : 1;
    if (count < 1 || count > 4) throw std::invalid_argument("Unsupported vertex input shape");
    switch (type->getScalarType()) {
        case sl::TypeReflection::ScalarType::Float32: {
            constexpr std::array formats{Format::R32_FLOAT, Format::R32G32_FLOAT, Format::R32G32B32_FLOAT, Format::R32G32B32A32_FLOAT};
            return formats[count - 1];
        }
        case sl::TypeReflection::ScalarType::Int32: {
            constexpr std::array formats{Format::R32_SINT, Format::R32G32_SINT, Format::R32G32B32_SINT, Format::R32G32B32A32_SINT};
            return formats[count - 1];
        }
        case sl::TypeReflection::ScalarType::UInt32: {
            constexpr std::array formats{Format::R32_UINT, Format::R32G32_UINT, Format::R32G32B32_UINT, Format::R32G32B32A32_UINT};
            return formats[count - 1];
        }
        default:
            throw std::invalid_argument("Unsupported vertex input scalar type");
    }
}

void ReflectVertexInput(sl::VariableLayoutReflection* variable, std::uint32_t parent_location, VertexLayout& result) {
    auto*      layout   = variable->getTypeLayout();
    const auto location = parent_location + static_cast<std::uint32_t>(variable->getOffset(sl::ParameterCategory::VaryingInput));
    if (layout->getKind() == sl::TypeReflection::Kind::Struct) {
        for (unsigned i = 0; i < layout->getFieldCount(); ++i)
            ReflectVertexInput(layout->getFieldByIndex(i), location, result);
        return;
    }
    const char* semantic = variable->getSemanticName();
    if (!semantic) return;
    std::string name(semantic);
    std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (name.starts_with("SV_")) return;
    bool input = false;
    for (unsigned i = 0; i < layout->getCategoryCount(); ++i)
        input |= layout->getCategoryByIndex(i) == sl::ParameterCategory::VaryingInput;
    if (!input) return;
    const auto format = VertexFormat(variable->getType());
    result.emplace_back(VertexAttribute{
        .semantic = std::pmr::string(std::format("{}{}", name, variable->getSemanticIndex())),
        .format   = format,
        .binding  = static_cast<std::uint32_t>(result.size()),
        .stride   = get_format_byte_size(format),
        .location = location,
    });
}
#endif

ShaderCompiler::ShaderCompiler(std::string_view name, const core::IOService* io) : m_State(std::make_shared<ShaderCompilerState>()) {
    m_State->logger = utils::try_create_logger(std::format("ShaderCompiler{}", utils::add_parentheses(name)));
    m_State->io     = io;
#if !defined(__ANDROID__)
    m_State->Check(sl::createGlobalSession(m_State->global.writeRef()), {}, "create global session");
#endif
}

auto ReadShaderFileText(const std::filesystem::path& path) -> std::string {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Shader file not found: " + path.string());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

auto ShaderCompiler::LoadProgram(const ShaderProgramDesc& desc, ShaderTarget target, bool force_optimize) const -> std::shared_ptr<ShaderProgram> {
    if (desc.modules.empty()) throw std::invalid_argument("Shader program has no modules");
    auto             program = std::shared_ptr<ShaderProgram>(new ShaderProgram(m_State));
    std::scoped_lock lock(m_State->mutex);
    for (std::size_t i = 0; i < desc.modules.size(); ++i) {
        const auto& m = desc.modules[i];
        if (!m.name.empty()) {
            program->m_ModuleNames.emplace_back(m.name);
        } else if (!m.path.empty()) {
            program->m_ModuleNames.emplace_back(m.path.stem().string());
        } else {
            program->m_ModuleNames.emplace_back(std::format("module_{}", i));
        }
    }
#if defined(__ANDROID__)
    (void)target;
    (void)force_optimize;
    return program;
#else
    // Explicit paths only: no global search-path list. Sibling imports resolve strictly inside each explicitly supplied
    // module's own parent directory; the fixed engine core ABI module (bindless.slang) is pre-loaded directly by path.
    std::vector<std::filesystem::path> resolved_paths(desc.modules.size());
    std::vector<std::string>           sibling_dirs;
    const auto                         add_dir = [&](const std::filesystem::path& p) {
        if (p.empty()) return;
        auto s = p.string();
        if (std::ranges::find(sibling_dirs, s) == sibling_dirs.end()) sibling_dirs.emplace_back(std::move(s));
    };
    for (std::size_t i = 0; i < desc.modules.size(); ++i) {
        const auto& m = desc.modules[i];
        if (!m.path.empty()) {
            resolved_paths[i] = m_State->ResolvePath(m.path);
            add_dir(resolved_paths[i].parent_path());
        } else if (m.source_code.empty()) {
            throw std::invalid_argument(std::format(
                "File shader module '{}' requires an explicit path (no implicit search paths)",
                program->m_ModuleNames[i]));
        }
    }
    std::vector<const char*> search_paths;
    search_paths.reserve(sibling_dirs.size());
    for (const auto& dir : sibling_dirs) search_paths.emplace_back(dir.c_str());

    const sl::PreprocessorMacroDesc      macro{.name = "HITAGI_SPIRV", .value = target != ShaderTarget::DXIL ? "1" : "0"};
    std::vector<sl::CompilerOptionEntry> options = {
        {.name = sl::CompilerOptionName::VulkanUseEntryPointName, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 1}},
        {.name = sl::CompilerOptionName::MatrixLayoutRow, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 1}},
    };
    if (force_optimize) {
        options.push_back({.name = sl::CompilerOptionName::Optimization, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 3}});
        options.push_back({.name = sl::CompilerOptionName::DebugInformation, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 0}});
    } else {
#ifdef HITAGI_DEBUG
        options.push_back({.name = sl::CompilerOptionName::Optimization, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 0}});
        options.push_back({.name = sl::CompilerOptionName::DebugInformation, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 1}});
#endif
    }
    if (target != ShaderTarget::DXIL)
        options.push_back({.name = sl::CompilerOptionName::BindlessSpaceIndex, .value = {.kind = sl::CompilerOptionValueKind::Int, .intValue0 = 0}});
    sl::TargetDesc target_desc{
        .format  = target == ShaderTarget::DXIL ? interop::slang_dxil : interop::slang_spirv,
        .profile = m_State->global->findProfile(target == ShaderTarget::DXIL ? "sm_6_7" : "spirv_1_5"),
    };
    sl::SessionDesc session_desc{
        .targets                  = &target_desc,
        .targetCount              = 1,
        .defaultMatrixLayoutMode  = interop::slang_row_major,
        .searchPaths              = search_paths.empty() ? nullptr : search_paths.data(),
        .searchPathCount          = static_cast<std::uint32_t>(search_paths.size()),
        .preprocessorMacros       = &macro,
        .preprocessorMacroCount   = 1,
        .compilerOptionEntries    = options.data(),
        .compilerOptionEntryCount = static_cast<std::uint32_t>(options.size()),
    };
    m_State->Check(m_State->global->createSession(session_desc, program->m_Session.writeRef()), {}, "create session");

    std::unordered_set<std::string> names;
    bool                            has_bindless_module = false;
    for (const auto& name : program->m_ModuleNames) {
        if (!names.insert(name).second) throw std::invalid_argument("Duplicate shader module name: " + name);
        if (name == "bindless") has_bindless_module = true;
    }

    // Pre-load the single fixed engine core ABI module (bindless.slang) by explicit path unless already in desc.modules.
    if (!has_bindless_module) {
        const auto bindless_path = m_State->ResolvePath("engine://shaders/core/bindless.slang");
        const auto bindless_code = ReadShaderFileText(bindless_path);
        const auto bindless_str  = bindless_path.string();
        SlangPtr<sl::IBlob> diagnostics;
        auto*               bindless_mod = program->m_Session->loadModuleFromSourceString(
            "bindless", bindless_str.c_str(), bindless_code.c_str(), diagnostics.writeRef());
        m_State->Check(bindless_mod ? 0 : -1, diagnostics, "load core module bindless");
    }

    // Pass 1: load explicit file-backed modules first so in-memory specialization modules can import them without search.
    std::vector<sl::IModule*> loaded(desc.modules.size(), nullptr);
    for (std::size_t i = 0; i < desc.modules.size(); ++i) {
        const auto& source = desc.modules[i];
        if (!source.source_code.empty()) continue;
        const auto& name     = program->m_ModuleNames[i];
        const auto  code     = ReadShaderFileText(resolved_paths[i]);
        const auto  path_str = resolved_paths[i].string();
        SlangPtr<sl::IBlob> diagnostics;
        auto*               module = program->m_Session->loadModuleFromSourceString(
            name.c_str(), path_str.c_str(), code.c_str(), diagnostics.writeRef());
        m_State->Check(module ? 0 : -1, diagnostics, "load module " + name);
        loaded[i] = module;
    }

    // Pass 2: load in-memory source modules in caller order.
    for (std::size_t i = 0; i < desc.modules.size(); ++i) {
        const auto& source = desc.modules[i];
        if (source.source_code.empty()) continue;
        const auto& name     = program->m_ModuleNames[i];
        const auto  path_str = resolved_paths[i].empty() ? (name + ".slang") : resolved_paths[i].string();
        SlangPtr<sl::IBlob> diagnostics;
        auto*               module = program->m_Session->loadModuleFromSourceString(
            name.c_str(), path_str.c_str(), source.source_code.c_str(), diagnostics.writeRef());
        m_State->Check(module ? 0 : -1, diagnostics, "load module " + name);
        loaded[i] = module;
    }

    program->m_Modules = std::move(loaded);
    return program;
#endif
}

ShaderProgram::~ShaderProgram() {
    std::scoped_lock lock(m_State->mutex);
#if !defined(__ANDROID__)
    m_Session.setNull();
#endif
}

void ShaderCompiler::ExportPrecompiledSpirv(const ShaderDesc& desc, const std::filesystem::path& out_dir) const {
#if defined(__ANDROID__)
    (void)desc;
    (void)out_dir;
    throw std::runtime_error("ExportPrecompiledSpirv is not supported on Android");
#else
    const auto program  = LoadProgram(desc.program, ShaderTarget::SPIRV, true);
    const auto compiled = program->Compile(desc.entry, desc.type, desc.specialization_types);
    std::filesystem::create_directories(out_dir);
    const auto    out_path = out_dir / (PrecompiledKey(desc) + ".hspv");
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Failed to open HSPV output: " + out_path.string());

    hspv::WritePod(out, hspv::kMagic);
    hspv::WritePod(out, hspv::kVersion);
    hspv::WritePod(out, static_cast<std::uint32_t>(compiled.entry.size()));
    out.write(compiled.entry.data(), static_cast<std::streamsize>(compiled.entry.size()));
    hspv::WritePod(out, compiled.thread_group_size);
    hspv::WritePod(out, static_cast<std::uint32_t>(compiled.vertex_layout.size()));
    for (const auto& attr : compiled.vertex_layout) {
        hspv::WritePod(out, static_cast<std::uint32_t>(attr.semantic.size()));
        out.write(attr.semantic.data(), static_cast<std::streamsize>(attr.semantic.size()));
        hspv::WritePod(out, static_cast<std::uint32_t>(attr.format));
        hspv::WritePod(out, attr.binding);
        hspv::WritePod(out, static_cast<std::uint64_t>(attr.offset));
        hspv::WritePod(out, static_cast<std::uint64_t>(attr.stride));
        hspv::WritePod(out, static_cast<std::uint32_t>(attr.per_instance ? 1u : 0u));
        hspv::WritePod(out, attr.location);
    }
    hspv::WritePod(out, static_cast<std::uint64_t>(compiled.bytecode.GetDataSize()));
    out.write(reinterpret_cast<const char*>(compiled.bytecode.GetData()), static_cast<std::streamsize>(compiled.bytecode.GetDataSize()));
    if (!out) throw std::runtime_error("Failed writing HSPV output: " + out_path.string());
#endif
}

auto ShaderCompiler::ReflectVertexLayout(const ShaderDesc& desc) const -> VertexLayout {
#if defined(__ANDROID__)
    std::scoped_lock lock(m_State->mutex);
    const auto       path = m_State->ResolvePath(m_State->precompiled_dir) / (PrecompiledKey(desc) + ".hspv");
    return LoadPrecompiledFile(path).vertex_layout;
#else
    auto reflect = [&](ShaderTarget target) {
        auto             program = LoadProgram(desc.program, target);
        std::scoped_lock lock(m_State->mutex);
        auto             linked     = program->Link(desc.entry, ShaderType::Vertex, desc.specialization_types);
        auto*            reflection = linked->getLayout()->getEntryPointByIndex(0);
        VertexLayout     layout;
        for (unsigned i = 0; i < reflection->getParameterCount(); ++i)
            ReflectVertexInput(reflection->getParameterByIndex(i), 0, layout);
        return layout;
    };
    auto spirv = reflect(ShaderTarget::SPIRV);
    auto dxil  = reflect(ShaderTarget::DXIL);
    if (!std::ranges::equal(dxil, spirv, [](const auto& a, const auto& b) {
            return a.semantic == b.semantic && a.format == b.format && a.binding == b.binding &&
                   a.offset == b.offset && a.stride == b.stride && a.per_instance == b.per_instance && a.location == b.location;
        })) throw std::invalid_argument("Pipeline vertex layout differs between DXIL and SPIR-V; supply an explicit layout");
    return spirv;
#endif
}

#if !defined(__ANDROID__)
auto ShaderProgram::Link(std::string_view entry, ShaderType stage,
                         std::span<const std::pmr::string> specialization_types) const -> SlangPtr<sl::IComponentType> {
    SlangPtr<sl::IBlob>       diagnostics;
    SlangPtr<sl::IEntryPoint> entry_point;
    const std::string         entry_name(entry);
    auto                      status = m_Modules.back()->findAndCheckEntryPoint(entry_name.c_str(), SlangStage(stage), entry_point.writeRef(), diagnostics.writeRef());
    m_State->Check(status, diagnostics, "find entry " + entry_name);
    std::vector<sl::IComponentType*> components(m_Modules.begin(), m_Modules.end());
    components.emplace_back(entry_point.get());
    SlangPtr<sl::IComponentType> composed;
    status = m_Session->createCompositeComponentType(components.data(), components.size(), composed.writeRef(), diagnostics.writeRef());
    m_State->Check(status, diagnostics, "compose " + entry_name);

    if (!specialization_types.empty()) {
        std::vector<sl::SpecializationArg> args;
        auto*                              layout = composed->getLayout();
        for (const auto& name : specialization_types) {
            auto* type = layout->findTypeByName(name.c_str());
            if (!type) throw std::invalid_argument("Unknown shader specialization type: " + std::string(name));
            args.emplace_back(sl::SpecializationArg::fromType(type));
        }
        SlangPtr<sl::IComponentType> specialized;
        status = composed->specialize(args.data(), args.size(), specialized.writeRef(), diagnostics.writeRef());
        m_State->Check(status, diagnostics, "specialize " + entry_name);
        composed = specialized;
    }

    SlangPtr<sl::IComponentType> linked;
    status = composed->link(linked.writeRef(), diagnostics.writeRef());
    m_State->Check(status, diagnostics, "link " + entry_name);
    return linked;
}
#endif

auto ShaderProgram::ReflectStorageStruct(std::string_view name) const -> ShaderStructLayout {
#if defined(__ANDROID__)
    throw std::runtime_error(std::format("Runtime Slang reflection unavailable on Android for struct {}", name));
#else
    std::scoped_lock                      lock(m_State->mutex);
    SlangPtr<sl::IBlob>                   diagnostics;
    SlangPtr<sl::IComponentType>          composed;
    std::pmr::vector<sl::IComponentType*> components(m_Modules.begin(), m_Modules.end());
    m_State->Check(m_Session->createCompositeComponentType(components.data(), components.size(), composed.writeRef(), diagnostics.writeRef()), diagnostics, "compose storage reflection");
    auto*                  reflection = composed->getLayout();
    const std::pmr::string type_name(name);
    auto*                  type = reflection->findTypeByName(type_name.c_str());
    if (!type || type->getKind() != sl::TypeReflection::Kind::Struct)
        throw std::invalid_argument(std::format("Shader struct {} not found or is not a struct", name));
    const auto pointer_name   = std::format("Ptr<{}, Access.Read, AddressSpace.Device, ScalarDataLayout>", name);
    auto*      pointer_type   = reflection->findTypeByName(pointer_name.c_str());
    auto*      pointer_layout = pointer_type ? reflection->getTypeLayout(pointer_type) : nullptr;
    auto*      layout         = pointer_layout ? pointer_layout->getElementTypeLayout() : nullptr;
    if (!layout)
        throw std::invalid_argument(std::format("Shader struct {} has no scalar storage layout", name));
    ShaderStructLayout result{.name = type_name, .size = layout->getSize(), .stride = layout->getStride()};
    for (unsigned i = 0; i < layout->getFieldCount(); ++i) {
        auto* field = layout->getFieldByIndex(i);
        result.fields.emplace_back(ShaderFieldLayout{.name = field->getName(), .offset = field->getOffset(), .size = field->getTypeLayout()->getSize()});
    }
    return result;
#endif
}

auto ShaderProgram::Compile(std::string_view entry, ShaderType stage,
                            std::span<const std::pmr::string> specialization_types) const -> CompiledShader {
    std::scoped_lock lock(m_State->mutex);
#if defined(__ANDROID__)
    const auto key  = ShaderCompiler::PrecompiledKey(m_ModuleNames, entry, stage, specialization_types);
    const auto path = m_State->ResolvePath(m_State->precompiled_dir) / (key + ".hspv");
    return ShaderCompiler::LoadPrecompiledFile(path);
#else
    const auto          linked = Link(entry, stage, specialization_types);
    const std::string   entry_name(entry);
    SlangPtr<sl::IBlob> diagnostics;
    int                 status = 0;
    SlangPtr<sl::IBlob> code;
    status = linked->getEntryPointCode(0, 0, code.writeRef(), diagnostics.writeRef());
    m_State->Check(status, diagnostics, "compile " + entry_name);
    if (!code || !code->getBufferSize()) throw std::runtime_error("Slang produced empty code for " + entry_name);
    CompiledShader result{
        .bytecode = core::Buffer(code->getBufferSize(), static_cast<const std::byte*>(code->getBufferPointer())),
        .entry    = std::pmr::string(entry),
    };
    if (stage == ShaderType::Compute) {
        sl::SlangUInt sizes[3]{};
        linked->getLayout()->getEntryPointByIndex(0)->getComputeThreadGroupSize(3, sizes);
        for (const auto size : sizes) {
            if (size == 0 || size > std::numeric_limits<std::uint32_t>::max())
                throw std::runtime_error("Compute thread-group size must be resolved and nonzero: " + entry_name);
        }
        result.thread_group_size = {static_cast<std::uint32_t>(sizes[0]), static_cast<std::uint32_t>(sizes[1]), static_cast<std::uint32_t>(sizes[2])};
    }
    if (stage == ShaderType::Vertex) {
        auto* reflection = linked->getLayout()->getEntryPointByIndex(0);
        for (unsigned i = 0; i < reflection->getParameterCount(); ++i)
            ReflectVertexInput(reflection->getParameterByIndex(i), 0, result.vertex_layout);
    }
    return result;
#endif
}
}  // namespace hitagi::gfx
