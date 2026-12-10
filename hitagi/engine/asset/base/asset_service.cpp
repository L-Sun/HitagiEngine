module asset.base;
import std;
import core;
import gfx;
import utils;
import :resource;
import :image_codec;
import :texture;
import :material;
import :mesh;
import :camera;
import :light;
import :scene;
import :motion;
import :extension;
import :cooked_binary;

namespace hitagi::asset {

auto AssetService::LoadCookedMotion(std::span<const std::byte> data, const std::filesystem::path& asset_root_path) -> std::shared_ptr<MotionDefinition> {
    auto motion = ParseCookedMotion(
        data,
        asset_root_path.empty() ? m_AssetRootPath : asset_root_path,
        [this](const std::filesystem::path& path, std::string_view name) { return AcquireTexture(path, name); },
        &m_Extensions);
    RegisterResource(motion);
    return motion;
}

void AssetService::RegisterCookedExtension(CookedExtensionCodec codec) {
    m_Extensions.Register(std::move(codec));
}

void AssetService::UnregisterCookedExtension(std::string_view type_id) {
    m_Extensions.Unregister(type_id);
}

AssetService::AssetLoadToken::AssetLoadToken()
    : m_CancelRequested(std::make_shared<std::atomic_bool>(false)) {}

void AssetService::AssetLoadToken::RequestCancel() const noexcept {
    m_CancelRequested->store(true, std::memory_order_relaxed);
}

auto AssetService::AssetLoadToken::IsCancellationRequested() const noexcept -> bool {
    return m_CancelRequested->load(std::memory_order_relaxed);
}

AssetService::AssetService(core::IOService& file_io, core::JobSystem& job_system, std::filesystem::path asset_root_path)
    : m_FileIO(file_io),
      m_JobSystem(job_system),
      m_AssetRootPath(std::move(asset_root_path)) {}

AssetService::~AssetService() {
    WaitForAsyncJobs();
    Texture::DestroyDefaultTexture();
}

auto AssetService::ImportScene(const std::filesystem::path& path, const std::filesystem::path& asset_root_path) -> std::shared_ptr<Scene> {
    if (!is_cooked_scene_path(path)) {
        throw std::runtime_error(std::format("Unsupported scene format: {}", path.string()));
    }
    return LoadCookedScene(m_FileIO.SyncOpenAndReadBinary(path), asset_root_path);
}

auto AssetService::ImportTexture(const std::filesystem::path& path) -> std::shared_ptr<Texture> {
    const auto resolved = m_FileIO.ResolvePath(path);
    const auto codec    = create_image_codec_for(resolved.extension());
    if (!codec) {
        throw std::runtime_error(std::format("Unsupported image format: {}", resolved.string()));
    }

    const auto key = resolved.lexically_normal();
    {
        std::scoped_lock lock(m_AssetsMutex);
        if (const auto iter = m_Registry.textures_by_path.find(key); iter != m_Registry.textures_by_path.end()) {
            if (auto texture = iter->second.lock()) return texture;
        }
    }

    auto image   = codec->DecodeImageData(m_FileIO.SyncOpenAndReadBinary(key));
    auto texture = image ? std::make_shared<Texture>(std::move(image), key.string(), key) : nullptr;
    AddTexture(texture);
    return texture;
}

auto AssetService::ImportMaterial(const std::filesystem::path& path) -> std::shared_ptr<Material> {
    return LoadCookedMaterial(m_FileIO.SyncOpenAndReadBinary(path));
}

auto AssetService::LoadCookedMaterial(std::span<const std::byte> data, const std::filesystem::path& asset_root_path) -> std::shared_ptr<Material> {
    auto material = ParseCookedMaterial(
        data,
        asset_root_path.empty() ? m_AssetRootPath : asset_root_path,
        [this](const std::filesystem::path& path, std::string_view name) { return AcquireTexture(path, name); },
        &m_Extensions);
    AddMaterial(material);
    return material;
}

auto AssetService::LoadCookedMaterial(const core::Buffer& data, const std::filesystem::path& asset_root_path) -> std::shared_ptr<Material> {
    return LoadCookedMaterial(data.Span<const std::byte>(), asset_root_path);
}

auto AssetService::LoadCookedScene(std::span<const std::byte> data, const std::filesystem::path& asset_root_path) -> std::shared_ptr<Scene> {
    auto scene = ParseCookedScene(
        data,
        asset_root_path.empty() ? m_AssetRootPath : asset_root_path,
        m_JobSystem,
        [this](const std::filesystem::path& path, std::string_view name) { return AcquireTexture(path, name); },
        &m_Extensions);
    AddScene(scene);
    return scene;
}

auto AssetService::LoadCookedScene(const core::Buffer& data, const std::filesystem::path& asset_root_path) -> std::shared_ptr<Scene> {
    return LoadCookedScene(data.Span<const std::byte>(), asset_root_path);
}

auto AssetService::ImportTextureAsync(const std::filesystem::path& path, AssetLoadToken token) -> AssetLoadJob<std::shared_ptr<Texture>> {
    auto promise = std::make_shared<std::promise<std::shared_ptr<Texture>>>();
    auto future  = promise->get_future().share();

    auto completion = m_JobSystem.Submit([this, path, token, promise] {
                                     try {
                                         if (token.IsCancellationRequested()) {
                                             promise->set_value(nullptr);
                                             return;
                                         }

                                         auto texture = ImportTexture(path);
                                         promise->set_value(token.IsCancellationRequested() ? nullptr : std::move(texture));
                                     } catch (...) {
                                         promise->set_exception(std::current_exception());
                                     }
                                 })
                          .share();
    TrackAsyncJob(std::move(completion));

    return {.future = std::move(future), .token = std::move(token)};
}

void AssetService::RegisterResource(const std::shared_ptr<Resource>& resource) {
    // Caller holds m_AssetsMutex.
    std::erase_if(m_Registry.resources_by_uuid, [](const auto& entry) { return entry.second.expired(); });
    m_Registry.resources_by_uuid.insert_or_assign(resource->GetUUID(), resource);
}

void AssetService::AddScene(const std::shared_ptr<Scene>& scene) {
    if (!scene) return;
    std::scoped_lock lock(m_AssetsMutex);
    RegisterResource(scene);
}

void AssetService::AddTexture(std::shared_ptr<Texture> texture) {
    if (!texture) return;
    std::scoped_lock lock(m_AssetsMutex);
    if (!texture->GetPath().empty()) {
        m_Registry.textures_by_path.insert_or_assign(texture->GetPath().lexically_normal(), texture);
    }
    RegisterResource(texture);
}

void AssetService::AddMaterial(std::shared_ptr<Material> material) {
    if (!material) return;
    std::scoped_lock lock(m_AssetsMutex);
    if (!material->GetName().empty()) {
        std::erase_if(m_Registry.materials_by_name, [](const auto& entry) { return entry.second.expired(); });
        m_Registry.materials_by_name.insert_or_assign(std::pmr::string(material->GetName()), material);
    }
    RegisterResource(material);
}

auto AssetService::AcquireTexture(const std::filesystem::path& path, std::string_view name) -> std::shared_ptr<Texture> {
    if (path.empty()) return nullptr;
    const auto key = m_FileIO.ResolvePath(path).lexically_normal();

    std::scoped_lock lock(m_AssetsMutex);
    if (const auto iter = m_Registry.textures_by_path.find(key); iter != m_Registry.textures_by_path.end()) {
        if (auto texture = iter->second.lock()) return texture;
        m_Registry.textures_by_path.erase(iter);
    }

    auto texture = std::make_shared<Texture>(key, MakeFileImageLoader(m_FileIO, key), name, m_JobSystem.MakeSubmitter());
    m_Registry.textures_by_path.insert_or_assign(key, texture);
    RegisterResource(texture);
    return texture;
}

auto AssetService::GetMaterial(std::string_view name) -> std::shared_ptr<Material> {
    std::scoped_lock lock(m_AssetsMutex);
    const auto       iter = m_Registry.materials_by_name.find(name);
    return iter == m_Registry.materials_by_name.end() ? nullptr : iter->second.lock();
}

auto AssetService::FindResource(const utils::UUID& uuid) -> std::shared_ptr<Resource> {
    std::scoped_lock lock(m_AssetsMutex);
    const auto       iter = m_Registry.resources_by_uuid.find(uuid);
    return iter == m_Registry.resources_by_uuid.end() ? nullptr : iter->second.lock();
}

void AssetService::UnloadScene(const std::shared_ptr<Scene>& scene) {
    if (!scene) return;
    scene->Unload();
    std::scoped_lock lock(m_AssetsMutex);
    m_Registry.resources_by_uuid.erase(scene->GetUUID());
}

void AssetService::TrackAsyncJob(std::shared_future<void> completion) {
    std::scoped_lock lock(m_AsyncJobsMutex);
    std::erase_if(m_AsyncJobs, [](const auto& job) {
        return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    m_AsyncJobs.emplace_back(std::move(completion));
}

void AssetService::WaitForAsyncJobs() noexcept {
    std::pmr::vector<std::shared_future<void>> jobs;
    {
        std::scoped_lock lock(m_AsyncJobsMutex);
        jobs = std::move(m_AsyncJobs);
        m_AsyncJobs.clear();
    }
    for (const auto& job : jobs) {
        if (job.valid()) job.wait();
    }
}

}  // namespace hitagi::asset
