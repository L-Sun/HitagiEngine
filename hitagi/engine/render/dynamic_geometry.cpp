export module render:dynamic_geometry;
import std;
import gfx;
import utils;

export namespace hitagi::render {

struct DynamicGeometryRange {
    gfx::PrimitiveTopology topology    = gfx::PrimitiveTopology::TriangleList;
    std::uint32_t          first_index = 0;
    std::uint32_t          index_count = 0;
};

struct DynamicGeometryFrame {
    // One packed vertex/index allocation. Declare both ReadAsVertices and
    // ReadAsIndices in the consumer; SetIndexBuffer uses index_byte_offset.
    rg::GPUBufferHandle                    buffer;
    std::size_t                            index_byte_offset = 0;
    std::size_t                            vertex_stride     = 0;
    std::pmr::vector<DynamicGeometryRange> ranges;
};

// Vertex is the caller's interleaved vertex-input record, independent of a
// material or shading model. The consumer supplies the matching vertex layout.
// CPU capacity survives Reset. Upload snapshots the data, so the builder may
// be reset or destroyed before graph execution. Graph resources are frame-local
// and are retained/recycled by the graph through completion, never by this CPU builder.
template <typename Vertex>
    requires(std::is_trivially_copyable_v<Vertex> && std::is_standard_layout_v<Vertex>)
class DynamicGeometryStream {
public:
    auto Vertices() const noexcept -> std::span<const Vertex> { return m_Vertices; }
    auto Indices() const noexcept -> std::span<const std::uint32_t> { return m_Indices; }
    auto Ranges() const noexcept -> std::span<const DynamicGeometryRange> { return m_Ranges; }
    void Reset() noexcept {
        m_Vertices.clear();
        m_Indices.clear();
        m_Ranges.clear();
    }

    auto Append(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                gfx::PrimitiveTopology topology = gfx::PrimitiveTopology::TriangleList) -> DynamicGeometryRange {
        const auto primitive_size = topology == gfx::PrimitiveTopology::TriangleList ? 3u : topology == gfx::PrimitiveTopology::LineList ? 2u
                                                                                                                                         : 0u;
        if (!primitive_size || indices.size() % primitive_size || vertices.empty() != indices.empty())
            throw std::invalid_argument("Dynamic geometry requires complete triangle or line primitives");
        if (vertices.empty()) return {.topology = topology};
        constexpr auto limit = std::numeric_limits<std::uint32_t>::max();
        if (vertices.size() > limit - m_Vertices.size() || indices.size() > limit - m_Indices.size())
            throw std::length_error("Dynamic geometry exceeds 32-bit draw limits");
        for (auto index : indices)
            if (index >= vertices.size()) throw std::out_of_range("Dynamic geometry vertex index");
        // Reject views of this builder before reserve invalidates them. Primitive
        // helpers copy their arguments and remain safe with existing vertices.
        const auto overlaps = [](auto input, auto stored) {
            const std::less<const void*> before;
            return !stored.empty() && before(input.data(), stored.data() + stored.size()) &&
                   before(stored.data(), input.data() + input.size());
        };
        if (overlaps(vertices, Vertices()) || overlaps(indices, Indices()))
            throw std::invalid_argument("Dynamic geometry append must not alias the builder");
        // Reserve before mutation; malformed input or allocation failure leaves
        // the accumulated geometry and ranges intact.
        const auto reserve = [](auto& values, std::size_t required) {
            if (required > values.capacity())
                values.reserve(std::max(required, values.capacity() + values.capacity() / 2 + 1));
        };
        reserve(m_Vertices, m_Vertices.size() + vertices.size());
        reserve(m_Indices, m_Indices.size() + indices.size());
        reserve(m_Ranges, m_Ranges.size() + 1);
        const auto                 base = static_cast<std::uint32_t>(m_Vertices.size());
        const DynamicGeometryRange range{.topology    = topology,
                                         .first_index = static_cast<std::uint32_t>(m_Indices.size()),
                                         .index_count = static_cast<std::uint32_t>(indices.size())};
        m_Vertices.insert(m_Vertices.end(), vertices.begin(), vertices.end());
        for (auto index : indices) m_Indices.push_back(base + index);
        m_Ranges.push_back(range);
        return range;
    }

