// Loopback-only Thrift ZAAP stub authenticating the accountless host's random hash.
#include "Experiments/SingleWindowHost/NeutralZaapStub.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#endif

#include <atomic>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace single_window::experiments::host::neutral_zaap {

namespace {

#ifdef _WIN32
constexpr std::uint8_t kTypeStop = 0;
constexpr std::uint8_t kTypeBool = 2;
constexpr std::uint8_t kTypeByte = 3;
constexpr std::uint8_t kTypeDouble = 4;
constexpr std::uint8_t kTypeI16 = 6;
constexpr std::uint8_t kTypeI32 = 8;
constexpr std::uint8_t kTypeI64 = 10;
constexpr std::uint8_t kTypeString = 11;
constexpr std::uint8_t kTypeStruct = 12;
constexpr std::uint8_t kTypeMap = 13;
constexpr std::uint8_t kTypeSet = 14;
constexpr std::uint8_t kTypeList = 15;

constexpr std::int32_t kMsgReply = 2;
constexpr std::int32_t kMsgException = 3;

constexpr std::int32_t kErrInvalidGameSession = 3;
constexpr std::int32_t kErrInvalidCredentials = 1002;
constexpr std::int32_t kErrSettingsKeyNotFound = 4001;
constexpr std::int32_t kErrUserInfoUnavailable = 5001;

SOCKET g_listen_sock = INVALID_SOCKET;
HANDLE g_thread = nullptr;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_authenticated_seen{false};
std::string g_expected_hash;
DisplaySettings g_display{};

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t len) : data_(data), len_(len) {}
    std::size_t pos() const noexcept { return pos_; }
    bool incomplete() const noexcept { return incomplete_; }
    bool error() const noexcept { return error_; }

    bool take(std::size_t n, const std::uint8_t*& out) {
        if (n > len_ - pos_) {
            incomplete_ = true;
            return false;
        }
        out = data_ + pos_;
        pos_ += n;
        return true;
    }

    bool readByte(std::uint8_t& v) {
        const std::uint8_t* p = nullptr;
        if (!take(1, p)) return false;
        v = *p;
        return true;
    }

    bool readI16(std::int16_t& v) {
        const std::uint8_t* p = nullptr;
        if (!take(2, p)) return false;
        v = static_cast<std::int16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
        return true;
    }

    bool readI32(std::int32_t& v) {
        const std::uint8_t* p = nullptr;
        if (!take(4, p)) return false;
        const std::uint32_t u = (static_cast<std::uint32_t>(p[0]) << 24)
                              | (static_cast<std::uint32_t>(p[1]) << 16)
                              | (static_cast<std::uint32_t>(p[2]) << 8)
                              | static_cast<std::uint32_t>(p[3]);
        v = static_cast<std::int32_t>(u);
        return true;
    }

    bool readString(std::string& out) {
        std::int32_t n = 0;
        if (!readI32(n)) return false;
        if (n < 0 || n > 65536) {
            error_ = true;
            return false;
        }
        const std::uint8_t* p = nullptr;
        if (!take(static_cast<std::size_t>(n), p)) return false;
        out.assign(reinterpret_cast<const char*>(p), static_cast<std::size_t>(n));
        return true;
    }

    bool skip(std::uint8_t type, int depth = 0) {
        if (depth > 16) {
            error_ = true;
            return false;
        }
        const std::uint8_t* p = nullptr;
        switch (type) {
        case kTypeBool:
        case kTypeByte: return take(1, p);
        case kTypeI16: return take(2, p);
        case kTypeI32: return take(4, p);
        case kTypeI64:
        case kTypeDouble: return take(8, p);
        case kTypeString: {
            std::int32_t n = 0;
            if (!readI32(n)) return false;
            if (n < 0 || n > 65536) {
                error_ = true;
                return false;
            }
            return take(static_cast<std::size_t>(n), p);
        }
        case kTypeStruct: {
            for (;;) {
                std::uint8_t ft = 0;
                if (!readByte(ft)) return false;
                if (ft == kTypeStop) return true;
                std::int16_t fid = 0;
                if (!readI16(fid)) return false;
                if (!skip(ft, depth + 1)) return false;
            }
        }
        case kTypeMap: {
            std::uint8_t kt = 0;
            std::uint8_t vt = 0;
            std::int32_t sz = 0;
            if (!readByte(kt) || !readByte(vt) || !readI32(sz)) return false;
            if (sz < 0 || sz > 4096) {
                error_ = true;
                return false;
            }
            for (std::int32_t i = 0; i < sz; ++i) {
                if (!skip(kt, depth + 1) || !skip(vt, depth + 1)) return false;
            }
            return true;
        }
        case kTypeSet:
        case kTypeList: {
            std::uint8_t et = 0;
            std::int32_t sz = 0;
            if (!readByte(et) || !readI32(sz)) return false;
            if (sz < 0 || sz > 4096) {
                error_ = true;
                return false;
            }
            for (std::int32_t i = 0; i < sz; ++i) {
                if (!skip(et, depth + 1)) return false;
            }
            return true;
        }
        default:
            error_ = true;
            return false;
        }
    }

