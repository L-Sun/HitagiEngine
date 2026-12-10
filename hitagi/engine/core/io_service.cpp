module;

#include "interop/tracy_macros.hpp"

export module core:io_service;
import interop.spdlog;
import interop.tracy;

import std;

import utils;
import :buffer;

export namespace hitagi::core {

// Returns owning snapshots: callers may retain data while another thread reloads it.
class IOService {
public:
    static auto DefaultEngineAssetRoot() -> std::filesystem::path { return "hitagi/engine/assets"; }
    static auto HasMountScheme(const std::filesystem::path& path) noexcept -> bool {
        const auto generic = path.generic_string();
        const auto sep     = generic.find("://");
        return sep != std::string::npos && sep >= 2;
    }

    IOService() : m_Logger(utils::try_create_logger("IOService")) {
        m_Mounts.emplace("engine", DefaultEngineAssetRoot());
    }

    // Mount a virtual root scheme (e.g. "engine" -> "hitagi/engine/assets", "game" -> "examples/app/assets")
    // resolved when paths start with "<scheme>://".
    void Mount(std::string_view scheme, std::filesystem::path root);
    void Unmount(std::string_view scheme);
    auto ResolvePath(const std::filesystem::path& path) const -> std::filesystem::path;
    auto Exists(const std::filesystem::path& path) const -> bool;

    auto SyncOpenAndReadBinary(const std::filesystem::path& path) -> Buffer;
    void SaveString(const std::filesystem::path& path, std::string_view text);
    void SaveBuffer(const std::filesystem::path& path, const Buffer& buffer);
    void SaveBuffer(const std::filesystem::path& path, std::span<const std::byte> buffer);

private:
    auto ResolvePathLocked(const std::filesystem::path& path) const -> std::filesystem::path;

    struct CachedFile {
        std::filesystem::file_time_type modified;
        Buffer                          data;
    };
    std::shared_ptr<spdlog::logger>                       m_Logger;
    mutable std::mutex                                    m_Mutex;
    std::map<std::string, std::filesystem::path, std::less<>> m_Mounts;
    std::pmr::map<std::filesystem::path, CachedFile>      m_Cache;
};

}  // namespace hitagi::core

namespace hitagi::core {

void IOService::Mount(std::string_view scheme, std::filesystem::path root) {
    if (scheme.size() < 2) throw std::invalid_argument("Mount scheme must be at least 2 characters");
    std::scoped_lock lock(m_Mutex);
    m_Mounts.insert_or_assign(std::string(scheme), std::move(root));
}

void IOService::Unmount(std::string_view scheme) {
    std::scoped_lock lock(m_Mutex);
    if (const auto it = m_Mounts.find(scheme); it != m_Mounts.end()) m_Mounts.erase(it);
}

auto IOService::ResolvePathLocked(const std::filesystem::path& path) const -> std::filesystem::path {
    const auto generic = path.generic_string();
    const auto sep     = generic.find("://");
    if (sep == std::string::npos || sep < 2) return path;

    const std::string_view scheme(generic.data(), sep);
    const auto             it = m_Mounts.find(scheme);
    if (it == m_Mounts.end()) {
        throw std::invalid_argument(std::format("Unmounted IOService scheme: '{}://'", scheme));
    }
    std::string_view rel(generic.data() + sep + 3, generic.size() - (sep + 3));
    while (!rel.empty() && rel.front() == '/') rel.remove_prefix(1);
    return rel.empty() ? it->second : (it->second / std::filesystem::path(rel)).lexically_normal();
}

auto IOService::ResolvePath(const std::filesystem::path& path) const -> std::filesystem::path {
    std::scoped_lock lock(m_Mutex);
    return ResolvePathLocked(path);
}

auto IOService::Exists(const std::filesystem::path& path) const -> bool {
    const auto resolved = ResolvePath(path);
    std::error_code ec;
    return std::filesystem::exists(resolved, ec);
}

auto IOService::SyncOpenAndReadBinary(const std::filesystem::path& path) -> Buffer {
    std::scoped_lock lock(m_Mutex);
    const auto       key = std::filesystem::absolute(ResolvePathLocked(path)).lexically_normal();
    if (!std::filesystem::exists(key)) {
        m_Logger->warn("File does not exist: {}", key.string());
        return {};
    }
    const auto modified = std::filesystem::last_write_time(key);
    if (const auto found = m_Cache.find(key); found != m_Cache.end() && found->second.modified == modified)
        return found->second.data;
    const auto size = std::filesystem::file_size(key);
    if (size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()) ||
        size > std::numeric_limits<std::size_t>::max()) throw std::length_error("File too large");
    std::ifstream stream(key, std::ios::binary);
    Buffer        buffer(static_cast<std::size_t>(size));
    if (!stream || (size && !stream.read(reinterpret_cast<char*>(buffer.GetData()), static_cast<std::streamsize>(size))))
        throw std::runtime_error("Cannot read file: " + key.string());
    const auto [entry, inserted] = m_Cache.insert_or_assign(key, CachedFile{modified, std::move(buffer)});
    return entry->second.data;
}

void IOService::SaveString(const std::filesystem::path& path, std::string_view text) {
    SaveBuffer(path, std::as_bytes(std::span(text.data(), text.size())));
}
void IOService::SaveBuffer(const std::filesystem::path& path, const Buffer& buffer) {
    SaveBuffer(path, buffer.Span<const std::byte>());
}
void IOService::SaveBuffer(const std::filesystem::path& path, std::span<const std::byte> buffer) {
    std::scoped_lock lock(m_Mutex);
    const auto       key = std::filesystem::absolute(ResolvePathLocked(path)).lexically_normal();
    std::ofstream    stream(key, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
    stream.close();
    m_Cache.erase(key);
    if (!stream) throw std::runtime_error("Cannot write file: " + key.string());
}

}  // namespace hitagi::core