    auto AddTriangle(const Vertex& a, const Vertex& b, const Vertex& c) -> DynamicGeometryRange {
        const std::array                       vertices{a, b, c};
        constexpr std::array<std::uint32_t, 3> indices{0, 1, 2};
        return Append(vertices, indices);
    }
    auto AddQuad(const Vertex& a, const Vertex& b, const Vertex& c, const Vertex& d) -> DynamicGeometryRange {
        const std::array                       vertices{a, b, c, d};
        constexpr std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
        return Append(vertices, indices);
    }
    auto AddLine(const Vertex& a, const Vertex& b) -> DynamicGeometryRange {
        const std::array                       vertices{a, b};
        constexpr std::array<std::uint32_t, 2> indices{0, 1};
        return Append(vertices, indices, gfx::PrimitiveTopology::LineList);
    }
    // Pairs are left/right samples along the trail. Adjacent pairs share vertices.
    auto AddRibbon(std::span<const Vertex> pairs) -> DynamicGeometryRange {
        if (pairs.empty()) return {};
        if (pairs.size() < 4 || pairs.size() % 2)
            throw std::invalid_argument("A ribbon requires at least two left/right pairs");
        const auto segments = pairs.size() / 2 - 1;
        if (segments > (std::numeric_limits<std::uint32_t>::max() - m_Indices.size()) / 6 ||
            pairs.size() > std::numeric_limits<std::uint32_t>::max() - m_Vertices.size())
            throw std::length_error("Dynamic ribbon exceeds 32-bit draw limits");
        std::pmr::vector<std::uint32_t> indices;
        indices.reserve(segments * 6);
        for (std::uint32_t i = 0; i < pairs.size() - 2; i += 2)
            indices.insert(indices.end(), {i, i + 1, i + 3, i, i + 3, i + 2});
        return Append(pairs, indices);
    }

    auto Upload(rg::RenderGraph& graph) const -> DynamicGeometryFrame {
        if (m_Indices.empty()) return {};
        const auto vertex_bytes = std::as_bytes(Vertices());
        const auto index_bytes  = std::as_bytes(Indices());
        const auto index_offset = (vertex_bytes.size() + 3) & ~std::size_t(3);
        if (index_offset < vertex_bytes.size() || index_bytes.size() > std::numeric_limits<std::size_t>::max() - index_offset)
            throw std::length_error("Dynamic geometry byte size overflow");
        std::pmr::vector<std::byte> bytes(index_offset + index_bytes.size());
        std::ranges::copy(vertex_bytes, bytes.begin());
        std::ranges::copy(index_bytes, bytes.begin() + index_offset);
        const auto          upload = graph.Create({.name = "DynamicGeometryUpload", .size = bytes.size(), .usages = gfx::GPUBufferUsageFlags::MapWrite | gfx::GPUBufferUsageFlags::CopySrc});
        const auto          buffer = graph.Create({.name = "DynamicGeometry", .size = bytes.size(), .usages = gfx::GPUBufferUsageFlags::Vertex | gfx::GPUBufferUsageFlags::Index | gfx::GPUBufferUsageFlags::CopyDst});
        rg::CopyPassBuilder builder(graph);
        builder.SetName("DynamicGeometryUpload");
        builder.BufferToBuffer(upload, buffer);
        builder.SetExecutor([upload, buffer, bytes = std::move(bytes)](const rg::RenderGraph&, const rg::CopyPassNode& pass) {
            auto& source = pass.Resolve(upload);
            std::memcpy(source.Map(), bytes.data(), bytes.size());
            source.UnMap();
            pass.GetCmd().CopyBuffer(source, 0, pass.Resolve(buffer), 0, bytes.size());
        });
        builder.Finish();
        return {.buffer = buffer, .index_byte_offset = index_offset, .vertex_stride = sizeof(Vertex), .ranges = m_Ranges};
    }

private:
    std::pmr::vector<Vertex>               m_Vertices;
    std::pmr::vector<std::uint32_t>        m_Indices;
    std::pmr::vector<DynamicGeometryRange> m_Ranges;
};

}  // namespace hitagi::render