private:
    const std::uint8_t* data_;
    std::size_t len_;
    std::size_t pos_ = 0;
    bool incomplete_ = false;
    bool error_ = false;
};

class Writer {
public:
    void writeByte(std::uint8_t v) { buf_.push_back(v); }
    void writeI16(std::int16_t v) {
        const auto u = static_cast<std::uint16_t>(v);
        buf_.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFF));
        buf_.push_back(static_cast<std::uint8_t>(u & 0xFF));
    }
    void writeI32(std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        buf_.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFF));
        buf_.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFF));
        buf_.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFF));
        buf_.push_back(static_cast<std::uint8_t>(u & 0xFF));
    }
    void writeString(const std::string& s) {
        writeI32(static_cast<std::int32_t>(s.size()));
        buf_.insert(buf_.end(), s.begin(), s.end());
    }
    void writeMessageBegin(const std::string& name, std::int32_t type, std::int32_t seq_id) {
        writeI32(static_cast<std::int32_t>(0x80010000u | static_cast<std::uint32_t>(type & 0xFF)));
        writeString(name);
        writeI32(seq_id);
    }
    void writeFieldBegin(std::uint8_t type, std::int16_t id) {
        writeByte(type);
        writeI16(id);
    }
    void writeStop() { writeByte(kTypeStop); }
    const std::vector<std::uint8_t>& bytes() const noexcept { return buf_; }

private:
    std::vector<std::uint8_t> buf_;
};

void WriteZaapErrorReply(Writer& w, const std::string& name, std::int32_t seq_id, std::int32_t code) {
    w.writeMessageBegin(name, kMsgReply, seq_id);
    w.writeFieldBegin(kTypeStruct, 1);
    w.writeFieldBegin(kTypeI32, 1);
    w.writeI32(code);
    w.writeStop();
    w.writeStop();
}

void WriteAppException(Writer& w, const std::string& name, std::int32_t seq_id,
                       std::int32_t type, const std::string& msg) {
    w.writeMessageBegin(name, kMsgException, seq_id);
    if (!msg.empty()) {
        w.writeFieldBegin(kTypeString, 1);
        w.writeString(msg);
    }
    if (type != 0) {
        w.writeFieldBegin(kTypeI32, 2);
        w.writeI32(type);
    }
    w.writeStop();
}

bool ConstantTimeEquals(const std::string& left, const std::string& right) noexcept {
    if (left.size() != right.size()) return false;
    volatile unsigned char diff = 0;
    for (std::size_t i = 0; i < left.size(); ++i) {
        diff = static_cast<unsigned char>(
            diff | (static_cast<unsigned char>(left[i]) ^ static_cast<unsigned char>(right[i])));
    }
    return diff == 0;
}

