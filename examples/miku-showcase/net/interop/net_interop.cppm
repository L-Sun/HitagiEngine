module;

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <jni.h>
#endif
#endif

export module miku_net.interop;

import std;

export namespace hitagi::examples::miku::net_interop {

#if defined(_WIN32)
using SocketHandle                              = ::SOCKET;
inline constexpr SocketHandle kInvalidSocket    = INVALID_SOCKET;
#else
using SocketHandle                              = int;
inline constexpr SocketHandle kInvalidSocket    = -1;
#endif

inline bool EnsureSocketsInitialized() noexcept {
#if defined(_WIN32)
    static const bool ok = [] {
        ::WSADATA data{};
        return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

inline void CloseSocket(SocketHandle sock) noexcept {
    if (sock == kInvalidSocket) return;
#if defined(_WIN32)
    ::closesocket(sock);
#else
    ::close(sock);
#endif
}

inline void SetSocketTimeouts(SocketHandle sock, int timeout_ms) noexcept {
    if (sock == kInvalidSocket || timeout_ms <= 0) return;
#if defined(_WIN32)
    const ::DWORD tv = static_cast<::DWORD>(timeout_ms);
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
    ::timeval tv{};
    tv.tv_sec  = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

inline void SetTcpNoDelay(SocketHandle sock) noexcept {
    if (sock == kInvalidSocket) return;
    int flag = 1;
    ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&flag), sizeof(flag));
}

inline auto ConnectTcp(const std::string& host, std::uint16_t port, int timeout_ms = 15000) -> SocketHandle {
    if (!EnsureSocketsInitialized()) return kInvalidSocket;
    ::addrinfo hints{};
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    ::addrinfo*       result   = nullptr;
    const std::string port_str = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &result) != 0 || !result) {
        return kInvalidSocket;
    }

    SocketHandle sock = kInvalidSocket;
    for (::addrinfo* ptr = result; ptr != nullptr; ptr = ptr->ai_next) {
        sock = ::socket(ptr->ai_family, ptr->ai_socktype, ptr->ai_protocol);
        if (sock == kInvalidSocket) continue;
        SetSocketTimeouts(sock, timeout_ms);
        if (::connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen)) == 0) {
            SetTcpNoDelay(sock);
            break;
        }
        CloseSocket(sock);
        sock = kInvalidSocket;
    }
    ::freeaddrinfo(result);
    return sock;
}

inline auto ListenTcp(const std::string& bind_host, std::uint16_t port, int backlog = 16) -> SocketHandle {
    if (!EnsureSocketsInitialized()) return kInvalidSocket;
    ::addrinfo hints{};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags    = AI_PASSIVE;

    ::addrinfo*       result   = nullptr;
    const std::string port_str = std::to_string(port);
    const char*       node     = (bind_host.empty() || bind_host == "0.0.0.0") ? nullptr : bind_host.c_str();
    if (::getaddrinfo(node, port_str.c_str(), &hints, &result) != 0 || !result) {
        return kInvalidSocket;
    }

    SocketHandle sock = kInvalidSocket;
    for (::addrinfo* ptr = result; ptr != nullptr; ptr = ptr->ai_next) {
        sock = ::socket(ptr->ai_family, ptr->ai_socktype, ptr->ai_protocol);
        if (sock == kInvalidSocket) continue;
        int reuse = 1;
        ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
        if (::bind(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen)) == 0 && ::listen(sock, backlog) == 0) {
            break;
        }
        CloseSocket(sock);
        sock = kInvalidSocket;
    }
    ::freeaddrinfo(result);
    return sock;
}

inline auto AcceptTcp(SocketHandle listen_sock, int client_timeout_ms = 60000) -> SocketHandle {
    if (listen_sock == kInvalidSocket) return kInvalidSocket;
    ::sockaddr_storage addr{};
    ::socklen_t        addr_len = sizeof(addr);
    SocketHandle       client   = ::accept(listen_sock, reinterpret_cast<::sockaddr*>(&addr), &addr_len);
    if (client != kInvalidSocket) {
        SetSocketTimeouts(client, client_timeout_ms);
        SetTcpNoDelay(client);
    }
    return client;
}

