export module gfx.base:shader_layout;
import std;
import math;
import :bindless;

export namespace hitagi::gfx {

// Describes the raw, 32-bit storage-buffer ABI used by bindless.slang.
// Fields are typed from their CPU members; resource handles additionally name
// the shader wrapper. This is not a constant-buffer packing description.
struct ShaderField {
    std::string_view name;
    std::string_view slang_type;
    std::size_t      offset;
    std::size_t      size;
};

// Owned reflection values remain valid after the Slang program is destroyed.
struct ShaderFieldLayout {
    std::pmr::string name;
    std::size_t      offset;
    std::size_t      size;
};

struct ShaderStructLayout {
    std::pmr::string                    name;
    std::size_t                         size;
    std::size_t                         stride;
    std::pmr::vector<ShaderFieldLayout> fields;

    // Exact field coverage, with CPU sizeof as both record size and array stride.
    // ShaderField::slang_type is for generation only; validation checks bytes.
    void Validate(std::span<const ShaderField> expected, std::size_t cpu_size) const;
};

template <typename T>
constexpr auto ShaderFieldType() -> std::string_view {
    if constexpr (std::is_same_v<T, float>)
        return "float";
    else if constexpr (std::is_same_v<T, std::int32_t>)
        return "int";
    else if constexpr (std::is_same_v<T, std::uint32_t>)
        return "uint";
    else if constexpr (std::is_same_v<T, math::vec2f>)
        return "float2";
    else if constexpr (std::is_same_v<T, math::vec3f>)
        return "float3";
    else if constexpr (std::is_same_v<T, math::vec4f> || std::is_same_v<T, math::Color>)
        return "float4";
    else if constexpr (std::is_same_v<T, math::vec2i>)
        return "int2";
    else if constexpr (std::is_same_v<T, math::vec3i>)
        return "int3";
    else if constexpr (std::is_same_v<T, math::vec4i>)
        return "int4";
    else if constexpr (std::is_same_v<T, math::vec2u>)
        return "uint2";
    else if constexpr (std::is_same_v<T, math::vec3u>)
        return "uint3";
    else if constexpr (std::is_same_v<T, math::vec4u>)
        return "uint4";
    else if constexpr (std::is_same_v<T, math::mat4f>)
        return "row_major float4x4";
    else if constexpr (std::is_same_v<T, BindlessHandle>)
        return "hitagi::BindlessHandle";
    else
        static_assert(sizeof(T) == 0, "Unsupported shader storage field type");
}

template <typename T>
constexpr auto MakeShaderField(std::string_view name, std::size_t offset) -> ShaderField {
    static_assert(sizeof(T) % 4 == 0);
    return {name, ShaderFieldType<T>(), offset, sizeof(T)};
}

constexpr auto MakeShaderResourceField(std::string_view name, std::size_t offset, BindlessHandleType type) -> ShaderField {
    const std::string_view wrapper = type == BindlessHandleType::Buffer    ? "hitagi::SimpleBuffer"
                                     : type == BindlessHandleType::Texture ? "hitagi::Texture"
                                     : type == BindlessHandleType::Sampler ? "hitagi::Sampler"
                                                                           : "hitagi::BindlessHandle";
    return {name, wrapper, offset, sizeof(BindlessHandle)};
}

inline auto GenerateShaderStruct(std::string_view name, std::span<const ShaderField> fields, std::size_t size) -> std::pmr::string {
    std::pmr::string source;
    source.reserve(256);
    source += "struct ";
    source += name;
    source += " {\n";
    std::size_t                               offset  = 0;
    std::size_t                               padding = 0;
    std::pmr::unordered_set<std::string_view> names;
    for (const ShaderField& field : fields) {
        if (field.offset < offset || field.offset % 4 != 0 || field.size % 4 != 0 ||
            field.offset > size || field.size > size - field.offset ||
            field.name.empty() || !names.insert(field.name).second) {
            throw std::invalid_argument("Invalid CPU/shader storage layout");
        }
        while (offset < field.offset) {
            source += "    uint _hitagi_padding_";
            source += std::to_string(padding++);
            source += ";\n";
            offset += 4;
        }
        source += "    ";
        source += field.slang_type;
        source += ' ';
        source += field.name;
        source += ";\n";
        offset += field.size;
    }
    if (size < offset || size % 4 != 0) throw std::invalid_argument("Invalid shader storage size");
    while (offset < size) {
        source += "    uint _hitagi_padding_";
        source += std::to_string(padding++);
        source += ";\n";
        offset += 4;
    }
    source += "};\n\n";
    return source;
}

}  // namespace hitagi::gfx

namespace hitagi::gfx {
void ShaderStructLayout::Validate(std::span<const ShaderField> expected, std::size_t cpu_size) const {
    std::pmr::unordered_set<std::string_view> names;
    for (const auto& field : expected) {
        if (!names.insert(field.name).second)
            throw std::invalid_argument(std::format("Shader struct {}: duplicate CPU field {}", name, field.name));
        const auto actual = std::ranges::find(fields, field.name, &ShaderFieldLayout::name);
        if (actual == fields.end())
            throw std::invalid_argument(std::format("Shader struct {}: field {} not found", name, field.name));
        if (field.offset != actual->offset || field.size != actual->size)
            throw std::invalid_argument(std::format("Shader struct {} field {}: expected offset {} size {}, actual offset {} size {}",
                                                    name, field.name, field.offset, field.size, actual->offset, actual->size));
    }
    for (const auto& field : fields) {
        if (!names.contains(field.name))
            throw std::invalid_argument(std::format("Shader struct {}: CPU description missing field {}", name, field.name));
    }
    if (cpu_size != size || cpu_size != stride)
        throw std::invalid_argument(std::format("Shader struct {}: expected size/stride {}, actual size {} stride {}", name, cpu_size, size, stride));
}
}  // namespace hitagi::gfx