bool HandleRpc(const std::string& method, std::int32_t seq_id,
               const std::string& arg1, const std::string& arg2, const std::string& arg4,
               Writer& w, bool& authenticated) {
    if (method == "connect") {
        if (!ConstantTimeEquals(arg4, g_expected_hash)) {
            WriteZaapErrorReply(w, method, seq_id, kErrInvalidCredentials);
            return false;
        }
        authenticated = true;
        g_authenticated_seen.store(true, std::memory_order_release);
        w.writeMessageBegin(method, kMsgReply, seq_id);
        w.writeFieldBegin(kTypeString, 0);
        w.writeString(g_expected_hash);
        w.writeStop();
        return true;
    }

    const bool valid_session = ConstantTimeEquals(arg1, g_expected_hash);
    if (method == "hasGameAccess" || method == "hasPremiumAccess") {
        if (!valid_session) {
            WriteAppException(w, method, seq_id, 0, "Invalid session");
            return false;
        }
        authenticated = true;
        g_authenticated_seen.store(true, std::memory_order_release);
        w.writeMessageBegin(method, kMsgReply, seq_id);
        w.writeFieldBegin(kTypeBool, 0);
        w.writeByte(0);
        w.writeStop();
        return true;
    }

    if (!valid_session) {
        WriteZaapErrorReply(w, method, seq_id, kErrInvalidGameSession);
        return false;
    }
    authenticated = true;

    if (method == "updater_isUpdateAvailable" || method == "zaapMustUpdate_get") {
        w.writeMessageBegin(method, kMsgReply, seq_id);
        w.writeFieldBegin(kTypeBool, 0);
        w.writeByte(0);
        w.writeStop();
    } else if (method == "zaapVersion_get") {
        w.writeMessageBegin(method, kMsgReply, seq_id);
        w.writeFieldBegin(kTypeString, 0);
        w.writeString("\"3.15.5\"");
        w.writeStop();
    } else if (method == "settings_get") {
        std::string val;
        if (arg2 == "language") val = "\"" + g_display.language + "\"";
        else if (arg2 == "autoConnectType") val = "1";
        else if (arg2 == "connectionPort") val = "\"" + std::to_string(g_display.connection_port) + "\"";
        else if (arg2 == "hdReady") val = g_display.hd ? "true" : "false";
        else if (arg2 == "4kReady") val = g_display.ultra_hd ? "true" : "false";
        if (val.empty()) {
            WriteZaapErrorReply(w, method, seq_id, kErrSettingsKeyNotFound);
        } else {
            w.writeMessageBegin(method, kMsgReply, seq_id);
            w.writeFieldBegin(kTypeString, 0);
            w.writeString(val);
            w.writeStop();
        }
    } else if (method == "userInfo_get" || method == "askForGuestComplete") {
        WriteZaapErrorReply(w, method, seq_id, kErrUserInfoUnavailable);
    } else if (method == "auth_getGameToken" || method == "auth_getGameTokenWithWindowId") {
        WriteAppException(w, method, seq_id, 0, "");
    } else if (method == "settings_set" || method == "release_restartOnExit" || method == "release_exitAndRepair") {
        w.writeMessageBegin(method, kMsgReply, seq_id);
        w.writeStop();
    } else if (method == "system_addNotification") {
        w.writeMessageBegin(method, kMsgReply, seq_id);
        w.writeFieldBegin(kTypeString, 0);
        w.writeString("close");
        w.writeStop();
    } else {
        WriteAppException(w, method, seq_id, 1, "Unknown function " + method);
    }
    return true;
}

int WaitForSocket(SOCKET sock, bool writing = false) {
    fd_set available;
    FD_ZERO(&available);
    FD_SET(sock, &available);
    timeval interval{0, 200000};
    return select(0, writing ? nullptr : &available, writing ? &available : nullptr, nullptr, &interval);
}