inline bool SendAll(SocketHandle sock, std::span<const std::byte> data) noexcept {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const std::size_t remain = data.size() - sent;
        const int         chunk  = static_cast<int>(std::min<std::size_t>(remain, 65536));
        const auto        n      = ::send(sock, reinterpret_cast<const char*>(data.data() + sent), chunk, 0);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

inline auto RecvSome(SocketHandle sock, std::span<std::byte> buf) noexcept -> std::ptrdiff_t {
    if (buf.empty()) return 0;
    return static_cast<std::ptrdiff_t>(
        ::recv(sock, reinterpret_cast<char*>(buf.data()), static_cast<int>(std::min<std::size_t>(buf.size(), 65536)), 0));
}

struct HttpResponse {
    int                    status = 0;
    std::vector<std::byte> body;
    std::string            error;
};

namespace detail {
inline std::atomic<void*> g_AndroidJavaVm{nullptr};
}  // namespace detail

inline void SetAndroidJavaVm(void* java_vm) noexcept {
    detail::g_AndroidJavaVm.store(java_vm, std::memory_order_release);
}

inline void SetAndroidActivity(void* java_vm, void* activity_obj) noexcept {
    (void)activity_obj;
    detail::g_AndroidJavaVm.store(java_vm, std::memory_order_release);
}

inline auto SendHttpsRequest(
    const std::string&         host,
    std::uint16_t              port,
    std::string_view           method,
    std::string_view           path,
    std::string_view           content_type,
    std::string_view           auth_token,
    std::span<const std::byte> body,
    int                        timeout_ms = 20000) -> HttpResponse {
    HttpResponse resp;
#if defined(_WIN32)
    const auto to_wide = [](std::string_view s) -> std::wstring {
        if (s.empty()) return {};
        const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0) return {};
        std::wstring out(static_cast<std::size_t>(n), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
        return out;
    };

    struct WinHttpGuard {
        ::HINTERNET h = nullptr;
        ~WinHttpGuard() {
            if (h) ::WinHttpCloseHandle(h);
        }
    };

    WinHttpGuard session{::WinHttpOpen(L"HitagiMiku/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h) {
        resp.error = std::format("WinHttpOpen failed ({})", ::GetLastError());
        return resp;
    }
    ::WinHttpSetTimeouts(session.h, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    const std::wstring w_host = to_wide(host);
    WinHttpGuard       conn{::WinHttpConnect(session.h, w_host.c_str(), port, 0)};
    if (!conn.h) {
        resp.error = std::format("WinHttpConnect failed ({})", ::GetLastError());
        return resp;
    }

    const std::wstring w_method = to_wide(method);
    const std::wstring w_path   = to_wide(path);
    WinHttpGuard       req{::WinHttpOpenRequest(conn.h, w_method.c_str(), w_path.c_str(), nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!req.h) {
        resp.error = std::format("WinHttpOpenRequest failed ({})", ::GetLastError());
        return resp;
    }

    std::wstring hdrs;
    if (!content_type.empty()) {
        hdrs += L"Content-Type: " + to_wide(content_type) + L"\r\n";
    }
    if (!auth_token.empty()) {
        hdrs += L"X-Miku-Token: " + to_wide(auth_token) + L"\r\n";
    }
    const ::DWORD body_len = static_cast<::DWORD>(body.size());
    void*         body_ptr = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<std::byte*>(body.data());
    if (!::WinHttpSendRequest(req.h,
                              hdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrs.c_str(),
                              hdrs.empty() ? 0 : static_cast<::DWORD>(-1L),
                              body_ptr, body_len, body_len, 0)) {
        resp.error = std::format("HTTPS send failed ({})", ::GetLastError());
        return resp;
    }
    if (!::WinHttpReceiveResponse(req.h, nullptr)) {
        resp.error = std::format("HTTPS receive failed ({})", ::GetLastError());
        return resp;
    }

    ::DWORD status_code = 0;
    ::DWORD status_sz   = sizeof(status_code);
    if (::WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_sz, WINHTTP_NO_HEADER_INDEX)) {
        resp.status = static_cast<int>(status_code);
    }

    constexpr std::size_t kMaxBody = (32u << 20);
    while (resp.body.size() < kMaxBody) {
        ::DWORD avail = 0;
        if (!::WinHttpQueryDataAvailable(req.h, &avail) || avail == 0) break;
        const std::size_t to_read = std::min<std::size_t>(avail, kMaxBody - resp.body.size());
        const std::size_t old_sz  = resp.body.size();
        resp.body.resize(old_sz + to_read);
        ::DWORD read_n = 0;
        if (!::WinHttpReadData(req.h, resp.body.data() + old_sz, static_cast<::DWORD>(to_read), &read_n) || read_n == 0) {
            resp.body.resize(old_sz);
            break;
        }
        resp.body.resize(old_sz + read_n);
    }
    return resp;
#elif defined(__ANDROID__)
    auto* vm = static_cast<::JavaVM*>(detail::g_AndroidJavaVm.load(std::memory_order_acquire));
    if (!vm) {
        resp.error = "Android JavaVM not registered for HTTPS";
        return resp;
    }
    ::JNIEnv* env      = nullptr;
    bool      attached = false;
    const auto gres    = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (gres == JNI_EDETACHED) {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
            resp.error = "Failed attaching JVM thread for HTTPS";
            return resp;
        }
        attached = true;
    } else if (gres != JNI_OK || !env) {
        resp.error = "Failed acquiring JNIEnv for HTTPS";
        return resp;
    }

    struct JniThreadGuard {
        ::JavaVM* vm       = nullptr;
        ::JNIEnv* env      = nullptr;
        bool      attached = false;
        bool      framed   = false;
        ~JniThreadGuard() {
            if (framed && env) env->PopLocalFrame(nullptr);
            if (attached && vm) vm->DetachCurrentThread();
        }
    } guard{vm, env, attached, false};

    if (env->PushLocalFrame(64) != 0) {
        resp.error = "JNI PushLocalFrame failed";
        return resp;
    }
    guard.framed = true;

    const auto take_exception = [&]() -> std::string {
        if (!env->ExceptionCheck()) return {};
        ::jthrowable exc = env->ExceptionOccurred();
        env->ExceptionClear();
        if (!exc) return "Java HTTPS exception";
        ::jclass    t_cls = env->GetObjectClass(exc);
        ::jmethodID t_str = t_cls ? env->GetMethodID(t_cls, "toString", "()Ljava/lang/String;") : nullptr;
        if (t_str) {
            auto* jstr = static_cast<::jstring>(env->CallObjectMethod(exc, t_str));
            if (jstr && !env->ExceptionCheck()) {
                const char* utf = env->GetStringUTFChars(jstr, nullptr);
                std::string msg = utf ? utf : "Java HTTPS exception";
                if (utf) env->ReleaseStringUTFChars(jstr, utf);
                return msg;
            }
            env->ExceptionClear();
        }
        return "Java HTTPS exception";
    };

    const std::string url_str = (port == 443)
                                    ? std::format("https://{}{}", host, path)
                                    : std::format("https://{}:{}{}", host, port, path);

    ::jclass    url_cls  = env->FindClass("java/net/URL");
    ::jmethodID url_ctor = url_cls ? env->GetMethodID(url_cls, "<init>", "(Ljava/lang/String;)V") : nullptr;
    ::jmethodID url_open = url_cls ? env->GetMethodID(url_cls, "openConnection", "()Ljava/net/URLConnection;") : nullptr;
    if (!url_cls || !url_ctor || !url_open) {
        resp.error = "JNI java/net/URL lookup failed";
        return resp;
    }

    ::jstring j_url = env->NewStringUTF(url_str.c_str());
    ::jobject url_o = env->NewObject(url_cls, url_ctor, j_url);
    if (auto e = take_exception(); !e.empty() || !url_o) {
        resp.error = e.empty() ? "Invalid HTTPS URL" : e;
        return resp;
    }
    ::jobject conn = env->CallObjectMethod(url_o, url_open);
    if (auto e = take_exception(); !e.empty() || !conn) {
        resp.error = e.empty() ? "openConnection failed" : e;
        return resp;
    }

    ::jclass    h_cls       = env->FindClass("java/net/HttpURLConnection");
    ::jmethodID m_conn_to   = env->GetMethodID(h_cls, "setConnectTimeout", "(I)V");
    ::jmethodID m_read_to   = env->GetMethodID(h_cls, "setReadTimeout", "(I)V");
    ::jmethodID m_redir     = env->GetMethodID(h_cls, "setInstanceFollowRedirects", "(Z)V");
    ::jmethodID m_caches    = env->GetMethodID(h_cls, "setUseCaches", "(Z)V");
    ::jmethodID m_method    = env->GetMethodID(h_cls, "setRequestMethod", "(Ljava/lang/String;)V");
    ::jmethodID m_prop      = env->GetMethodID(h_cls, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
    ::jmethodID m_do_out    = env->GetMethodID(h_cls, "setDoOutput", "(Z)V");
    ::jmethodID m_fixed_len = env->GetMethodID(h_cls, "setFixedLengthStreamingMode", "(I)V");
    ::jmethodID m_get_out   = env->GetMethodID(h_cls, "getOutputStream", "()Ljava/io/OutputStream;");
    ::jmethodID m_resp_code = env->GetMethodID(h_cls, "getResponseCode", "()I");
    ::jmethodID m_get_in    = env->GetMethodID(h_cls, "getInputStream", "()Ljava/io/InputStream;");
    ::jmethodID m_get_err   = env->GetMethodID(h_cls, "getErrorStream", "()Ljava/io/InputStream;");
    ::jmethodID m_disconn   = env->GetMethodID(h_cls, "disconnect", "()V");

    struct ConnGuard {
        ::JNIEnv*   env  = nullptr;
        ::jobject   conn = nullptr;
        ::jmethodID disc = nullptr;
        ~ConnGuard() {
            if (env && conn && disc) {
                env->CallVoidMethod(conn, disc);
                if (env->ExceptionCheck()) env->ExceptionClear();
            }
        }
    } conn_guard{env, conn, m_disconn};

    env->CallVoidMethod(conn, m_conn_to, static_cast<::jint>(timeout_ms));
    env->CallVoidMethod(conn, m_read_to, static_cast<::jint>(timeout_ms));
    env->CallVoidMethod(conn, m_redir, static_cast<::jboolean>(JNI_TRUE));
    env->CallVoidMethod(conn, m_caches, static_cast<::jboolean>(JNI_FALSE));
    const std::string m_str(method);
    env->CallVoidMethod(conn, m_method, env->NewStringUTF(m_str.c_str()));
    if (auto e = take_exception(); !e.empty()) {
        resp.error = e;
        return resp;
    }

    const auto set_hdr = [&](const char* k, std::string_view v) {
        const std::string vs(v);
        env->CallVoidMethod(conn, m_prop, env->NewStringUTF(k), env->NewStringUTF(vs.c_str()));
    };
    if (!content_type.empty()) set_hdr("Content-Type", content_type);
    set_hdr("Accept-Encoding", "identity");
    set_hdr("User-Agent", "HitagiMiku/1.0");
    if (!auth_token.empty()) set_hdr("X-Miku-Token", auth_token);
    if (auto e = take_exception(); !e.empty()) {
        resp.error = e;
        return resp;
    }

    if (method == "POST") {
        env->CallVoidMethod(conn, m_do_out, static_cast<::jboolean>(JNI_TRUE));
        env->CallVoidMethod(conn, m_fixed_len, static_cast<::jint>(body.size()));
        ::jobject os = env->CallObjectMethod(conn, m_get_out);
        if (auto e = take_exception(); !e.empty() || !os) {
            resp.error = e.empty() ? "getOutputStream failed" : e;
            return resp;
        }
        ::jclass    os_cls   = env->FindClass("java/io/OutputStream");
        ::jmethodID os_write = env->GetMethodID(os_cls, "write", "([B)V");
        ::jmethodID os_flush = env->GetMethodID(os_cls, "flush", "()V");
        ::jmethodID os_close = env->GetMethodID(os_cls, "close", "()V");
        if (!body.empty()) {
            ::jbyteArray arr = env->NewByteArray(static_cast<::jsize>(body.size()));
            env->SetByteArrayRegion(arr, 0, static_cast<::jsize>(body.size()),
                                    reinterpret_cast<const ::jbyte*>(body.data()));
            env->CallVoidMethod(os, os_write, arr);
            env->DeleteLocalRef(arr);
        }
        env->CallVoidMethod(os, os_flush);
        env->CallVoidMethod(os, os_close);
        if (auto e = take_exception(); !e.empty()) {
            resp.error = e;
            return resp;
        }
    }

    resp.status = static_cast<int>(env->CallIntMethod(conn, m_resp_code));
    if (auto e = take_exception(); !e.empty()) {
        resp.error = e;
        return resp;
    }

    ::jobject is = (resp.status >= 200 && resp.status < 400)
                       ? env->CallObjectMethod(conn, m_get_in)
                       : env->CallObjectMethod(conn, m_get_err);
    if (auto e = take_exception(); !e.empty()) {
        resp.error = e;
        return resp;
    }
    if (is) {
        ::jclass    is_cls   = env->FindClass("java/io/InputStream");
        ::jmethodID is_read  = env->GetMethodID(is_cls, "read", "([B)I");
        ::jmethodID is_close = env->GetMethodID(is_cls, "close", "()V");
        constexpr ::jsize     kBufSz   = 16384;
        constexpr std::size_t kMaxBody = (32u << 20);
        ::jbyteArray          jbuf     = env->NewByteArray(kBufSz);
        while (resp.body.size() < kMaxBody) {
            const ::jint n = env->CallIntMethod(is, is_read, jbuf);
            if (auto e = take_exception(); !e.empty()) {
                resp.error = e;
                break;
            }
            if (n <= 0) break;
            const std::size_t take   = std::min<std::size_t>(static_cast<std::size_t>(n), kMaxBody - resp.body.size());
            const std::size_t old_sz = resp.body.size();
            resp.body.resize(old_sz + take);
            env->GetByteArrayRegion(jbuf, 0, static_cast<::jsize>(take),
                                    reinterpret_cast<::jbyte*>(resp.body.data() + old_sz));
        }
        env->CallVoidMethod(is, is_close);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    return resp;
#else
    (void)host;
    (void)port;
    (void)method;
    (void)path;
    (void)content_type;
    (void)auth_token;
    (void)body;
    (void)timeout_ms;
    resp.error = "HTTPS not supported on this platform";
    return resp;
#endif
}

}  // namespace hitagi::examples::miku::net_interop