bool SendAll(SOCKET s, const std::uint8_t* data, std::size_t len) {
    const auto deadline = GetTickCount64() + 2000;
    std::size_t sent = 0;
    while (sent < len) {
        if (g_stop.load(std::memory_order_acquire) || GetTickCount64() >= deadline) return false;
        const int n = send(s, reinterpret_cast<const char*>(data + sent), static_cast<int>(len - sent), 0);
        if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            if (WaitForSocket(s, true) == SOCKET_ERROR) return false;
            continue;
        }
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

struct ClientSession {
    SOCKET sock = INVALID_SOCKET;
    std::vector<std::uint8_t> buf;
    ULONGLONG last_activity = 0;
    bool authenticated = false;
};

constexpr std::size_t kMaxClients = 8;
constexpr ULONGLONG kUnauthIdleTimeoutMs = 3000;

void ScrubString(std::string& s) noexcept {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

void ScrubBytes(std::vector<std::uint8_t>& buf) noexcept {
    if (!buf.empty()) {
        SecureZeroMemory(buf.data(), buf.size());
        buf.clear();
    }
}

bool ProcessClientReadable(ClientSession& session) {
    std::uint8_t tmp[2048];
    const int n = recv(session.sock, reinterpret_cast<char*>(tmp), static_cast<int>(sizeof(tmp)), 0);
    if (n <= 0) {
        return n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK;
    }
    session.last_activity = GetTickCount64();
    session.buf.insert(session.buf.end(), tmp, tmp + n);
    SecureZeroMemory(tmp, sizeof(tmp));
    if (session.buf.size() > 262144) {
        ScrubBytes(session.buf);
        return false;
    }

    while (!session.buf.empty()) {
        Reader r(session.buf.data(), session.buf.size());
        std::int32_t first = 0;
        if (!r.readI32(first)) break;
        std::string method;
        std::int32_t seq_id = 0;
        if (first < 0) {
            if ((static_cast<std::uint32_t>(first) & 0xFFFF0000u) != 0x80010000u) {
                ScrubBytes(session.buf);
                return false;
            }
            if (!r.readString(method) || !r.readI32(seq_id)) break;
        } else {
            if (first > 128) {
                ScrubBytes(session.buf);
                return false;
            }
            const std::uint8_t* p = nullptr;
            if (!r.take(static_cast<std::size_t>(first), p)) break;
            method.assign(reinterpret_cast<const char*>(p), static_cast<std::size_t>(first));
            std::uint8_t legacy_type = 0;
            if (!r.readByte(legacy_type) || !r.readI32(seq_id)) break;
        }

        std::string arg1;
        std::string arg2;
        std::string arg4;
        struct ScrubArgsGuard {
            std::string& a1;
            std::string& a2;
            std::string& a4;
            ~ScrubArgsGuard() noexcept {
                ScrubString(a1);
                ScrubString(a2);
                ScrubString(a4);
            }
        } args_guard{arg1, arg2, arg4};
        bool struct_done = false;
        while (!r.incomplete() && !r.error()) {
            std::uint8_t ft = 0;
            if (!r.readByte(ft)) break;
            if (ft == kTypeStop) {
                struct_done = true;
                break;
            }
            std::int16_t fid = 0;
            if (!r.readI16(fid)) break;
            if (ft == kTypeString && fid == 1) {
                if (!r.readString(arg1)) break;
            } else if (ft == kTypeString && fid == 2) {
                if (!r.readString(arg2)) break;
            } else if (ft == kTypeString && fid == 4) {
                if (!r.readString(arg4)) break;
            } else {
                if (!r.skip(ft)) break;
            }
        }
        if (r.error()) {
            ScrubBytes(session.buf);
            return false;
        }
        if (!struct_done || r.incomplete()) break;

        SecureZeroMemory(session.buf.data(), r.pos());
        session.buf.erase(session.buf.begin(), session.buf.begin() + static_cast<std::ptrdiff_t>(r.pos()));
        Writer w;
        const bool keep_open = HandleRpc(method, seq_id, arg1, arg2, arg4, w, session.authenticated);
        if (!SendAll(session.sock, w.bytes().data(), w.bytes().size()) || !keep_open) return false;
    }
    return true;
}

DWORD WINAPI ServerThread(LPVOID) {
    std::vector<ClientSession> clients;
    clients.reserve(kMaxClients);

    while (!g_stop.load(std::memory_order_acquire)) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(g_listen_sock, &readable);
        for (const auto& client : clients) {
            FD_SET(client.sock, &readable);
        }
        timeval interval{0, 200000};
        const int ready = select(0, &readable, nullptr, nullptr, &interval);
        if (ready == SOCKET_ERROR) break;

        const ULONGLONG now = GetTickCount64();
        if (ready > 0 && FD_ISSET(g_listen_sock, &readable)) {
            const SOCKET c = accept(g_listen_sock, nullptr, nullptr);
            if (c != INVALID_SOCKET) {
                u_long non_blocking = 1;
                if (ioctlsocket(c, FIONBIO, &non_blocking) != 0) {
                    closesocket(c);
                } else {
                    bool accepted_client = true;
                    if (clients.size() >= kMaxClients) {
                        std::size_t evict = clients.size();
                        for (std::size_t i = 0; i < clients.size(); ++i) {
                            if (!clients[i].authenticated) {
                                evict = i;
                                break;
                            }
                        }
                        if (evict < clients.size()) {
                            ScrubBytes(clients[evict].buf);
                            closesocket(clients[evict].sock);
                            clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(evict));
                        } else {
                            closesocket(c);
                            accepted_client = false;
                        }
                    }
                    if (accepted_client) {
                        ClientSession session{};
                        session.sock = c;
                        session.buf.reserve(4096);
                        session.last_activity = now;
                        clients.push_back(std::move(session));
                    }
                }
            } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
                break;
            }
        }

        for (std::size_t i = 0; i < clients.size();) {
            bool alive = true;
            if (ready > 0 && FD_ISSET(clients[i].sock, &readable)) {
                alive = ProcessClientReadable(clients[i]);
            }
            if (alive && !clients[i].authenticated && now - clients[i].last_activity >= kUnauthIdleTimeoutMs) {
                alive = false;
            }
            if (!alive) {
                ScrubBytes(clients[i].buf);
                closesocket(clients[i].sock);
                clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }

    for (auto& client : clients) {
        ScrubBytes(client.buf);
        closesocket(client.sock);
    }
    return 0;
}
#endif

}  // namespace

bool GenerateRandomHexHash(char out_hex[33]) noexcept {
#ifdef _WIN32
    std::uint8_t raw[16]{};
    if (BCryptGenRandom(nullptr, raw, sizeof(raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        SecureZeroMemory(raw, sizeof(raw));
        return false;
    }
    constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        out_hex[i * 2] = kHex[raw[i] >> 4];
        out_hex[i * 2 + 1] = kHex[raw[i] & 0x0F];
    }
    SecureZeroMemory(raw, sizeof(raw));
    out_hex[32] = '\0';
    return true;
#else
    (void)out_hex;
    return false;
#endif
}

std::uint16_t Start(std::string expected_hash, const DisplaySettings& settings) {
#ifdef _WIN32
    struct ScrubOnFail {
        std::string& value;
        bool active = true;
        ~ScrubOnFail() noexcept {
            if (active) ScrubString(value);
        }
    } hash_guard{expected_hash};

    if (expected_hash.empty() || g_listen_sock != INVALID_SOCKET) return 0;
    DisplaySettings display = settings;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;

    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        WSACleanup();
        return 0;
    }
    const BOOL exclusive = TRUE;
    u_long non_blocking = 1;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int address_size = sizeof(addr);
    if (setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0 ||
        ioctlsocket(s, FIONBIO, &non_blocking) != 0 ||
        bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(s, 4) != 0 ||
        getsockname(s, reinterpret_cast<sockaddr*>(&addr), &address_size) != 0) {
        closesocket(s);
        WSACleanup();
        return 0;
    }
    hash_guard.active = false;
    g_expected_hash = std::move(expected_hash);
    g_display = std::move(display);
    g_listen_sock = s;
    g_stop.store(false, std::memory_order_release);
    g_authenticated_seen.store(false, std::memory_order_release);
    g_thread = CreateThread(nullptr, 0, ServerThread, nullptr, 0, nullptr);
    if (!g_thread) {
        Stop();
        return 0;
    }
    return ntohs(addr.sin_port);
#else
    (void)expected_hash;
    (void)settings;
    return 0;
#endif
}

bool HasAuthenticatedClient() noexcept {
#ifdef _WIN32
    return g_authenticated_seen.load(std::memory_order_acquire);
#else
    return false;
#endif
}

void Stop() noexcept {
#ifdef _WIN32
    g_stop.store(true, std::memory_order_release);
    if (g_thread != nullptr) {
        WaitForSingleObject(g_thread, INFINITE);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_listen_sock != INVALID_SOCKET) {
        closesocket(g_listen_sock);
        g_listen_sock = INVALID_SOCKET;
        WSACleanup();
    }
    if (!g_expected_hash.empty()) {
        SecureZeroMemory(g_expected_hash.data(), g_expected_hash.size());
        g_expected_hash.clear();
    }
    g_authenticated_seen.store(false, std::memory_order_release);
#endif
}

}  // namespace single_window::experiments::host::neutral_zaap
