#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <ws2tcpip.h>
#include <tlhelp32.h>
#include <shobjidl.h>
#include <dwmapi.h>
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif
#include <wrl.h>
#include <WebView2.h>

#include "resource.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winhttp.lib")

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {

const UINT WM_APP_CONNECT = WM_APP + 1;
const UINT WM_APP_DISCONNECT = WM_APP + 2;
const UINT WM_APP_LOG = WM_APP + 3;
const UINT WM_APP_SUBSCRIPTION = WM_APP + 4;
const UINT WM_APP_PING = WM_APP + 5;
const UINT WM_APP_LATENCY = WM_APP + 6;
const UINT WM_APP_SET_MODE = WM_APP + 7;
const UINT WM_APP_CONNECT_RESULT = WM_APP + 8;
const UINT WM_APP_RESUME_RESULT = WM_APP + 9;
const UINT WM_APP_BROWSE = WM_APP + 10;
const UINT WM_APP_UPDATE_AVAILABLE = WM_APP + 11;
const UINT WM_APP_UPDATE_DOWNLOADING = WM_APP + 12;
const UINT WM_APP_UPDATE_PROGRESS = WM_APP + 13;
const UINT WM_APP_UPDATE_DOWNLOADED = WM_APP + 14;
const UINT WM_APP_UPDATE_NOT_AVAILABLE = WM_APP + 15;
const UINT WM_APP_UPDATE_ERROR = WM_APP + 16;
const UINT WM_APP_TRAFFIC = WM_APP + 17;
const UINT CONNECT_TIMER = 1;
const UINT SUBSCRIPTION_TIMER = 2;
const UINT LATENCY_TIMER = 3;
const UINT RESUME_TIMER = 4;
const UINT SPLASH_TIMER = 5;
const UINT TRAFFIC_TIMER = 6;

struct Profile {
    std::wstring id;
    std::wstring name;
    std::wstring link;
    std::wstring source;
    std::wstring subscriptionId;
};

struct Subscription {
    std::wstring id;
    std::wstring url;
    std::wstring name;
    int refreshMinutes = 0;
    std::wstring supportUrl;
    std::uint64_t addedAt = 0;
    std::uint64_t updatedAt = 0;
};

struct Vless {
    std::wstring protocol = L"vless";
    std::wstring id;
    std::wstring password;
    std::wstring method;
    std::wstring username;
    std::wstring address;
    int port = 0;
    std::wstring remark;
    std::map<std::wstring, std::wstring> query;
};

struct Olcrtc {
    std::wstring provider;
    std::wstring transport;
    std::wstring room;
    std::wstring key;
    std::wstring remark;
    std::map<std::wstring, std::wstring> payload;
};

struct ParsedSubscriptionLink {
    std::wstring raw;
    std::wstring scheme;
    std::wstring name;
};

struct ParsedSubscription {
    std::vector<ParsedSubscriptionLink> supported;
    unsigned unsupported = 0;
    std::wstring title;
    std::wstring supportUrl;
    int refreshMinutes = 0;
};

struct DownloadedSubscription {
    std::wstring body;
    std::wstring title;
    int refreshMinutes = 0;
};

struct SubscriptionLoadResult {
    std::wstring id;
    bool isNew = false;
    bool ok = false;
    ParsedSubscription parsed;
    std::wstring error;
};

struct PingEvent {
    bool complete = false;
    bool started = false;
    bool cancelled = false;
    bool restoreConnection = false;
    int index = 0;
    int latency = -1;
    std::wstring profileId;
    std::wstring restoreProfileId;
};

struct LatencyResult {
    std::uint64_t generation = 0;
    int latency = 0;
};

struct ResumeResult {
    std::uint64_t generation = 0;
    std::wstring profileId;
    bool healthy = false;
};

struct ConnectResult {
    std::uint64_t generation = 0;
    std::wstring profileId;
    std::wstring error;
    bool isOlcrtc = false;
    int apiPort = 0;
};
struct TrafficSample {
    ULONGLONG in = 0;
    ULONGLONG out = 0;
    ULONGLONG sampledAt = 0;
    bool ok = false;
    std::uint64_t generation = 0;
};
struct ManagedWorker {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done;
};

HWND g_window = nullptr;
void ApplyTitleBarTheme();
HANDLE g_singleInstanceMutex = nullptr;
std::wstring g_initialImportUrl;
ComPtr<ICoreWebView2Controller> g_controller;
ComPtr<ICoreWebView2> g_webView;
std::wstring g_root;
std::wstring g_dataDir;
std::wstring g_storePath;
std::wstring g_configPath;
std::wstring g_olcrtcConfigPath;
std::wstring g_selectedId;
std::wstring g_activeId;
std::wstring g_theme = L"system";
std::wstring g_connectionMode = L"vpn";
std::wstring g_vpnState = L"disconnected";
std::wstring g_lastMessage;
std::wstring g_xrayVersion;
std::wstring g_olcrtcVersion;
// Имя внешнего SOCKS5-ядра (olcrtc), которое сейчас запускается; используется в сообщениях.
std::wstring g_externalCoreName = L"olcrtc";
std::vector<Profile> g_profiles;
std::vector<Subscription> g_subscriptions;
std::set<std::wstring> g_loadingSubscriptions;
std::set<std::wstring> g_subscriptionsInFlight;
std::map<std::wstring, std::uint64_t> g_lastAutoAttempt;
std::vector<ManagedWorker> g_workers;
std::mutex g_asyncMutex;
std::vector<SubscriptionLoadResult> g_subscriptionResults;
std::vector<PingEvent> g_pingEvents;
std::vector<LatencyResult> g_latencyResults;
std::vector<ConnectResult> g_connectResults;
std::vector<ResumeResult> g_resumeResults;
std::atomic<std::uint64_t> g_connectGeneration(0);
std::atomic<std::uint64_t> g_resumeGeneration(0);
ULONGLONG g_trafficPrevIn = 0;
ULONGLONG g_trafficPrevOut = 0;
ULONGLONG g_trafficPrevTick = 0;
ULONGLONG g_trafficTotalIn = 0;
ULONGLONG g_trafficTotalOut = 0;
bool g_trafficHaveBaseline = false;
int g_apiPort = 0;
std::atomic<bool> g_trafficQueryInFlight(false);
std::vector<TrafficSample> g_trafficSamples;
bool g_resumeCheckInFlight = false;
std::wstring g_resumeProfileId;
HANDLE g_xrayProcess = nullptr;
HANDLE g_olcrtcProcess = nullptr;
HANDLE g_childJob = nullptr;
std::thread g_xrayLogThread;
std::thread g_olcrtcLogThread;
std::atomic<bool> g_shuttingDown(false);
std::atomic<bool> g_journalEnabled(false);
std::atomic<bool> g_hwidEnabled(false);
std::wstring g_hwid;
// User-Agent для HTTP-запросов приложения: подписки, проверка и загрузка обновлений.
const wchar_t kDefaultUserAgent[] = L"NodeTun/1.0 (Windows)";
std::mutex g_userAgentMutex;
std::wstring g_userAgent = kDefaultUserAgent;
// --- Обновление приложения ---
std::atomic<bool> g_updateDownloading(false);
std::atomic<bool> g_updateCancelRequested(false);
std::wstring g_updateVersion;
std::wstring g_updateFileName;
std::wstring g_updateDownloadUrl;
std::uint64_t g_updateFileSize = 0;
std::wstring g_updateLocalFile;
int g_updateProgress = 0;
std::uint64_t g_updateLastCheck = 0;
std::wstring g_updateError;
HINTERNET g_updateSession = nullptr;
HINTERNET g_updateConnection = nullptr;
HINTERNET g_updateRequest = nullptr;
std::mutex g_updateHttpMutex;
const std::wstring APP_VERSION = L"1.0.12";
std::mutex g_logMutex;
std::vector<std::wstring> g_pendingLogs;
std::uint64_t g_connectedAt = 0;
int g_latency = 0;
bool g_pingRunning = false;
int g_pingIndex = 0;
int g_pingTotal = 0;
std::wstring g_pingProfileId;
std::map<std::wstring, int> g_pingResults;
std::atomic<bool> g_cancelPing(false);
std::atomic<bool> g_latencyProbeInFlight(false);
std::atomic<std::uint64_t> g_latencyGeneration(0);
std::atomic<unsigned> g_pingConfigSequence(0);
std::mutex g_storeMutex;
std::atomic<std::uint64_t> g_storeSequence(0);
ULONGLONG g_connectDeadline = 0;
int g_connectStage = 0;
bool g_hostReady = false;
bool g_allocatedConsole = false;

std::wstring Trim(const std::wstring& value) {
    const std::size_t first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    const std::size_t last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

std::wstring JsonQuote(const std::wstring& value) {
    std::wostringstream out;
    out << L'"';
    for (wchar_t ch : value) {
        switch (ch) {
        case L'"': out << L"\\\""; break;
        case L'\\': out << L"\\\\"; break;
        case L'\b': out << L"\\b"; break;
        case L'\f': out << L"\\f"; break;
        case L'\n': out << L"\\n"; break;
        case L'\r': out << L"\\r"; break;
        case L'\t': out << L"\\t"; break;
        default:
            if (ch < 0x20) {
                out << L"\\u";
                const wchar_t digits[] = L"0123456789abcdef";
                out << digits[(ch >> 12) & 0xf] << digits[(ch >> 8) & 0xf]
                    << digits[(ch >> 4) & 0xf] << digits[ch & 0xf];
            } else {
                out << ch;
            }
        }
    }
    out << L'"';
    return out.str();
}

std::wstring CurrentUserAgent() {
    std::lock_guard<std::mutex> lock(g_userAgentMutex);
    return g_userAgent.empty() ? std::wstring(kDefaultUserAgent) : g_userAgent;
}

void AssignUserAgent(const std::wstring& value) {
    std::lock_guard<std::mutex> lock(g_userAgentMutex);
    g_userAgent = value;
}

bool IsValidUserAgent(const std::wstring& value) {
    if (value.size() > 512) return false;
    return std::all_of(value.begin(), value.end(), [](wchar_t ch) {
        return ch >= 0x20 && ch != 0x7f;
    });
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return std::string();
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return std::string();
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        &result[0], size, nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return std::wstring();
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return std::wstring();
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        &result[0], size);
    return result;
}

std::wstring Base64Encode(const std::wstring& value) {
    if (value.empty()) return L"";
    const DWORD byteCount = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    DWORD chars = 0;
    if (!CryptBinaryToStringW(reinterpret_cast<const BYTE*>(value.data()), byteCount,
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &chars)) return L"";
    std::wstring result(chars, L'\0');
    if (!CryptBinaryToStringW(reinterpret_cast<const BYTE*>(value.data()), byteCount,
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &result[0], &chars)) return L"";
    while (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

std::wstring Base64Decode(const std::wstring& value) {
    if (value.empty()) return L"";
    DWORD bytes = 0;
    if (!CryptStringToBinaryW(value.c_str(), static_cast<DWORD>(value.size()),
        CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr)) return L"";
    std::vector<BYTE> buffer(bytes);
    if (!CryptStringToBinaryW(value.c_str(), static_cast<DWORD>(value.size()),
        CRYPT_STRING_BASE64, buffer.data(), &bytes, nullptr, nullptr)) return L"";
    if (bytes % sizeof(wchar_t) != 0) return L"";
    return std::wstring(reinterpret_cast<const wchar_t*>(buffer.data()),
        bytes / sizeof(wchar_t));
}

std::wstring NewId() {
    GUID id = {};
    if (FAILED(CoCreateGuid(&id))) return std::to_wstring(GetTickCount64());
    wchar_t text[40] = {};
    StringFromGUID2(id, text, ARRAYSIZE(text));
    std::wstring result(text);
    if (result.size() >= 2 && result.front() == L'{' && result.back() == L'}')
        result = result.substr(1, result.size() - 2);
    return Lower(result);
}

std::uint64_t UnixTimeMs() {
    FILETIME time = {};
    GetSystemTimeAsFileTime(&time);
    ULARGE_INTEGER utc = {};
    utc.LowPart = time.dwLowDateTime;
    utc.HighPart = time.dwHighDateTime;
    return (utc.QuadPart - 116444736000000000ULL) / 10000ULL;
}

std::wstring UrlDecode(const std::wstring& value) {
    std::string bytes;
    bytes.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == L'%' && i + 2 < value.size()) {
            wchar_t hex[3] = { value[i + 1], value[i + 2], L'\0' };
            wchar_t* end = nullptr;
            const long byte = wcstol(hex, &end, 16);
            if (end && *end == L'\0') {
                bytes.push_back(static_cast<char>(byte));
                i += 2;
                continue;
            }
        }
        if (value[i] == L'+') {
            bytes.push_back(' ');
            continue;
        }
        std::size_t chars = 1;
        if (value[i] >= 0xd800 && value[i] <= 0xdbff && i + 1 < value.size() &&
            value[i + 1] >= 0xdc00 && value[i + 1] <= 0xdfff)
            chars = 2;
        bytes += WideToUtf8(value.substr(i, chars));
        i += chars - 1;
    }
    return Utf8ToWide(bytes);
}

std::map<std::wstring, std::wstring> ParseQuery(const std::wstring& query) {
    std::map<std::wstring, std::wstring> values;
    std::size_t start = 0;
    while (start < query.size()) {
        const std::size_t end = query.find(L'&', start);
        const std::wstring part = query.substr(start,
            end == std::wstring::npos ? std::wstring::npos : end - start);
        const std::size_t equals = part.find(L'=');
        if (equals != std::wstring::npos && equals > 0) {
            values[part.substr(0, equals)] = UrlDecode(part.substr(equals + 1));
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return values;
}

static std::wstring Base64DecodeWide(const std::wstring& input) {
    std::wstring encoded;
    for (wchar_t ch : input) {
        if (ch == L'\r' || ch == L'\n' || ch == L' ') continue;
        if (ch == L'-') ch = L'+';
        if (ch == L'_') ch = L'/';
        encoded.push_back(ch);
    }
    while (!encoded.empty() && encoded.size() % 4) encoded.push_back(L'=');
    if (encoded.empty()) return L"";
    DWORD size = 0;
    if (!CryptStringToBinaryW(encoded.c_str(), static_cast<DWORD>(encoded.size()),
        CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr) || !size)
        return L"";
    std::vector<BYTE> bytes(size);
    if (!CryptStringToBinaryW(encoded.c_str(), static_cast<DWORD>(encoded.size()),
        CRYPT_STRING_BASE64, bytes.data(), &size, nullptr, nullptr))
        return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<char*>(bytes.data()),
        static_cast<int>(size), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring result(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<char*>(bytes.data()),
        static_cast<int>(size), result.data(), needed);
    return result;
}

static std::map<std::wstring, std::wstring> ParseJsonFlat(const std::wstring& json) {
    std::map<std::wstring, std::wstring> values;
    std::size_t pos = 0;
    while (true) {
        const std::size_t keyPos = json.find(L'"', pos);
        if (keyPos == std::wstring::npos) break;
        const std::size_t keyEnd = json.find(L'"', keyPos + 1);
        if (keyEnd == std::wstring::npos) break;
        std::wstring key = json.substr(keyPos + 1, keyEnd - keyPos - 1);
        std::size_t colon = json.find(L':', keyEnd);
        if (colon == std::wstring::npos) break;
        // skip whitespace
        while (colon + 1 < json.size() && (json[colon + 1] == L' ' || json[colon + 1] == L'\t' ||
               json[colon + 1] == L'\r' || json[colon + 1] == L'\n')) ++colon;
        if (colon + 1 >= json.size()) break;
        if (json[colon + 1] == L'"') {
            const std::size_t valStart = colon + 2;
            const std::size_t valEnd = json.find(L'"', valStart);
            if (valEnd == std::wstring::npos) break;
            values[key] = json.substr(valStart, valEnd - valStart);
            pos = valEnd + 1;
        } else {
            std::size_t valStart = colon + 1;
            std::size_t valEnd = json.find_first_of(L",}", valStart);
            if (valEnd == std::wstring::npos) valEnd = json.size();
            values[key] = Trim(json.substr(valStart, valEnd - valStart));
            pos = valEnd;
        }
    }
    return values;
}

bool ParseVmessLink(const std::wstring& link, Vless& out, std::wstring& error) {
    out.protocol = L"vmess";
    const std::wstring body = link.substr(8);
    // base64 JSON form
    if (body.find(L'@') == std::wstring::npos) {
        const std::wstring decoded = Base64DecodeWide(body);
        if (decoded.find(L'{') != std::wstring::npos) {
            const auto v = ParseJsonFlat(decoded);
            auto get = [&](const wchar_t* key) {
                auto it = v.find(key);
                return it == v.end() ? L"" : it->second;
            };
            out.id = get(L"id");
            out.address = get(L"add");
            const std::wstring portText = get(L"port");
            if (!portText.empty()) { try { out.port = std::stoi(portText); } catch (...) { out.port = 443; } }
            out.remark = get(L"ps");
            out.query[L"type"] = get(L"net");
            if (out.query[L"type"].empty()) out.query[L"type"] = L"tcp";
            out.query[L"headerType"] = get(L"type");
            out.query[L"seed"] = get(L"seed");
            out.query[L"security"] = get(L"tls");
            out.query[L"scy"] = get(L"scy");
            if (out.query[L"security"] == L"tls") out.query[L"security"] = L"tls";
            else if (out.query[L"security"].empty()) out.query[L"security"] = L"none";
            out.query[L"sni"] = get(L"sni");
            out.query[L"host"] = get(L"host");
            out.query[L"path"] = get(L"path");
            out.query[L"serviceName"] = get(L"service");
            out.query[L"alpn"] = get(L"alpn");
            out.query[L"fp"] = get(L"fp");
            out.query[L"flow"] = get(L"flow");
            if (get(L"aid") == L"0" || get(L"aid").empty()) {}
            if (out.address.empty() || out.id.empty() || out.port <= 0) {
                error = L"Некорректная ссылка vmess";
                return false;
            }
            if (out.query[L"type"].empty()) out.query[L"type"] = L"tcp";
            return true;
        }
    }
    // query-style vmess://uuid@host:port?...
    const std::size_t at = body.find(L'@');
    if (at == std::wstring::npos) {
        error = L"Некорректная ссылка vmess";
        return false;
    }
    // reuse vless parser logic by constructing? Just parse manually.
    out.id = body.substr(0, at);
    std::wstring rest = body.substr(at + 1);
    const std::size_t hash = rest.find(L'#');
    if (hash != std::wstring::npos) { out.remark = UrlDecode(rest.substr(hash + 1)); rest = rest.substr(0, hash); }
    const std::size_t q = rest.find(L'?');
    std::wstring hp = q == std::wstring::npos ? rest : rest.substr(0, q);
    std::wstring query = q == std::wstring::npos ? L"" : rest.substr(q + 1);
    // parse host:port
    std::wstring hostPart, portText = L"443";
    if (!hp.empty() && hp[0] == L'[') {
        const std::size_t b = hp.find(L']');
        hostPart = hp.substr(1, b - 1);
        if (b + 2 <= hp.size()) portText = hp.substr(b + 2);
    } else {
        const std::size_t c = hp.rfind(L':');
        if (c != std::wstring::npos) { hostPart = hp.substr(0, c); portText = hp.substr(c + 1); }
        else hostPart = hp;
    }
    out.address = hostPart;
    try { out.port = std::stoi(portText); } catch (...) { out.port = 443; }
    out.query = ParseQuery(query);
    std::wstring& network = out.query[L"type"];
    if (network.empty()) network = L"tcp";
    std::wstring& security = out.query[L"security"];
    if (security.empty()) security = L"none";
    if (out.address.empty() || out.id.empty()) { error = L"Некорректная ссылка vmess"; return false; }
    return true;
}

bool ParseTrojanLink(const std::wstring& link, Vless& out, std::wstring& error) {
    out.protocol = L"trojan";
    const std::wstring body = link.substr(9);
    const std::size_t hash = body.find(L'#');
    const std::wstring beforeFragment = hash == std::wstring::npos ? body : body.substr(0, hash);
    out.remark = hash == std::wstring::npos ? L"" : UrlDecode(body.substr(hash + 1));
    const std::size_t q = beforeFragment.find(L'?');
    const std::wstring authority = q == std::wstring::npos ? beforeFragment : beforeFragment.substr(0, q);
    const std::wstring query = q == std::wstring::npos ? L"" : beforeFragment.substr(q + 1);
    const std::size_t at = authority.find(L'@');
    if (at == std::wstring::npos) { error = L"Некорректная ссылка trojan"; return false; }
    out.password = UrlDecode(authority.substr(0, at));
    std::wstring hostPort = authority.substr(at + 1);
    std::wstring portText = L"443";
    std::wstring hostPart;
    if (!hostPort.empty() && hostPort[0] == L'[') {
        const std::size_t b = hostPort.find(L']');
        hostPart = hostPort.substr(1, b - 1);
        if (b + 2 <= hostPort.size()) portText = hostPort.substr(b + 2);
    } else {
        const std::size_t c = hostPort.rfind(L':');
        if (c != std::wstring::npos) { hostPart = hostPort.substr(0, c); portText = hostPort.substr(c + 1); }
        else hostPart = hostPort;
    }
    out.address = hostPart;
    try { out.port = std::stoi(portText); } catch (...) { out.port = 443; }
    out.query = ParseQuery(query);
    if (out.query.find(L"security") == out.query.end()) out.query[L"security"] = L"tls";
    if (out.address.empty() || out.password.empty()) { error = L"Некорректная ссылка trojan"; return false; }
    return true;
}

bool ParseShadowsocksLink(const std::wstring& link, Vless& out, std::wstring& error) {
    out.protocol = L"shadowsocks";
    std::wstring body = link.substr(5);
    // strip fragment
    const std::size_t hash = body.find(L'#');
    if (hash != std::wstring::npos) { out.remark = UrlDecode(body.substr(hash + 1)); body = body.substr(0, hash); }
    // SIP002: ss://base64(method:password)@host:port or ss://method:password@host:port
    std::wstring userinfo, hostport;
    const std::size_t at = body.find(L'@');
    if (at != std::wstring::npos) {
        userinfo = UrlDecode(body.substr(0, at));
        hostport = body.substr(at + 1);
    } else {
        // whole base64
        const std::wstring decoded = Base64DecodeWide(body);
        const std::size_t a2 = decoded.find(L'@');
        if (a2 == std::wstring::npos) { error = L"Некорректная ссылка ss"; return false; }
        userinfo = decoded.substr(0, a2);
        hostport = decoded.substr(a2 + 1);
    }
    // userinfo may be base64(method:password) or method:password
    std::wstring methodPass = userinfo;
    if (userinfo.find(L':') == std::wstring::npos) {
        const std::wstring dec = Base64DecodeWide(userinfo);
        if (!dec.empty()) methodPass = dec;
    }
    const std::size_t colon = methodPass.find(L':');
    if (colon == std::wstring::npos) { error = L"Некорректная ссылка ss"; return false; }
    out.method = methodPass.substr(0, colon);
    out.password = methodPass.substr(colon + 1);
    // hostport may include query
    const std::size_t q = hostport.find(L'?');
    std::wstring hp = q == std::wstring::npos ? hostport : hostport.substr(0, q);
    std::wstring query = q == std::wstring::npos ? L"" : hostport.substr(q + 1);
    std::wstring hostPart, portText = L"8388";
    if (!hp.empty() && hp[0] == L'[') {
        const std::size_t b = hp.find(L']');
        hostPart = hp.substr(1, b - 1);
        if (b + 2 <= hp.size()) portText = hp.substr(b + 2);
    } else {
        const std::size_t c = hp.rfind(L':');
        if (c != std::wstring::npos) { hostPart = hp.substr(0, c); portText = hp.substr(c + 1); }
        else hostPart = hp;
    }
    out.address = hostPart;
    try { out.port = std::stoi(portText); } catch (...) { out.port = 8388; }
    out.query = ParseQuery(query);
    if (out.address.empty() || out.method.empty()) { error = L"Некорректная ссылка ss"; return false; }
    return true;
}

bool ParseSocksLink(const std::wstring& link, Vless& out, std::wstring& error) {
    out.protocol = L"socks";
    std::wstring body = link;
    // strip scheme
    std::size_t schemeEnd = body.find(L"://");
    if (schemeEnd == std::wstring::npos) { error = L"Некорректная ссылка socks"; return false; }
    body = body.substr(schemeEnd + 3);
    const std::size_t hash = body.find(L'#');
    if (hash != std::wstring::npos) { out.remark = UrlDecode(body.substr(hash + 1)); body = body.substr(0, hash); }
    const std::size_t q = body.find(L'?');
    std::wstring authority = q == std::wstring::npos ? body : body.substr(0, q);
    // user:pass@host:port
    std::wstring userinfo;
    std::wstring hostport = authority;
    const std::size_t at = authority.find(L'@');
    if (at != std::wstring::npos) {
        userinfo = authority.substr(0, at);
        hostport = authority.substr(at + 1);
        const std::size_t c = userinfo.find(L':');
        if (c != std::wstring::npos) { out.username = UrlDecode(userinfo.substr(0, c)); out.password = UrlDecode(userinfo.substr(c + 1)); }
        else out.username = UrlDecode(userinfo);
    }
    std::wstring hostPart, portText = L"1080";
    if (!hostport.empty() && hostport[0] == L'[') {
        const std::size_t b = hostport.find(L']');
        hostPart = hostport.substr(1, b - 1);
        if (b + 2 <= hostport.size()) portText = hostport.substr(b + 2);
    } else {
        const std::size_t c = hostport.rfind(L':');
        if (c != std::wstring::npos) { hostPart = hostport.substr(0, c); portText = hostport.substr(c + 1); }
        else hostPart = hostport;
    }
    out.address = hostPart;
    try { out.port = std::stoi(portText); } catch (...) { out.port = 1080; }
    if (out.address.empty()) { error = L"Некорректная ссылка socks"; return false; }
    return true;
}

bool ParseHttpLink(const std::wstring& link, Vless& out, std::wstring& error) {
    out.protocol = L"http";
    // reuse socks parser logic by treating http as proxy with host:port
    std::wstring body = link;
    std::size_t schemeEnd = body.find(L"://");
    if (schemeEnd == std::wstring::npos) { error = L"Некорректная ссылка http"; return false; }
    body = body.substr(schemeEnd + 3);
    const std::size_t hash = body.find(L'#');
    if (hash != std::wstring::npos) { out.remark = UrlDecode(body.substr(hash + 1)); body = body.substr(0, hash); }
    const std::size_t q = body.find(L'?');
    std::wstring authority = q == std::wstring::npos ? body : body.substr(0, q);
    std::wstring userinfo;
    std::wstring hostport = authority;
    const std::size_t at = authority.find(L'@');
    if (at != std::wstring::npos) {
        userinfo = authority.substr(0, at);
        hostport = authority.substr(at + 1);
        const std::size_t c = userinfo.find(L':');
        if (c != std::wstring::npos) { out.username = UrlDecode(userinfo.substr(0, c)); out.password = UrlDecode(userinfo.substr(c + 1)); }
        else out.username = UrlDecode(userinfo);
    }
    std::wstring hostPart, portText = L"8080";
    if (!hostport.empty() && hostport[0] == L'[') {
        const std::size_t b = hostport.find(L']');
        hostPart = hostport.substr(1, b - 1);
        if (b + 2 <= hostport.size()) portText = hostport.substr(b + 2);
    } else {
        const std::size_t c = hostport.rfind(L':');
        if (c != std::wstring::npos) { hostPart = hostport.substr(0, c); portText = hostport.substr(c + 1); }
        else hostPart = hostport;
    }
    out.address = hostPart;
    try { out.port = std::stoi(portText); } catch (...) { out.port = 8080; }
    if (out.address.empty()) { error = L"Некорректная ссылка http"; return false; }
    if (link.find(L"https://") == 0) out.query[L"security"] = L"tls";
    return true;
}

bool ParseXray(const std::wstring& raw, Vless& out, std::wstring& error) {
    const std::wstring link = Trim(raw);
    const std::wstring lower = Lower(link);
    std::wstring scheme;
    if (lower.compare(0, 8, L"vless://") == 0) scheme = L"vless";
    else if (lower.compare(0, 8, L"vmess://") == 0) scheme = L"vmess";
    else if (lower.compare(0, 9, L"trojan://") == 0) scheme = L"trojan";
    else if (lower.compare(0, 5, L"ss://") == 0) scheme = L"shadowsocks";
    else if (lower.compare(0, 8, L"socks://") == 0 || lower.compare(0, 9, L"socks5://") == 0 ||
             lower.compare(0, 10, L"socks5h://") == 0) scheme = L"socks";
    else if (lower.compare(0, 7, L"http://") == 0 || lower.compare(0, 8, L"https://") == 0) scheme = L"http";
    else {
        error = L"Поддерживаются ссылки vless://, vmess://, trojan://, ss://, socks://, http(s):// и olcrtc://";
        return false;
    }
    out.protocol = scheme;
    if (scheme == L"vmess") return ParseVmessLink(link, out, error);
    if (scheme == L"trojan") return ParseTrojanLink(link, out, error);
    if (scheme == L"shadowsocks") return ParseShadowsocksLink(link, out, error);
    if (scheme == L"socks") return ParseSocksLink(link, out, error);
    if (scheme == L"http") return ParseHttpLink(link, out, error);
    if (Lower(link).compare(0, 8, L"vless://") != 0) {
        error = L"Поддерживаются ссылки vless://, vmess://, trojan://, ss://, socks://, http(s):// и olcrtc://";
        return false;
    }
    out.protocol = L"vless";
    const std::wstring body = link.substr(8);
    const std::size_t hash = body.find(L'#');
    const std::wstring beforeFragment = body.substr(0, hash);
    out.remark = hash == std::wstring::npos ? L"" : UrlDecode(body.substr(hash + 1));
    const std::size_t question = beforeFragment.find(L'?');
    const std::wstring authority = beforeFragment.substr(0, question);
    const std::wstring query = question == std::wstring::npos ? L"" : beforeFragment.substr(question + 1);
    const std::size_t at = authority.find(L'@');
    if (at == std::wstring::npos || at == 0) {
        error = L"В ссылке VLESS отсутствуют UUID или адрес сервера";
        return false;
    }
    out.id = authority.substr(0, at);
    std::wstring hostPort = authority.substr(at + 1);
    std::wstring portText;
    if (!hostPort.empty() && hostPort[0] == L'[') {
        const std::size_t bracket = hostPort.find(L']');
        if (bracket == std::wstring::npos || bracket + 1 >= hostPort.size() || hostPort[bracket + 1] != L':') {
            error = L"Некорректный адрес сервера";
            return false;
        }
        out.address = hostPort.substr(1, bracket - 1);
        portText = hostPort.substr(bracket + 2);
    } else {
        const std::size_t colon = hostPort.rfind(L':');
        if (colon == std::wstring::npos || colon == 0) {
            error = L"В ссылке VLESS не указан порт";
            return false;
        }
        out.address = hostPort.substr(0, colon);
        portText = hostPort.substr(colon + 1);
    }
    wchar_t* end = nullptr;
    const long port = wcstol(portText.c_str(), &end, 10);
    if (!end || *end != L'\0' || port < 1 || port > 65535) {
        error = L"Порт VLESS должен быть числом от 1 до 65535";
        return false;
    }
    if (out.id.size() != 36 || out.address.empty()) {
        error = L"Некорректный UUID или адрес сервера";
        return false;
    }
    for (std::size_t i = 0; i < out.id.size(); ++i) {
        const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
        if (separator ? out.id[i] != L'-' : !iswxdigit(out.id[i])) {
            error = L"Некорректный UUID VLESS";
            return false;
        }
    }
    out.port = static_cast<int>(port);
    out.query = ParseQuery(query);
    std::wstring& network = out.query[L"type"];
    if (network.empty()) network = L"tcp";
    network = Lower(network);
    if (network == L"h2" || network == L"http" || network == L"splithttp")
        network = L"xhttp";
    if (network == L"raw") network = L"tcp";
    if (network == L"websocket") network = L"ws";
    if (network == L"mkcp") network = L"kcp";
    const wchar_t* supportedNetworks[] = {
        L"tcp", L"ws", L"grpc", L"httpupgrade", L"xhttp", L"kcp"
    };
    if (std::find_if(std::begin(supportedNetworks), std::end(supportedNetworks),
        [&](const wchar_t* value) { return network == value; }) == std::end(supportedNetworks)) {
        error = L"Тип транспорта VLESS не поддерживается";
        return false;
    }
    std::wstring& security = out.query[L"security"];
    if (security.empty()) security = L"none";
    security = Lower(security);
    if (security == L"xtls") security = L"tls";
    if (security != L"none" && security != L"tls" && security != L"reality") {
        error = L"Тип защиты VLESS не поддерживается";
        return false;
    }
    if (security == L"reality" && network != L"tcp" && network != L"grpc" && network != L"xhttp") {
        error = L"REALITY поддерживается только с RAW/TCP, gRPC и XHTTP";
        return false;
    }
    if (!out.query[L"flow"].empty() &&
        (network != L"tcp" || (security != L"tls" && security != L"reality"))) {
        error = L"VLESS flow поддерживается только с RAW/TCP и TLS";
        return false;
    }
    return true;
}

bool ParseOlcrtc(const std::wstring& raw, Olcrtc& out, std::wstring& error) {
    const std::wstring link = Trim(raw);
    if (Lower(link).compare(0, 9, L"olcrtc://") != 0) {
        error = L"Поддерживаются ссылки vless:// и olcrtc://";
        return false;
    }
    const std::wstring body = link.substr(9);
    const std::size_t hash = body.find(L'#');
    const std::size_t at = body.find(L'@');
    if (hash == std::wstring::npos || at == std::wstring::npos || at >= hash) {
        error = L"Некорректная ссылка olcrtc: проверьте комнату и ключ";
        return false;
    }
    const std::wstring authority = body.substr(0, at);
    const std::wstring fragment = body.substr(hash + 1);
    const std::size_t dollar = fragment.find(L'$');
    out.key = fragment.substr(0, dollar);
    out.remark = dollar == std::wstring::npos ? L"" : fragment.substr(dollar + 1);
    out.room = body.substr(at + 1, hash - at - 1);
    const std::size_t question = authority.find(L'?');
    out.provider = Lower(authority.substr(0, question));
    std::wstring transport = question == std::wstring::npos ? L"" : authority.substr(question + 1);
    const std::size_t payloadStart = transport.find(L'<');
    if (payloadStart != std::wstring::npos) {
        const std::size_t payloadEnd = transport.find(L'>', payloadStart);
        if (payloadEnd != std::wstring::npos) {
            out.payload = ParseQuery(transport.substr(payloadStart + 1, payloadEnd - payloadStart - 1));
            transport = transport.substr(0, payloadStart);
        }
    }
    out.transport = Lower(transport);
    const wchar_t* providers[] = { L"ktalk", L"mtslink", L"dion", L"salutejazz", L"vkcalls", L"jitsi", L"telemost", L"wbstream", L"none" };
    const wchar_t* transports[] = { L"datachannel", L"vp8channel", L"seichannel", L"videochannel" };
    const bool providerOk = std::find_if(std::begin(providers), std::end(providers),
        [&](const wchar_t* value) { return out.provider == value; }) != std::end(providers);
    const bool transportOk = std::find_if(std::begin(transports), std::end(transports),
        [&](const wchar_t* value) { return out.transport == value; }) != std::end(transports);
    if (!providerOk || !transportOk || out.room.empty() || out.key.size() != 64) {
        error = L"Некорректная ссылка olcrtc: проверьте провайдера, транспорт, комнату и 64-символьный ключ";
        return false;
    }
    for (wchar_t ch : out.key) {
        if (!iswxdigit(ch)) {
            error = L"Ключ olcrtc должен содержать только шестнадцатеричные символы";
            return false;
        }
    }
    return true;
}

bool ParseProfile(const std::wstring& link, Vless& vless, Olcrtc& olcrtc,
    bool& isOlcrtc, std::wstring& error) {
    isOlcrtc = Lower(Trim(link)).compare(0, 9, L"olcrtc://") == 0;
    if (isOlcrtc) return ParseOlcrtc(link, olcrtc, error);
    return ParseXray(link, vless, error);
}

std::wstring ProfileName(const std::wstring& link) {
    Vless vless;
    Olcrtc olcrtc;
    std::wstring error;
    bool isOlcrtc = false;
    if (ParseProfile(link, vless, olcrtc, isOlcrtc, error)) {
        if (isOlcrtc && !olcrtc.remark.empty()) return olcrtc.remark;
        if (!isOlcrtc && !vless.remark.empty()) return vless.remark;
        return isOlcrtc ? olcrtc.provider + L" · " + olcrtc.transport : vless.address;
    }
    return L"Сервер";
}

std::wstring ProfileDetail(const std::wstring& link) {
    Vless vless;
    Olcrtc olcrtc;
    std::wstring error;
    bool isOlcrtc = false;
    if (!ParseProfile(link, vless, olcrtc, isOlcrtc, error)) return L"Ссылка не распознана";
    if (isOlcrtc) return L"olcrtc · " + olcrtc.provider + L" / " + olcrtc.transport;
    const std::wstring security = vless.query[L"security"];
    const std::wstring network = vless.query[L"type"];
    const std::wstring proto = vless.protocol.empty() ? L"vless" : vless.protocol;
    if (proto == L"shadowsocks" || proto == L"socks" || proto == L"http")
        return proto + L" В· " + vless.address + L":" + std::to_wstring(vless.port);
    return proto + L" В· " + vless.address + L":" + std::to_wstring(vless.port) + L" В· " +
        Lower(security.empty() ? (vless.query[L"security"].empty() ? L"none" : vless.query[L"security"]) : security) + L"/" + Lower(network.empty() ? L"tcp" : network);
}

Profile* FindProfile(const std::wstring& id) {
    for (auto& profile : g_profiles) if (profile.id == id) return &profile;
    return nullptr;
}

Subscription* FindSubscription(const std::wstring& id) {
    for (auto& subscription : g_subscriptions) if (subscription.id == id) return &subscription;
    return nullptr;
}

std::wstring JsonBool(bool value);

std::wstring HostOfUrl(const std::wstring& url) {
    URL_COMPONENTS components = {};
    components.dwStructSize = sizeof(components);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &components) ||
        !components.lpszHostName || !components.dwHostNameLength)
        return url;
    return std::wstring(components.lpszHostName, components.dwHostNameLength);
}

std::uint64_t NextRefreshAt(const Subscription& subscription) {
    const std::uint64_t base = subscription.updatedAt ? subscription.updatedAt : subscription.addedAt;
    const std::uint64_t byInterval = !subscription.updatedAt
        ? base
        : subscription.refreshMinutes > 0
            ? base + static_cast<std::uint64_t>((std::max)(subscription.refreshMinutes, 15)) * 60 * 1000
            : 0;
    const auto attempt = g_lastAutoAttempt.find(subscription.id);
    const std::uint64_t retryAt = attempt == g_lastAutoAttempt.end()
        ? 0 : attempt->second + 5 * 60 * 1000;
    return (std::max)(byInterval, retryAt);
}

std::wstring PingStateJson() {
    std::wostringstream json;
    json << L"{\"running\":" << JsonBool(g_pingRunning)
        << L",\"index\":" << g_pingIndex
        << L",\"total\":" << g_pingTotal
        << L",\"profileId\":" << JsonQuote(g_pingProfileId)
        << L",\"results\":{";
    bool first = true;
    for (const auto& result : g_pingResults) {
        if (!first) json << L',';
        first = false;
        json << JsonQuote(result.first) << L':' << result.second;
    }
    json << L"}}";
    return json.str();
}

std::wstring ProfileStateJson() {
    std::wostringstream json;
    json << L"{\"connectedAt\":" << g_connectedAt
        << L",\"vpnState\":" << JsonQuote(g_vpnState)
        << L",\"selectedProfileId\":" << JsonQuote(g_selectedId)
        << L",\"activeProfileId\":" << JsonQuote(g_activeId)
        << L",\"connectionMode\":" << JsonQuote(g_connectionMode)
        << L",\"latency\":" << g_latency
        << L",\"latencyProbeRunning\":" << JsonBool(g_latencyProbeInFlight.load())
        << L",\"ping\":" << PingStateJson()
        << L",\"profiles\":[";
    std::map<std::wstring, std::wstring> subscriptionNames;
    for (const auto& subscription : g_subscriptions)
        subscriptionNames[subscription.id] = subscription.name;
    for (std::size_t i = 0; i < g_profiles.size(); ++i) {
        const Profile& profile = g_profiles[i];
        Vless vless;
        Olcrtc olcrtc;
        std::wstring error;
        bool isOlcrtc = false;
        ParseProfile(profile.link, vless, olcrtc, isOlcrtc, error);
        if (i) json << L',';
        json << L"{\"id\":" << JsonQuote(profile.id)
            << L",\"name\":" << JsonQuote(profile.name.empty() ? ProfileName(profile.link) : profile.name)
            << L",\"detail\":" << JsonQuote(ProfileDetail(profile.link))
            << L",\"source\":" << JsonQuote(profile.source)
            << L",\"fromSubscription\":" << JsonBool(!profile.subscriptionId.empty())
            << L",\"subscriptionId\":"
            << (profile.subscriptionId.empty() ? L"null" : JsonQuote(profile.subscriptionId))
            << L",\"subscriptionName\":" << JsonQuote(subscriptionNames[profile.subscriptionId])
            << L",\"type\":" << JsonQuote(isOlcrtc ? L"olcrtc" :
                (vless.protocol.empty() ? L"vless" : vless.protocol))
            << L",\"address\":" << JsonQuote(isOlcrtc ? olcrtc.room : vless.address)
            << L",\"port\":" << (isOlcrtc ? 0 : vless.port)
            << L",\"network\":" << JsonQuote(isOlcrtc ? olcrtc.transport :
                vless.query[L"type"])
            << L",\"security\":" << JsonQuote(isOlcrtc ? L"olcrtc" :
                vless.query[L"security"])
            << L",\"sni\":" << JsonQuote(vless.query.count(L"sni") ? vless.query[L"sni"] : L"")
            << L",\"provider\":" << JsonQuote(isOlcrtc ? olcrtc.provider : L"")
            << L",\"transport\":" << JsonQuote(isOlcrtc ? olcrtc.transport : L"")
            << L",\"room\":" << JsonQuote(isOlcrtc ? olcrtc.room : L"")
            << L",\"link\":" << JsonQuote(profile.link) << L'}';
    }
    json << L"],\"subscriptions\":[";
    for (std::size_t i = 0; i < g_subscriptions.size(); ++i) {
        const Subscription& subscription = g_subscriptions[i];
        if (i) json << L',';
        json << L"{\"id\":" << JsonQuote(subscription.id)
            << L",\"name\":" << JsonQuote(subscription.name)
            << L",\"url\":" << JsonQuote(subscription.url)
            << L",\"host\":" << JsonQuote(HostOfUrl(subscription.url))
            << L",\"refreshMinutes\":" << subscription.refreshMinutes
            << L",\"supportUrl\":" << JsonQuote(subscription.supportUrl)
            << L",\"addedAt\":" << subscription.addedAt
            << L",\"updatedAt\":" << subscription.updatedAt
            << L",\"nextRefreshAt\":" << NextRefreshAt(subscription)
            << L",\"loading\":" << JsonBool(g_loadingSubscriptions.count(subscription.id) != 0)
            << L",\"count\":" << std::count_if(g_profiles.begin(), g_profiles.end(),
                [&](const Profile& profile) { return profile.subscriptionId == subscription.id; })
            << L'}';
    }
    json << L"]}";
    return json.str();
}

std::wstring InitialStateJson() {
    std::wostringstream json;
    json << L"{\"state\":" << ProfileStateJson()
        << L",\"coreVersion\":" << JsonQuote(g_xrayVersion)
        << L",\"olcrtcVersion\":" << JsonQuote(g_olcrtcVersion)
        << L",\"appVersion\":" << JsonQuote(APP_VERSION) << L",\"journalEnabled\":"
        << (g_journalEnabled.load() ? L"true" : L"false")
        << L",\"hwidEnabled\":" << (g_hwidEnabled.load() ? L"true" : L"false")
        << L",\"hwid\":" << JsonQuote(g_hwid)
        << L",\"userAgent\":" << JsonQuote(CurrentUserAgent())
        << L",\"defaultUserAgent\":" << JsonQuote(kDefaultUserAgent) << L'}';
    return json.str();
}

void EnsureDirectories() {
    wchar_t root[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, root, ARRAYSIZE(root));
    PathRemoveFileSpecW(root);
    g_root = root;
    if (!g_childJob) {
        g_childJob = CreateJobObjectW(nullptr, nullptr);
        if (g_childJob) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
            limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!SetInformationJobObject(g_childJob, JobObjectExtendedLimitInformation,
                &limit, sizeof(limit))) {
                CloseHandle(g_childJob);
                g_childJob = nullptr;
            }
        }
    }
    wchar_t local[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
    g_dataDir = length && length < ARRAYSIZE(local) ? local : g_root;
    g_dataDir += L"\\NodewayVPN";
    CreateDirectoryW(g_dataDir.c_str(), nullptr);
    std::wofstream coreLog(g_dataDir + L"\\core.log", std::ios::trunc);
    coreLog.close();
    g_storePath = g_root + L"\\profiles.db";
    g_configPath = g_dataDir + L"\\xray.json";
    g_olcrtcConfigPath = g_dataDir + L"\\olcrtc.yaml";
}

// Раздельное туннелирование по процессам: режим all | allow | exclude и полные пути к .exe.
struct SplitConfig {
    std::wstring mode;
    std::vector<std::wstring> apps;
};
std::wstring g_splitMode = L"all";
std::vector<std::wstring> g_splitApps;

bool IsValidSplitPath(const std::wstring& path) {
    if (path.size() < 7 || path.size() > 520) return false;
    const bool drive = iswalpha(path[0]) && path[1] == L':' && path[2] == L'\\';
    const bool unc = path.compare(0, 2, L"\\\\") == 0;
    if (!drive && !unc) return false;
    if (Lower(path.substr(path.size() - 4)) != L".exe") return false;
    return std::none_of(path.begin(), path.end(), [](wchar_t ch) {
        return ch < L' ' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|' || ch == L'*' || ch == L'?';
    });
}

// Удаляет временные файлы profiles.db.tmp-*, оставшиеся после неудачной записи или сбоя.
// Вызывается только после проверки единственного экземпляра приложения.
void RemoveStaleStoreTempFiles() {
    const std::size_t slash = g_storePath.find_last_of(L'\\');
    const std::wstring directory = slash == std::wstring::npos ? L"" : g_storePath.substr(0, slash + 1);
    WIN32_FIND_DATAW data = {};
    HANDLE find = FindFirstFileW((g_storePath + L".tmp-*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            DeleteFileW((directory + data.cFileName).c_str());
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

void LoadStore() {
    RemoveStaleStoreTempFiles();
    std::wifstream file(g_storePath.c_str());
    std::wstring line;
    while (std::getline(file, line)) {
        std::wistringstream row(line);
        std::wstring kind;
        std::getline(row, kind, L'\t');
        if (kind == L"P") {
            std::wstring id, name, link, source, subscriptionId;
            std::getline(row, id, L'\t');
            std::getline(row, name, L'\t');
            std::getline(row, link, L'\t');
            std::getline(row, source, L'\t');
            std::getline(row, subscriptionId, L'\t');
            Profile profile = { Base64Decode(id), Base64Decode(name), Base64Decode(link), source,
                Base64Decode(subscriptionId) };
            Vless vless;
            Olcrtc olcrtc;
            std::wstring error;
            bool isOlcrtc = false;
            if (!profile.id.empty() && ParseProfile(profile.link, vless, olcrtc, isOlcrtc, error))
                g_profiles.push_back(profile);
        } else if (kind == L"U") {
            std::wstring id, name, url, refreshMinutes, supportUrl, addedAt, updatedAt;
            std::getline(row, id, L'\t');
            std::getline(row, name, L'\t');
            std::getline(row, url, L'\t');
            std::getline(row, refreshMinutes, L'\t');
            std::getline(row, supportUrl, L'\t');
            std::getline(row, addedAt, L'\t');
            std::getline(row, updatedAt, L'\t');
            wchar_t* end = nullptr;
            const long minutes = wcstol(refreshMinutes.c_str(), &end, 10);
            Subscription subscription = {
                Base64Decode(id), Base64Decode(url), Base64Decode(name),
                end && *end == L'\0' && minutes > 0 && minutes <= 525600
                    ? static_cast<int>(minutes) : 0,
                Base64Decode(supportUrl),
                _wtoi64(addedAt.c_str()) > 0 ? static_cast<std::uint64_t>(_wtoi64(addedAt.c_str())) : UnixTimeMs(),
                _wtoi64(updatedAt.c_str()) > 0 ? static_cast<std::uint64_t>(_wtoi64(updatedAt.c_str())) : 0
            };
            if (!subscription.id.empty() &&
                (Lower(subscription.url).compare(0, 7, L"http://") == 0 ||
                    Lower(subscription.url).compare(0, 8, L"https://") == 0))
                g_subscriptions.push_back(std::move(subscription));
        } else if (kind == L"S") {
            std::wstring value;
            std::getline(row, value);
            g_selectedId = Base64Decode(value);
        } else if (kind == L"T") {
            std::wstring value;
            std::getline(row, value);
            const std::wstring theme = Base64Decode(value);
            if (theme == L"light" || theme == L"dark" || theme == L"system") g_theme = theme;
        } else if (kind == L"J") {
            std::wstring value;
            std::getline(row, value);
            g_journalEnabled = value == L"1";
        } else if (kind == L"H") {
            std::wstring value;
            std::getline(row, value);
            g_hwidEnabled = value == L"1";
        } else if (kind == L"UA") {
            std::wstring value;
            std::getline(row, value);
            const std::wstring userAgent = Trim(Base64Decode(value));
            if (userAgent.empty()) g_userAgent = kDefaultUserAgent;
            else if (IsValidUserAgent(userAgent)) g_userAgent = userAgent;
        } else if (kind == L"M") {
            std::wstring value;
            std::getline(row, value);
            const std::wstring mode = Base64Decode(value);
            if (mode == L"vpn" || mode == L"socks5") g_connectionMode = mode;
        } else if (kind == L"X") {
            std::wstring value;
            std::getline(row, value);
            const std::wstring mode = Base64Decode(value);
            if (mode == L"all" || mode == L"allow" || mode == L"exclude") g_splitMode = mode;
        } else if (kind == L"A") {
            std::wstring value;
            std::getline(row, value);
            const std::wstring path = Base64Decode(value);
            if (IsValidSplitPath(path) && g_splitApps.size() < 500) g_splitApps.push_back(path);
        } else if (kind == L"V") {
            std::wstring version, fileName, sizeStr, url;
            std::getline(row, version, L'\t');
            std::getline(row, fileName, L'\t');
            std::getline(row, sizeStr, L'\t');
            std::getline(row, url, L'\t');
            g_updateVersion = Base64Decode(version);
            g_updateFileName = Base64Decode(fileName);
            g_updateFileSize = _wtoi64(sizeStr.c_str()) > 0 ? static_cast<std::uint64_t>(_wtoi64(sizeStr.c_str())) : 0;
            g_updateDownloadUrl = Base64Decode(url);
        } else if (kind == L"L") {
            std::wstring value;
            std::getline(row, value);
            g_updateLastCheck = _wtoi64(value.c_str()) > 0 ? static_cast<std::uint64_t>(_wtoi64(value.c_str())) : 0;
        }
    }
    if (!g_selectedId.empty() && !FindProfile(g_selectedId)) g_selectedId.clear();
}

bool SaveStore() {
    std::lock_guard<std::mutex> lock(g_storeMutex);
    const std::wstring tempPath = g_storePath + L".tmp-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(++g_storeSequence);
    std::wostringstream file;
    for (const auto& profile : g_profiles) {
        file << L"P\t" << Base64Encode(profile.id) << L'\t'
            << Base64Encode(profile.name) << L'\t' << Base64Encode(profile.link)
            << L'\t' << (profile.source.empty() ? L"manual" : profile.source)
            << L'\t' << Base64Encode(profile.subscriptionId) << L"\n";
    }
    for (const auto& subscription : g_subscriptions) {
        file << L"U\t" << Base64Encode(subscription.id) << L'\t'
            << Base64Encode(subscription.name) << L'\t' << Base64Encode(subscription.url)
            << L'\t' << subscription.refreshMinutes << L'\t'
            << Base64Encode(subscription.supportUrl) << L'\t' << subscription.addedAt
            << L'\t' << subscription.updatedAt << L"\n";
    }
    file << L"S\t" << Base64Encode(g_selectedId) << L"\n";
    file << L"T\t" << Base64Encode(g_theme) << L"\n";
    file << L"J\t" << (g_journalEnabled.load() ? L"1" : L"0") << L"\n";
    file << L"H\t" << (g_hwidEnabled.load() ? L"1" : L"0") << L"\n";
    file << L"UA\t" << Base64Encode(CurrentUserAgent()) << L"\n";
    file << L"M\t" << Base64Encode(g_connectionMode) << L"\n";
    file << L"X\t" << Base64Encode(g_splitMode) << L"\n";
    for (const auto& app : g_splitApps) file << L"A\t" << Base64Encode(app) << L"\n";
    if (!g_updateVersion.empty()) {
        file << L"V\t" << Base64Encode(g_updateVersion) << L'\t'
            << Base64Encode(g_updateFileName) << L'\t' << g_updateFileSize << L'\t'
            << Base64Encode(g_updateDownloadUrl) << L"\n";
    }
    file << L"L\t" << g_updateLastCheck << L"\n";
    // Временный файл пишем через CreateFileW: дескриптор CRT-потока наследуется дочерними
    // процессами (xray, olcrtc запускаются с bInheritHandles=TRUE в других потоках),
    // и тогда переименование и удаление файла завершаются ошибкой, а файл остаётся на диске.
    const std::string bytes = WideToUtf8(file.str());
    HANDLE handle = CreateFileW(tempPath.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0);
    bool written = true;
    for (std::size_t offset = 0; offset < bytes.size() && written;) {
        DWORD chunk = 0;
        written = WriteFile(handle, bytes.data() + offset,
            static_cast<DWORD>((std::min)(bytes.size() - offset, static_cast<std::size_t>(1u << 20))),
            &chunk, nullptr) && chunk > 0;
        offset += chunk;
    }
    written = written && FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!written) {
        DeleteFileW(tempPath.c_str());
        return false;
    }
    // Антивирус или индексатор могут кратко удерживать файл, поэтому несколько попыток.
    bool moved = false;
    for (int attempt = 0; attempt < 5 && !moved; ++attempt) {
        if (attempt) Sleep(50);
        moved = MoveFileExW(tempPath.c_str(), g_storePath.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    }
    if (!moved) {
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}

std::wstring YamlQuote(const std::wstring& value) {
    std::wstring result = L"\"";
    for (wchar_t ch : value) {
        if (ch == L'\\' || ch == L'"') result.push_back(L'\\');
        if (ch == L'\n' || ch == L'\r') continue;
        result.push_back(ch);
    }
    result.push_back(L'"');
    return result;
}

bool IsDigits(const std::wstring& value) {
    return !value.empty() && std::all_of(value.begin(), value.end(),
        [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; });
}

std::wstring BuildOlcrtcYaml(const Olcrtc& profile, int socksPort = 10808) {
    std::wostringstream yaml;
    yaml << L"mode: cnc\nauth:\n  provider: " << profile.provider
        << L"\nroom:\n  id: " << YamlQuote(profile.room)
        << L"\ncrypto:\n  key: " << YamlQuote(profile.key)
        << L"\nnet:\n  transport: " << profile.transport
        << L"\n  dns: \"8.8.8.8:53\"\n";
    const wchar_t* numeric[][2] = {
        { L"vp8-fps", L"fps" }, { L"vp8-batch", L"batch_size" },
        { L"fps", L"fps" }, { L"batch", L"batch_size" },
        { L"frag", L"fragment_size" }, { L"ack-ms", L"ack_timeout_ms" },
        { L"video-w", L"width" }, { L"video-h", L"height" },
        { L"video-fps", L"fps" }, { L"video-qr-size", L"qr_size" },
        { L"video-qr-recovery", L"qr_recovery" }, { L"video-tile-module", L"tile_module" },
        { L"video-tile-rs", L"tile_rs" }
    };
    bool vp8 = false;
    bool sei = false;
    bool video = false;
    for (const auto& item : numeric) {
        const auto found = profile.payload.find(item[0]);
        if (found == profile.payload.end()) continue;
        if (!IsDigits(found->second)) continue;
        if (std::wstring(item[0]).find(L"vp8-") == 0) {
            if (!vp8) { yaml << L"vp8:\n"; vp8 = true; }
        } else if (std::wstring(item[0]).find(L"video-") == 0) {
            if (!video) { yaml << L"video:\n"; video = true; }
        } else {
            if (!sei) { yaml << L"sei:\n"; sei = true; }
        }
        const wchar_t* section = std::wstring(item[0]).find(L"vp8-") == 0 ? L"  " : L"  ";
        yaml << section << item[1] << L": " << found->second << L'\n';
    }
    const auto codec = profile.payload.find(L"video-codec");
    if (codec != profile.payload.end() &&
        (codec->second == L"vp8" || codec->second == L"vp9" || codec->second == L"h264" || codec->second == L"av1")) {
        if (!video) yaml << L"video:\n";
        yaml << L"  codec: " << codec->second << L'\n';
    }
    yaml << L"socks:\n  host: \"127.0.0.1\"\n  port: " << socksPort << L"\n";
    return yaml.str();
}

std::wstring JsonBool(bool value) {
    return value ? L"true" : L"false";
}

std::wstring QueryValue(const Vless& profile, const std::wstring& key, const std::wstring& fallback = L"") {
    const auto found = profile.query.find(key);
    return found == profile.query.end() ? fallback : found->second;
}

// Xray требует прямые слэши в путях правила "process".
std::wstring ProcessRulePath(std::wstring path) {
    std::replace(path.begin(), path.end(), L'\\', L'/');
    return path;
}

// Элементы правила "process": полный путь, путь в нижнем регистре (Xray различает регистр)
// и имя файла без .exe.
std::wstring SplitProcessList(const std::vector<std::wstring>& apps) {
    std::set<std::wstring> items;
    for (const auto& app : apps) {
        const std::wstring path = ProcessRulePath(app);
        items.insert(path);
        items.insert(Lower(path));
        std::wstring name = path.substr(path.find_last_of(L'/') + 1);
        if (name.size() > 4 && Lower(name.substr(name.size() - 4)) == L".exe") name.resize(name.size() - 4);
        if (!name.empty()) {
            items.insert(name);
            items.insert(Lower(name));
        }
    }
    std::wstring list;
    for (const auto& item : items) {
        if (!list.empty()) list += L',';
        list += JsonQuote(item);
    }
    return list;
}

std::wstring BuildXrayConfig(const Vless* vless, int socksPort,
    bool socksOnly = false, int listenPort = 10809, const SplitConfig* split = nullptr,
    int apiPort = 0) {
    const bool splitExclude = split && !socksOnly && split->mode == L"exclude" && !split->apps.empty();
    const bool splitAllow = split && !socksOnly && split->mode == L"allow" && !split->apps.empty();
    std::wstring outbound;
    if (vless) {
        std::wstring network = Lower(QueryValue(*vless, L"type", L"tcp"));
        if (network == L"raw") network = L"tcp";
        if (network == L"websocket") network = L"ws";
        if (network == L"kcp") network = L"mkcp";
        if (network == L"splithttp" || network == L"h2" || network == L"http") network = L"xhttp";
        const std::wstring method = network == L"tcp" ? L"raw" :
            network == L"ws" ? L"websocket" :
            network == L"kcp" ? L"mkcp" : network;
        const std::wstring security = Lower(QueryValue(*vless, L"security", L"none"));
        std::wostringstream stream;
        stream << L"{\"method\":" << JsonQuote(method) << L",\"security\":" << JsonQuote(security);
        if (security == L"tls") {
            stream << L",\"tlsSettings\":{\"serverName\":" << JsonQuote(QueryValue(*vless, L"sni", vless->address))
                << L",\"allowInsecure\":" << JsonBool(QueryValue(*vless, L"allowInsecure") == L"1" ||
                    Lower(QueryValue(*vless, L"allowInsecure")) == L"true");
            if (!QueryValue(*vless, L"fp").empty())
                stream << L",\"fingerprint\":" << JsonQuote(QueryValue(*vless, L"fp"));
            const std::wstring alpn = QueryValue(*vless, L"alpn");
            if (!alpn.empty()) {
                stream << L",\"alpn\":[";
                std::size_t start = 0;
                bool first = true;
                while (start <= alpn.size()) {
                    const std::size_t end = alpn.find(L',', start);
                    if (!first) stream << L',';
                    stream << JsonQuote(Trim(alpn.substr(start,
                        end == std::wstring::npos ? std::wstring::npos : end - start)));
                    first = false;
                    if (end == std::wstring::npos) break;
                    start = end + 1;
                }
                stream << L']';
            }
            stream << L'}';
        } else if (security == L"reality") {
            stream << L",\"realitySettings\":{\"show\":false,\"serverName\":"
                << JsonQuote(QueryValue(*vless, L"sni", vless->address))
                << L",\"fingerprint\":" << JsonQuote(QueryValue(*vless, L"fp", L"chrome"))
                << L",\"publicKey\":" << JsonQuote(QueryValue(*vless, L"pbk"))
                << L",\"shortId\":" << JsonQuote(QueryValue(*vless, L"sid"))
                << L",\"spiderX\":" << JsonQuote(QueryValue(*vless, L"spx", L"/")) << L'}';
        }
        if (network == L"ws") {
            const std::wstring host = QueryValue(*vless, L"host");
            stream << L",\"wsSettings\":{\"path\":" << JsonQuote(QueryValue(*vless, L"path", L"/"));
            if (!host.empty()) stream << L",\"host\":" << JsonQuote(host);
            stream << L'}';
        } else if (network == L"grpc") {
            stream << L",\"grpcSettings\":{\"serviceName\":"
                << JsonQuote(QueryValue(*vless, L"serviceName", QueryValue(*vless, L"path")))
                << L",\"authority\":" << JsonQuote(QueryValue(*vless, L"authority"))
                << L",\"multiMode\":" << JsonBool(QueryValue(*vless, L"mode") == L"multi") << L'}';
        } else if (network == L"xhttp" || network == L"splithttp") {
            stream << L",\"xhttpSettings\":{\"path\":" << JsonQuote(QueryValue(*vless, L"path", L"/"))
                << L",\"host\":" << JsonQuote(QueryValue(*vless, L"host"))
                << L",\"mode\":" << JsonQuote(QueryValue(*vless, L"mode", L"auto")) << L'}';
        } else if (network == L"httpupgrade") {
            stream << L",\"httpupgradeSettings\":{\"path\":" << JsonQuote(QueryValue(*vless, L"path", L"/"))
                << L",\"host\":" << JsonQuote(QueryValue(*vless, L"host")) << L'}';
        } else if (network == L"mkcp") {
            stream << L",\"kcpSettings\":{";
            const std::wstring headerType = QueryValue(*vless, L"headerType");
            const std::wstring seed = QueryValue(*vless, L"seed");
            bool hasKcpField = false;
            if (!headerType.empty()) {
                stream << L"\"header\":{\"type\":" << JsonQuote(headerType) << L"}";
                hasKcpField = true;
            }
            if (!seed.empty()) {
                if (hasKcpField) stream << L',';
                stream << L"\"seed\":" << JsonQuote(seed);
            }
            stream << L"}";
        }
        stream << L'}';

const std::wstring protocol = vless->protocol.empty() ? L"vless" : vless->protocol;

        std::wostringstream proxy;
        if (protocol == L"vless") {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"vless\",\"settings\":{\"address\":"
                << JsonQuote(vless->address) << L",\"port\":" << vless->port
                << L",\"id\":" << JsonQuote(vless->id)
                << L",\"encryption\":" << JsonQuote(QueryValue(*vless, L"encryption", L"none"));
            if (!QueryValue(*vless, L"flow").empty())
                proxy << L",\"flow\":" << JsonQuote(QueryValue(*vless, L"flow"));
            proxy << L"},\"streamSettings\":" << stream.str() << L'}';
        } else if (protocol == L"vmess") {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"vmess\",\"settings\":{\"address\":"
                << JsonQuote(vless->address) << L",\"port\":" << vless->port
                << L",\"id\":" << JsonQuote(vless->id)
                << L",\"security\":" << JsonQuote(QueryValue(*vless, L"scy", L"auto"))
                << L"},\"streamSettings\":" << stream.str() << L'}';
        } else if (protocol == L"trojan") {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"trojan\",\"settings\":{\"address\":"
                << JsonQuote(vless->address) << L",\"port\":" << vless->port
                << L",\"password\":" << JsonQuote(vless->password.empty() ? vless->id : vless->password)
                << L"},\"streamSettings\":" << stream.str() << L'}';
        } else if (protocol == L"shadowsocks") {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"shadowsocks\",\"settings\":{\"address\":"
                << JsonQuote(vless->address) << L",\"port\":" << vless->port
                << L",\"method\":" << JsonQuote(vless->method.empty() ? L"chacha20-ietf-poly1305" : vless->method)
                << L",\"password\":" << JsonQuote(vless->password.empty() ? vless->id : vless->password)
                << L"},\"streamSettings\":" << stream.str() << L'}';
        } else if (protocol == L"socks") {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"socks\",\"settings\":{\"address\":"
                << JsonQuote(vless->address) << L",\"port\":" << vless->port;
            if (!vless->username.empty()) proxy << L",\"user\":" << JsonQuote(vless->username);
            if (!vless->password.empty()) proxy << L",\"pass\":" << JsonQuote(vless->password);
            proxy << L"},\"streamSettings\":" << stream.str() << L'}';
        } else if (protocol == L"http") {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"http\",\"settings\":{\"address\":"
                << JsonQuote(vless->address) << L",\"port\":" << vless->port;
            if (!vless->username.empty()) proxy << L",\"user\":" << JsonQuote(vless->username);
            if (!vless->password.empty()) proxy << L",\"pass\":" << JsonQuote(vless->password);
            proxy << L"},\"streamSettings\":" << stream.str() << L'}';
        } else {
            proxy << L"{\"tag\":\"proxy\",\"protocol\":\"" << protocol << L"\",\"settings\":{}}";
        }
        outbound = proxy.str();
    } else {
        std::wostringstream proxy;
        proxy << L"{\"tag\":\"proxy\",\"protocol\":\"socks\",\"settings\":{\"address\":\"127.0.0.1\",\"port\":"
            << socksPort << L"}}";
        outbound = proxy.str();
    }

    std::wostringstream config;
    config << L"{\"log\":{\"loglevel\":\"warning\"}";
    if (apiPort > 0) {
        config << L",\"stats\":{},"
            << L"\"policy\":{\"system\":{\"statsInboundUplink\":true,\"statsInboundDownlink\":true,"
            << L"\"statsOutboundUplink\":true,\"statsOutboundDownlink\":true}},"
            << L"\"api\":{\"tag\":\"api\",\"listen\":\"127.0.0.1:" << apiPort
            << L"\",\"services\":[\"StatsService\"]}";
    }
    config << L",\"inbounds\":[";
    if (!socksOnly) {
        config << L"{\"tag\":\"tun-in\",\"protocol\":\"tun\",\"settings\":{"
            << L"\"name\":\"NodeTun\",\"desc\":\"NodeTun\",\"mtu\":1500,"
            << L"\"gateway\":[\"10.90.57.1/24\",\"fc00::1/64\"],"
            << L"\"dns\":[\"1.1.1.1\",\"8.8.8.8\"],"
            << L"\"autoSystemRoutingTable\":[\"0.0.0.0/0\",\"::/0\"],"
            << L"\"autoOutboundsInterface\":\"auto\","
            << L"\"autoSystemWfpBlockLeak\":[\"dns\",\"misconfigtun\"]}},";
    }
    config << L"{\"tag\":\"socks-in\",\"listen\":\"127.0.0.1\",\"port\":" << listenPort
        << L",\"protocol\":\"socks\",\"settings\":{\"auth\":\"noauth\",\"udp\":true}}],"
        << L"\"outbounds\":[" << outbound
        << L",{\"tag\":\"direct\",\"protocol\":\"freedom\"}"
        << L",{\"tag\":\"dns-out\",\"protocol\":\"dns\"}],"
        << L"\"routing\":{\"domainStrategy\":\"IPIfNonMatch\",\"rules\":[";
    if (!socksOnly && !vless) {
        // olcrtc — обычный процесс: его собственный трафик (сигнализация, TURN,
        // подключение к серверу) попадает в TUN. Без этого правила TCP уходит в outbound
        // socks 127.0.0.1:10808, то есть обратно в то же ядро, и получается петля.
        // Такие соединения отправляем напрямую (freedom привязан к физическому интерфейсу).
        config << L"{\"type\":\"field\",\"outboundTag\":\"direct\",\"process\":["
            << JsonQuote(ProcessRulePath(g_root + L"\\olcrtc\\")) << L','
            << L"\"olcrtc\"]},";
    }
    // Трафик самого приложения NodeTun всегда идёт через туннель,
    // даже при включённом раздельном туннелировании: правило ставится
    // до правил разделения, поэтому first match гарантирует прокси.
    config << L"{\"type\":\"field\",\"outboundTag\":\"proxy\",\"process\":["
        << JsonQuote(ProcessRulePath(g_root + L"\\NodeTun.exe")) << L"]},";
    if (splitExclude) {
        // «Все, кроме выбранных»: выбранные программы идут напрямую, минуя прокси.
        config << L"{\"type\":\"field\",\"outboundTag\":\"direct\",\"process\":["
            << SplitProcessList(split->apps) << L"]},";
    }
    config
        << L"{\"type\":\"field\",\"outboundTag\":\"direct\",\"ip\":["
        << L"\"0.0.0.0/8\",\"10.0.0.0/8\",\"100.64.0.0/10\",\"127.0.0.0/8\","
        << L"\"169.254.0.0/16\",\"172.16.0.0/12\",\"192.168.0.0/16\","
        << L"\"198.18.0.0/15\",\"224.0.0.0/4\",\"240.0.0.0/4\","
        << L"\"::/128\",\"::1/128\",\"fc00::/7\",\"fe80::/10\",\"ff00::/8\"]}";
    if (!socksOnly) {
        config << L",{\"type\":\"field\",\"inboundTag\":[\"tun-in\"],"
            << L"\"outboundTag\":\"dns-out\",\"port\":\"53\","
            << L"\"network\":\"udp,tcp\"}";
        if (!vless)
            config << L",{\"type\":\"field\",\"outboundTag\":\"direct\","
                << L"\"network\":\"udp\"}";
        if (splitAllow) {
            // «Только выбранные»: выбранные программы идут через прокси, всё остальное напрямую.
            config << L",{\"type\":\"field\",\"outboundTag\":\"proxy\",\"process\":["
                << SplitProcessList(split->apps) << L"]}"
                << L",{\"type\":\"field\",\"outboundTag\":\"direct\",\"network\":\"tcp,udp\"}";
        }
    }
    config << L"]},\"dns\":{\"servers\":[\"tcp://1.1.1.1\",\"tcp://8.8.8.8\"],"
        << L"\"queryStrategy\":" << JsonQuote(vless ? L"UseIP" : L"UseIPv4");
    if (vless) {
        config << L",\"hosts\":{\"one.one.one.one\":[\"1.1.1.1\"],"
            << L"\"dns.google\":[\"8.8.8.8\"]}";
    }
    config << L"}}";
    return config.str();
}

// xray run -test печатает первой строкой баннер версии, а причину отказа —
// ниже, поэтому берём из вывода строку с ошибкой, а не первую.
std::wstring MeaningfulXrayError(const std::wstring& output) {
    std::wistringstream lines(output);
    std::wstring line;
    std::wstring last;
    while (std::getline(lines, line)) {
        line = Trim(line);
        if (line.empty()) continue;
        last = line;
        if (line.find(L"Failed to start") != std::wstring::npos) return line;
    }
    return last;
}

// Часть конфигураций Xray 26 отклоняет политикой, а не схемой: показываем
// пользователю причину вместо сырого вывода ядра.
std::wstring DescribeXrayConfigError(const std::wstring& output) {
    const std::wstring line = MeaningfulXrayError(output);
    if (line.find(L"vless without TLS") != std::wstring::npos) {
        return L"Сервер не использует шифрование, а Xray 26 запрещает VLESS без TLS/Reality "
               L"на публичных адресах. Нужна ссылка с security=tls или security=reality.";
    }
    if (line.find(L"trojan without TLS") != std::wstring::npos) {
        return L"Xray 26 запрещает Trojan без TLS. Нужна ссылка с security=tls.";
    }
    if (line.find(L"unknown cipher method") != std::wstring::npos) {
        return L"Сервер использует шифр Shadowsocks, который Xray 26 не поддерживает. "
               L"Нужен AEAD-шифр (aes-256-gcm, chacha20-ietf-poly1305) или 2022-blake3-*.";
    }
    return line.empty() ? L"Xray отклонил конфигурацию."
                        : L"Xray отклонил конфигурацию: " + line;
}

bool WriteUtf8File(const std::wstring& path, const std::wstring& content) {
    const std::string bytes = WideToUtf8(content);
    std::ofstream file(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return file.good();
}

std::wstring ReadProcessOutput(HANDLE process, HANDLE readPipe, DWORD timeoutMs = 10000) {
    std::string output;
    char buffer[2048];
    DWORD read = 0;
    for (DWORD elapsed = 0; elapsed < timeoutMs;) {
        DWORD available = 0;
        if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            const DWORD amount = min(available, static_cast<DWORD>(sizeof(buffer)));
            if (ReadFile(readPipe, buffer, amount, &read, nullptr) && read > 0) {
                output.append(buffer, read);
                continue;
            }
        }
        if (WaitForSingleObject(process, 50) == WAIT_OBJECT_0) break;
        elapsed += 50;
    }
    if (WaitForSingleObject(process, timeoutMs == 0 ? 0 : 500) == WAIT_TIMEOUT) {
        TerminateProcess(process, 0);
        WaitForSingleObject(process, 500);
    }
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr) || available == 0) break;
        const DWORD amount = min(available, static_cast<DWORD>(sizeof(buffer)));
        if (!ReadFile(readPipe, buffer, amount, &read, nullptr) || read == 0) break;
        output.append(buffer, read);
    }
    CloseHandle(readPipe);
    return Utf8ToWide(output);
}

bool AssignToChildJob(HANDLE process) {
    if (!g_childJob) return false;
    return AssignProcessToJobObject(g_childJob, process) == TRUE;
}

std::wstring CaptureCommand(const std::wstring& executable, const std::wstring& arguments,
    DWORD* exitCode = nullptr, DWORD timeoutMs = 10000, bool firstLineOnly = true) {
    if (exitCode) *exitCode = ERROR_PROCESS_ABORTED;
    SECURITY_ATTRIBUTES security = { sizeof(security), nullptr, TRUE };
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) return L"";
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION processInfo = {};
    std::wstring command = L"\"" + executable + L"\" " + arguments;
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    const BOOL created = CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr,
        TRUE, CREATE_NO_WINDOW, nullptr, g_root.c_str(), &startup, &processInfo);
    CloseHandle(writePipe);
    if (!created) {
        CloseHandle(readPipe);
        return L"";
    }
    if (!AssignToChildJob(processInfo.hProcess)) {
        TerminateProcess(processInfo.hProcess, 0);
        WaitForSingleObject(processInfo.hProcess, 3000);
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
        CloseHandle(readPipe);
        return L"";
    }
    std::wstring output = ReadProcessOutput(processInfo.hProcess, readPipe, timeoutMs);
    if (exitCode) GetExitCodeProcess(processInfo.hProcess, exitCode);
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    if (!firstLineOnly) return Trim(output);
    std::wistringstream lines(output);
    std::wstring first;
    std::getline(lines, first);
    return Trim(first);
}

void QueueLog(const std::wstring& source, const std::wstring& message) {
    if (message.empty()) return;
    std::wofstream file((g_dataDir + L"\\core.log").c_str(), std::ios::app);
    if (file) file << source << L": " << message << L"\n";
    if (g_journalEnabled.load() && !g_shuttingDown.load()) {
        {
            std::lock_guard<std::mutex> lock(g_logMutex);
            g_pendingLogs.push_back(source + L"\t" + message);
        }
        if (g_window) PostMessageW(g_window, WM_APP_LOG, 0, 0);
    }
}

void ReadChildOutput(HANDLE pipe, const std::wstring& source) {
    std::string pending;
    char buffer[2048];
    DWORD count = 0;
    while (ReadFile(pipe, buffer, sizeof(buffer), &count, nullptr) && count > 0) {
        pending.append(buffer, count);
        std::size_t end = 0;
        while ((end = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, end);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            QueueLog(source, Utf8ToWide(line));
            pending.erase(0, end + 1);
        }
    }
    if (!pending.empty()) QueueLog(source, Utf8ToWide(pending));
    CloseHandle(pipe);
}

bool StartChild(const std::wstring& executable, const std::wstring& arguments,
    const std::wstring& source, HANDLE& process, std::thread& logThread, std::wstring& error) {
    if (logThread.joinable()) logThread.detach();
    SECURITY_ATTRIBUTES security = { sizeof(security), nullptr, TRUE };
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) {
        error = L"Не удалось создать канал для журнала";
        return false;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION processInfo = {};
    std::wstring command = L"\"" + executable + L"\" " + arguments;
    std::wstring workingDirectory = executable;
    PathRemoveFileSpecW(&workingDirectory[0]);
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    if (!CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
        CREATE_NEW_PROCESS_GROUP, nullptr, workingDirectory.c_str(), &startup, &processInfo)) {
        const DWORD code = GetLastError();
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        error = L"Не удалось запустить " + executable + L" (код " + std::to_wstring(code) + L")";
        return false;
    }
    if (!AssignToChildJob(processInfo.hProcess)) {
        TerminateProcess(processInfo.hProcess, 0);
        WaitForSingleObject(processInfo.hProcess, 3000);
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        error = L"Не удалось добавить " + executable + L" в защитный Job Object";
        return false;
    }
    CloseHandle(writePipe);
    CloseHandle(processInfo.hThread);
    process = processInfo.hProcess;
    logThread = std::thread(ReadChildOutput, readPipe, source);
    return true;
}

void StopChild(HANDLE& process, std::thread& logThread) {
    if (process) {
        if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
            const DWORD processId = GetProcessId(process);
            if (processId) GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, processId);
            if (WaitForSingleObject(process, 500) == WAIT_TIMEOUT) {
                TerminateProcess(process, 0);
                WaitForSingleObject(process, 500);
            }
        }
        CloseHandle(process);
        process = nullptr;
    }
    if (logThread.joinable()) logThread.detach();
}

bool IsSocksReady(int port = 10808);
void NotifyError(const std::wstring& message);
void NotifyProfiles();
void NotifyState(const std::wstring& state, const std::wstring& message = L"");
void OnDisconnect();
bool StartManagedWorker(std::function<void()> action, std::wstring& error);

bool ReceiveExact(SOCKET socketHandle, char* buffer, int size) {
    int received = 0;
    while (received < size) {
        const int count = recv(socketHandle, buffer + received, size - received, 0);
        if (count <= 0) return false;
        received += count;
    }
    return true;
}

bool SendExact(SOCKET socketHandle, const char* buffer, int size) {
    int sent = 0;
    while (sent < size) {
        const int count = send(socketHandle, buffer + sent, size - sent, 0);
        if (count <= 0) return false;
        sent += count;
    }
    return true;
}

int ProbeSocksLatency(int socksPort) {
    static const bool winsockReady = []() {
        WSADATA data = {};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!winsockReady) return -1;
    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socketHandle == INVALID_SOCKET) return -1;
    DWORD timeout = 5000;
    setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO,
        reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(socketHandle, SOL_SOCKET, SO_SNDTIMEO,
        reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    sockaddr_in proxy = {};
    proxy.sin_family = AF_INET;
    proxy.sin_port = htons(static_cast<u_short>(socksPort));
    proxy.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const auto started = std::chrono::steady_clock::now();
    if (connect(socketHandle, reinterpret_cast<sockaddr*>(&proxy), sizeof(proxy)) != 0) {
        closesocket(socketHandle);
        return -1;
    }
    const char hello[] = { 5, 1, 0 };
    char helloReply[2] = {};
    if (!SendExact(socketHandle, hello, sizeof(hello)) ||
        !ReceiveExact(socketHandle, helloReply, sizeof(helloReply)) ||
        helloReply[0] != 5 || helloReply[1] != 0) {
        closesocket(socketHandle);
        return -1;
    }

    const std::string host = "connectivitycheck.gstatic.com";
    std::vector<char> request = { 5, 1, 0, 3, static_cast<char>(host.size()) };
    request.insert(request.end(), host.begin(), host.end());
    request.push_back(0);
    request.push_back(80);
    if (!SendExact(socketHandle, request.data(), static_cast<int>(request.size()))) {
        closesocket(socketHandle);
        return -1;
    }
    char reply[4] = {};
    if (!ReceiveExact(socketHandle, reply, sizeof(reply)) ||
        reply[0] != 5 || reply[1] != 0) {
        closesocket(socketHandle);
        return -1;
    }
    int remaining = reply[3] == 1 ? 6 : reply[3] == 4 ? 18 : 0;
    if (reply[3] == 3) {
        char length = 0;
        if (!ReceiveExact(socketHandle, &length, 1)) {
            closesocket(socketHandle);
            return -1;
        }
        remaining = static_cast<unsigned char>(length) + 2;
    }
    char addressAndPort[258] = {};
    if (!remaining || !ReceiveExact(socketHandle, addressAndPort, remaining)) {
        closesocket(socketHandle);
        return -1;
    }
    const char http[] = "GET /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: close\r\n\r\n";
    if (!SendExact(socketHandle, http, sizeof(http) - 1)) {
        closesocket(socketHandle);
        return -1;
    }
    std::string response;
    char buffer[512];
    while (response.find("\r\n") == std::string::npos && response.size() < 4096) {
        const int count = recv(socketHandle, buffer, sizeof(buffer), 0);
        if (count <= 0) break;
        response.append(buffer, count);
    }
    closesocket(socketHandle);
    if (response.find("HTTP/1.1 204") != 0 && response.find("HTTP/1.0 204") != 0)
        return -1;
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count());
}

// Открывает сокет к локальному SOCKS5 и делает CONNECT к цели. Возвращает готовый к обмену сокет.
SOCKET OpenSocksSocket(int port) {
    static const bool winsockReady = []() {
        WSADATA data = {};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!winsockReady) return INVALID_SOCKET;
    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socketHandle == INVALID_SOCKET) return INVALID_SOCKET;
    DWORD timeout = 5000;
    setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO,
        reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(socketHandle, SOL_SOCKET, SO_SNDTIMEO,
        reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    sockaddr_in proxy = {};
    proxy.sin_family = AF_INET;
    proxy.sin_port = htons(static_cast<u_short>(port));
    proxy.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(socketHandle, reinterpret_cast<sockaddr*>(&proxy), sizeof(proxy)) != 0) {
        closesocket(socketHandle);
        return INVALID_SOCKET;
    }
    const char hello[] = { 5, 1, 0 };
    char helloReply[2] = {};
    if (!SendExact(socketHandle, hello, sizeof(hello)) ||
        !ReceiveExact(socketHandle, helloReply, sizeof(helloReply)) ||
        helloReply[0] != 5 || helloReply[1] != 0) {
        closesocket(socketHandle);
        return INVALID_SOCKET;
    }
    const std::string host = "connectivitycheck.gstatic.com";
    std::vector<char> request = { 5, 1, 0, 3, static_cast<char>(host.size()) };
    request.insert(request.end(), host.begin(), host.end());
    request.push_back(0);
    request.push_back(80);
    if (!SendExact(socketHandle, request.data(), static_cast<int>(request.size()))) {
        closesocket(socketHandle);
        return INVALID_SOCKET;
    }
    char reply[4] = {};
    if (!ReceiveExact(socketHandle, reply, sizeof(reply)) ||
        reply[0] != 5 || reply[1] != 0) {
        closesocket(socketHandle);
        return INVALID_SOCKET;
    }
    int remaining = reply[3] == 1 ? 6 : reply[3] == 4 ? 18 : 0;
    if (reply[3] == 3) {
        char length = 0;
        if (!ReceiveExact(socketHandle, &length, 1)) {
            closesocket(socketHandle);
            return INVALID_SOCKET;
        }
        remaining = static_cast<unsigned char>(length) + 2;
    }
    char addressAndPort[258] = {};
    if (!remaining || !ReceiveExact(socketHandle, addressAndPort, remaining)) {
        closesocket(socketHandle);
        return INVALID_SOCKET;
    }
    return socketHandle;
}

// Делает один HTTP-запрос через уже открытый сокет, возвращает отклик в мс или -1.
int MeasureOnSocket(SOCKET socketHandle) {
    const auto started = std::chrono::steady_clock::now();
    const char http[] = "GET /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: keep-alive\r\n\r\n";
    if (!SendExact(socketHandle, http, sizeof(http) - 1)) {
        return -1;
    }
    std::string response;
    char buffer[512];
    while (response.find("\r\n") == std::string::npos && response.size() < 4096) {
        const int count = recv(socketHandle, buffer, sizeof(buffer), 0);
        if (count <= 0) break;
        response.append(buffer, count);
    }
    if (response.find("HTTP/1.1 204") != 0 && response.find("HTTP/1.0 204") != 0)
        return -1;
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count());
}

void QueuePingEvent(PingEvent event) {
    if (g_shuttingDown.load()) return;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        g_pingEvents.push_back(std::move(event));
    }
    if (!g_window || !PostMessageW(g_window, WM_APP_PING, 0, 0))
        QueueLog(L"app", L"Не удалось передать результат проверки задержки");
}

bool ProbeProfile(const Profile& profile, unsigned index, int& latency, std::wstring& error) {
    Vless vless;
    Olcrtc olcrtc;
    bool isOlcrtc = false;
    if (!ParseProfile(profile.link, vless, olcrtc, isOlcrtc, error)) return false;
    const int port = 20000 + static_cast<int>((index + g_pingConfigSequence.fetch_add(1)) % 30000);
    const std::wstring suffix = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(port);
    const std::wstring configPath = g_dataDir + L"\\ping-" + suffix +
        (isOlcrtc ? L".yaml" : L".json");
    HANDLE process = nullptr;
    std::thread logThread;
    bool started = false;
    auto cleanup = [&]() {
        if (started) StopChild(process, logThread);
        DeleteFileW(configPath.c_str());
    };

    if (isOlcrtc) {
        if (!WriteUtf8File(configPath, BuildOlcrtcYaml(olcrtc, port))) {
            error = L"Не удалось записать временную конфигурацию olcrtc";
            cleanup();
            return false;
        }
        const std::wstring executable = g_root + L"\\olcrtc\\olcrtc.exe";
        if (!StartChild(executable, L"\"" + configPath + L"\"", L"olcrtc-ping",
            process, logThread, error)) {
            cleanup();
            return false;
        }
    } else {
        if (!WriteUtf8File(configPath, BuildXrayConfig(&vless, 0, true, port))) {
            error = L"Не удалось записать временную конфигурацию Xray";
            cleanup();
            return false;
        }
        DWORD exitCode = ERROR_PROCESS_ABORTED;
        const std::wstring validation = CaptureCommand(g_root + L"\\xray\\xray.exe",
            L"run -test -c \"" + configPath + L"\"", &exitCode, 10000, false);
        if (exitCode != 0) {
            error = DescribeXrayConfigError(validation);
            cleanup();
            return false;
        }
        if (!StartChild(g_root + L"\\xray\\xray.exe",
            L"run -c \"" + configPath + L"\"", L"xray-ping",
            process, logThread, error)) {
            cleanup();
            return false;
        }
    }
    started = true;
    const ULONGLONG deadline = GetTickCount64() + (isOlcrtc ? 90000 : 15000);
    while (!g_cancelPing.load() && GetTickCount64() < deadline) {
        if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
            error = L"Ядро завершилось во время запуска проверки";
            cleanup();
            return false;
        }
        if (IsSocksReady(port)) break;
        Sleep(200);
    }
    if (g_cancelPing.load()) {
        cleanup();
        return false;
    }
    if (!IsSocksReady(port)) {
        error = L"Ядро не запустило SOCKS5 для проверки";
        cleanup();
        return false;
    }

    const SOCKET sock = OpenSocksSocket(port);
    if (sock == INVALID_SOCKET) {
        error = L"Не удалось открыть SOCKS-соединение для проверки";
        cleanup();
        return false;
    }

    int warmup = -1;
    for (int attempt = 0; attempt < 3 && !g_cancelPing.load(); ++attempt) {
        const int measured = MeasureOnSocket(sock);
        if (measured >= 0) { warmup = measured; break; }
        if (attempt < 2) Sleep(300);
    }
    if (g_cancelPing.load()) { closesocket(sock); cleanup(); return false; }
    if (warmup < 0) { closesocket(sock); cleanup(); error = L"Не удалось прогреть соединение"; return false; }

    std::vector<int> measurements;
    for (int attempt = 0; attempt < 2 && !g_cancelPing.load(); ++attempt) {
        const int measured = MeasureOnSocket(sock);
        if (measured >= 0) measurements.push_back(measured);
        else break;
    }
    closesocket(sock);
    cleanup();

    if (g_cancelPing.load()) return false;
    if (measurements.empty()) {
        latency = warmup;
    } else {
        latency = *std::min_element(measurements.begin(), measurements.end());
    }
    return true;
}

void StartPingProfiles(const std::wstring& rawIds) {
    if (g_pingRunning) return;
    std::vector<std::wstring> ids;
    for (std::size_t i = 0; i < rawIds.size(); ++i) {
        if (rawIds[i] != L'"') continue;
        std::size_t end = i + 1;
        while (end < rawIds.size() && rawIds[end] != L'"') {
            if (rawIds[end] == L'\\' && end + 1 < rawIds.size()) ++end;
            ++end;
        }
        if (end >= rawIds.size()) break;
        const std::wstring id = rawIds.substr(i + 1, end - i - 1);
        if (FindProfile(id) &&
            std::find(ids.begin(), ids.end(), id) == ids.end())
            ids.push_back(id);
        i = end;
    }
    if (ids.empty()) {
        NotifyState(g_vpnState, L"Не выбраны профили для проверки задержки");
        QueueLog(L"ping", L"Не выбраны профили для проверки задержки");
        return;
    }

    std::vector<Profile> profiles;
    for (const auto& id : ids) {
        Profile* profile = FindProfile(id);
        if (profile) profiles.push_back(*profile);
    }
    const bool restore = g_vpnState == L"connected" && !g_activeId.empty();
    const std::wstring restoreId = restore ? g_activeId : L"";
    if (g_vpnState != L"disconnected") OnDisconnect();
    g_pingRunning = true;
    g_pingIndex = 0;
    g_pingTotal = static_cast<int>(profiles.size());
    g_pingProfileId.clear();
    g_pingResults.clear();
    g_cancelPing = false;
    NotifyProfiles();

    std::wstring error;
    if (!StartManagedWorker([profiles, restore, restoreId]() {
        int index = 0;
        for (const auto& profile : profiles) {
            if (g_cancelPing.load()) break;
            PingEvent started;
            started.started = true;
            started.index = index;
            started.profileId = profile.id;
            QueuePingEvent(std::move(started));

            int latency = -1;
            std::wstring probeError;
            ProbeProfile(profile, static_cast<unsigned>(index), latency, probeError);
            if (!probeError.empty())
                QueueLog(L"ping", profile.name + L": " + probeError);
            PingEvent event;
            event.index = ++index;
            event.latency = latency;
            event.profileId = profile.id;
            QueuePingEvent(std::move(event));
        }
        PingEvent complete;
        complete.complete = true;
        complete.cancelled = g_cancelPing.load();
        complete.restoreConnection = restore && !complete.cancelled;
        complete.restoreProfileId = restoreId;
        complete.index = index;
        QueuePingEvent(std::move(complete));
    }, error)) {
        g_pingRunning = false;
        g_pingTotal = 0;
        NotifyError(error);
    }
}

void HandlePingEvents() {
    std::vector<PingEvent> events;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        events.swap(g_pingEvents);
    }
    for (const auto& event : events) {
        if (event.complete) {
            g_pingRunning = false;
            g_pingIndex = event.index;
            g_pingProfileId.clear();
            g_cancelPing = false;
            NotifyProfiles();
            if (event.restoreConnection && !event.restoreProfileId.empty()) {
                auto* restoreId = new std::wstring(event.restoreProfileId);
                if (!PostMessageW(g_window, WM_APP_CONNECT, 0,
                    reinterpret_cast<LPARAM>(restoreId)))
                    delete restoreId;
            }
            continue;
        }
        if (event.started) {
            g_pingIndex = event.index;
            g_pingProfileId = event.profileId;
            NotifyProfiles();
            continue;
        }
        g_pingResults[event.profileId] = event.latency;
        NotifyProfiles();
    }
}

void QueueLatencyResult(LatencyResult result) {
    if (g_shuttingDown.load()) return;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        g_latencyResults.push_back(result);
    }
    if (!g_window || !PostMessageW(g_window, WM_APP_LATENCY, 0, 0))
        QueueLog(L"app", L"Не удалось передать результат проверки задержки");
}

void StartLatencyProbe() {
    if (g_pingRunning || g_latencyProbeInFlight.exchange(true)) return;
    Profile* active = FindProfile(g_activeId);
    if (!active || g_vpnState != L"connected") {
        g_latencyProbeInFlight = false;
        NotifyState(g_vpnState, L"Подключите туннель для проверки задержки");
        QueueLog(L"ping", L"Подключите туннель для проверки задержки");
        return;
    }
    Vless vless;
    Olcrtc olcrtc;
    std::wstring error;
    bool isOlcrtc = false;
    if (!ParseProfile(active->link, vless, olcrtc, isOlcrtc, error)) {
        g_latencyProbeInFlight = false;
        NotifyState(g_vpnState, error);
        QueueLog(L"ping", error);
        return;
    }
    const int port = isOlcrtc ? 10808 : 10809;
    const std::uint64_t generation = ++g_latencyGeneration;
    if (!StartManagedWorker([generation, port]() {
        const SOCKET sock = OpenSocksSocket(port);
        int warmup = -1;
        std::vector<int> measurements;
        if (sock != INVALID_SOCKET) {
            for (int attempt = 0; attempt < 3; ++attempt) {
                const int measured = MeasureOnSocket(sock);
                if (measured >= 0) { warmup = measured; break; }
                Sleep(300);
            }
            for (int attempt = 0; attempt < 2; ++attempt) {
                const int measured = MeasureOnSocket(sock);
                if (measured >= 0) measurements.push_back(measured);
                else break;
            }
            closesocket(sock);
        }
        LatencyResult result;
        result.generation = generation;
        if (!measurements.empty()) {
            result.latency = *std::min_element(measurements.begin(), measurements.end());
        } else {
            result.latency = warmup;
        }
        QueueLatencyResult(result);
    }, error)) {
        g_latencyProbeInFlight = false;
        NotifyState(g_vpnState, error);
        QueueLog(L"ping", error);
    } else NotifyState(g_vpnState, g_lastMessage);
}

void HandleLatencyResults() {
    std::vector<LatencyResult> results;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        results.swap(g_latencyResults);
    }
    for (const auto& result : results) {
        if (result.generation != g_latencyGeneration.load()) continue;
        g_latencyProbeInFlight = false;
        g_latency = result.latency < 0 ? 0 : result.latency;
        if (!g_activeId.empty()) g_pingResults[g_activeId] = result.latency;
        NotifyState(g_vpnState, result.latency < 0
            ? L"Не удалось измерить задержку" : g_lastMessage);
        NotifyProfiles();
    }
}

void OnConnect(const std::wstring& profileId);

void QueueResumeResult(ResumeResult result) {
    if (g_shuttingDown.load()) return;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        g_resumeResults.push_back(std::move(result));
    }
    if (!g_window || !PostMessageW(g_window, WM_APP_RESUME_RESULT, 0, 0))
        QueueLog(L"app", L"Не удалось передать результат проверки после пробуждения");
}

void StartResumeCheck() {
    if (g_resumeProfileId.empty() || g_resumeCheckInFlight) return;
    const std::wstring profileId = g_resumeProfileId;
    if (g_vpnState != L"connected" || g_activeId != profileId) {
        g_resumeProfileId.clear();
        return;
    }

    const std::uint64_t generation = ++g_resumeGeneration;
    g_resumeCheckInFlight = true;
    std::wstring error;
    if (!StartManagedWorker([generation, profileId]() {
        bool healthy = false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (g_shuttingDown.load() || generation != g_resumeGeneration.load()) return;
            if (ProbeSocksLatency(10809) >= 0) {
                healthy = true;
                break;
            }
            if (attempt < 2) Sleep(2000);
        }
        if (g_shuttingDown.load() || generation != g_resumeGeneration.load()) return;
        ResumeResult result;
        result.generation = generation;
        result.profileId = profileId;
        result.healthy = healthy;
        QueueResumeResult(std::move(result));
    }, error)) {
        g_resumeCheckInFlight = false;
        g_resumeProfileId.clear();
        NotifyState(g_vpnState, L"Не удалось проверить соединение после пробуждения: " + error);
        QueueLog(L"app", L"Не удалось проверить соединение после пробуждения: " + error);
    }
}

void HandleResumeResults() {
    std::vector<ResumeResult> results;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        results.swap(g_resumeResults);
    }
    for (const auto& result : results) {
        if (result.generation != g_resumeGeneration.load()) continue;
        g_resumeCheckInFlight = false;
        if (g_vpnState != L"connected" || g_activeId != result.profileId) {
            g_resumeProfileId.clear();
            continue;
        }
        g_resumeProfileId.clear();
        if (result.healthy) {
            QueueLog(L"app", L"Соединение проверено после пробуждения и работает");
            NotifyState(L"connected", L"Соединение проверено после пробуждения");
        } else {
            QueueLog(L"app", L"Соединение не восстановилось после пробуждения; выполняется переподключение");
            OnConnect(result.profileId);
        }
    }
}

bool StartXray(const std::wstring& profileId, std::wstring& error);
void StopTunnel();
void ResetTrafficStats();

void HandleConnectResults() {
    std::vector<ConnectResult> results;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        results.swap(g_connectResults);
    }
    for (auto& result : results) {
        if (result.generation != g_connectGeneration.load()) continue;
        if (!result.error.empty()) {
            g_activeId.clear();
            NotifyError(result.error);
            continue;
        }
        g_apiPort = result.apiPort;
        std::wstring error;
        if (result.isOlcrtc) {
            // Внешнее ядро с локальным SOCKS5 на 127.0.0.1:10808; хранится в g_olcrtcProcess.
            g_externalCoreName = L"olcrtc";
            const std::wstring relativeExe = L"olcrtc\\olcrtc.exe";
            const std::wstring coreExe = g_root + L"\\" + relativeExe;
            const std::wstring coreArgs = L"\"" + g_olcrtcConfigPath + L"\"";
            if (GetFileAttributesW(coreExe.c_str()) == INVALID_FILE_ATTRIBUTES ||
                !StartChild(coreExe, coreArgs, g_externalCoreName,
                    g_olcrtcProcess, g_olcrtcLogThread, error)) {
                g_activeId.clear();
                NotifyError(error.empty() ? L"Не найден файл " + relativeExe : error);
                continue;
            }
            g_connectStage = 1;
            g_connectDeadline = GetTickCount64() + 90000;
            if (!SetTimer(g_window, CONNECT_TIMER, 400, nullptr)) {
                StopTunnel();
                NotifyError(L"Не удалось запустить проверку готовности " + g_externalCoreName);
            }
        } else {
            StartXray(result.profileId, error);
        }
    }
}

void StopTunnel() {
    KillTimer(g_window, CONNECT_TIMER);
    KillTimer(g_window, LATENCY_TIMER);
    KillTimer(g_window, TRAFFIC_TIMER);
    g_apiPort = 0;
    ResetTrafficStats();
    ++g_latencyGeneration;
    ++g_connectGeneration;
    g_latencyProbeInFlight = false;
    g_latency = 0;
    g_connectStage = 0;
    g_connectDeadline = 0;
    StopChild(g_xrayProcess, g_xrayLogThread);
    StopChild(g_olcrtcProcess, g_olcrtcLogThread);
    g_activeId.clear();
    g_connectedAt = 0;
}

void ExecuteScript(const std::wstring& script) {
    if (g_webView && g_hostReady) {
        g_webView->ExecuteScript(script.c_str(), nullptr);
    }
}

void NotifyState(const std::wstring& state, const std::wstring& message) {
    g_vpnState = state;
    g_lastMessage = message;
    std::wostringstream script;
    script << L"window.onVpnState&&window.onVpnState({\"state\":" << JsonQuote(state)
        << L",\"message\":" << JsonQuote(message) << L",\"latency\":" << g_latency
        << L",\"latencyProbeRunning\":" << JsonBool(g_latencyProbeInFlight.load())
        << L",\"ping\":" << PingStateJson() << L"});";
    ExecuteScript(script.str());
}

void NotifyProfiles() {
    ExecuteScript(L"window.onProfilesChanged&&window.onProfilesChanged(" + ProfileStateJson() + L");");
}

void NotifyImport(const std::wstring& result) {
    ExecuteScript(L"window.onImportResult&&window.onImportResult(" + result + L");");
}

void NotifyUpdateUnsupported() {
    ExecuteScript(L"window.onUpdateNotAvailable&&window.onUpdateNotAvailable();");
}

void NotifyUpdateAvailable(const std::wstring& version, const std::wstring& fileName, std::uint64_t size) {
    std::wostringstream sizeText;
    if (size > 0) sizeText << L" (" << (size / 1024 / 1024) << L" МБ)";
    std::wostringstream script;
    script << L"window.onUpdateAvailable&&window.onUpdateAvailable("
        << JsonQuote(version) << L"," << JsonQuote(fileName) << L"," << JsonQuote(sizeText.str()) << L");";
    ExecuteScript(script.str());
}

void NotifyUpdateDownloading(bool downloading) {
    std::wostringstream script;
    script << L"window.onUpdateDownloading&&window.onUpdateDownloading(" << JsonBool(downloading) << L");";
    ExecuteScript(script.str());
}

void NotifyUpdateProgress(int percent) {
    std::wostringstream script;
    script << L"window.onUpdateProgress&&window.onUpdateProgress(" << percent << L");";
    ExecuteScript(script.str());
}

void NotifyUpdateDownloaded() {
    ExecuteScript(L"window.onUpdateDownloaded&&window.onUpdateDownloaded();");
}

void NotifyUpdateNotAvailable() {
    ExecuteScript(L"window.onUpdateNotAvailable&&window.onUpdateNotAvailable();");
}

void NotifyUpdateError(const std::wstring& message) {
    std::wostringstream script;
    script << L"window.onUpdateError&&window.onUpdateError(" << JsonQuote(message) << L");";
    ExecuteScript(script.str());
}

void NotifyError(const std::wstring& message) {
    NotifyState(L"error", message);
    NotifyProfiles();
    QueueLog(L"app", message);
}

// Сбрасывает накопленные значения перед новым подключением.
void ResetTrafficStats() {
    g_trafficPrevIn = 0;
    g_trafficPrevOut = 0;
    g_trafficPrevTick = 0;
    g_trafficTotalIn = 0;
    g_trafficTotalOut = 0;
    g_trafficHaveBaseline = false;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        g_trafficSamples.clear();
    }
    ExecuteScript(L"window.onTrafficStats&&window.onTrafficStats({\"found\":false});");
}

// Суммирует значения счётчиков только для outbound с тегом proxy.
// Значение может быть как строкой ("value": "123"), так и числом ("value": 123).
ULONGLONG ParseStatValue(const std::wstring& json, const std::wstring& name,
    bool& found) {
    ULONGLONG total = 0;
    found = false;
    std::size_t namePos = 0;
    while ((namePos = json.find(name, namePos)) != std::wstring::npos) {
        const std::size_t valuePos = json.find(L"value", namePos + name.size());
        const std::size_t nextNamePos = json.find(name, namePos + name.size());
        if (valuePos == std::wstring::npos ||
            (nextNamePos != std::wstring::npos && nextNamePos < valuePos)) {
            namePos += name.size();
            continue;
        }
        const std::size_t colon = json.find(L':', valuePos);
        if (colon == std::wstring::npos) break;
        std::size_t i = colon + 1;
        while (i < json.size() && (json[i] == L' ' || json[i] == L'\t' ||
            json[i] == L'\r' || json[i] == L'\n')) ++i;
        std::size_t end = i;
        if (i < json.size() && json[i] == L'"') {
            end = json.find(L'"', i + 1);
            if (end == std::wstring::npos) break;
            ++i;
        } else {
            while (end < json.size() && iswdigit(json[end])) ++end;
        }
        ULONGLONG value = 0;
        bool hasDigits = false;
        for (std::size_t digitPos = i; digitPos < end; ++digitPos) {
            if (!iswdigit(json[digitPos])) {
                hasDigits = false;
                break;
            }
            const ULONGLONG digit = static_cast<ULONGLONG>(json[digitPos] - L'0');
            if (value > (~static_cast<ULONGLONG>(0) - digit) / 10) {
                value = ~static_cast<ULONGLONG>(0);
                break;
            }
            value = value * 10 + digit;
            hasDigits = true;
        }
        if (hasDigits) {
            found = true;
            const ULONGLONG maxValue = ~static_cast<ULONGLONG>(0);
            total = total > maxValue - value ? maxValue : total + value;
        }
        namePos += name.size();
    }
    return total;
}

// Запускает фоновый опрос статистики Xray (StatsService) через `xray api statsquery`.
void RequestTrafficQuery() {
    if (g_apiPort <= 0 || g_shuttingDown.load()) return;
    if (g_trafficQueryInFlight.exchange(true)) return;
    const int port = g_apiPort;
    const std::uint64_t generation = g_connectGeneration.load();
    std::wstring error;
    if (!StartManagedWorker([port, generation]() {
        TrafficSample sample;
        sample.generation = generation;
        const std::wstring arguments =
            L"api statsquery --server=127.0.0.1:" + std::to_wstring(port) +
            L" -pattern \"outbound>>>proxy>>>traffic>>>\"";
        DWORD exitCode = ERROR_PROCESS_ABORTED;
        const std::wstring output = CaptureCommand(
            g_root + L"\\xray\\xray.exe", arguments, &exitCode, 5000, false);
        sample.sampledAt = GetTickCount64();
        if (exitCode == 0) {
            bool hasUpload = false;
            bool hasDownload = false;
            sample.out = ParseStatValue(output, L"traffic>>>uplink", hasUpload);
            sample.in = ParseStatValue(output, L"traffic>>>downlink", hasDownload);
            sample.ok = hasUpload || hasDownload;
        }
        {
            std::lock_guard<std::mutex> lock(g_asyncMutex);
            g_trafficSamples.push_back(sample);
        }
        g_trafficQueryInFlight = false;
        if (!g_shuttingDown.load() && g_window &&
            g_connectGeneration.load() == generation)
            PostMessageW(g_window, WM_APP_TRAFFIC, 0, 0);
    }, error)) {
        g_trafficQueryInFlight = false;
    }
}

// Обрабатывает результаты опроса в UI-потоке: считает скорость и передаёт в WebView.
void HandleTrafficResults() {
    std::vector<TrafficSample> samples;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        samples.swap(g_trafficSamples);
    }
    if (samples.empty()) return;
    const std::uint64_t generation = g_connectGeneration.load();
    auto latest = std::find_if(samples.rbegin(), samples.rend(),
        [generation](const TrafficSample& sample) {
            return sample.generation == generation;
        });
    if (latest == samples.rend()) return;
    const TrafficSample& sample = *latest;
    if (!sample.ok) {
        // Transient query failure: keep baseline and UI values.
        return;
    }
    const ULONGLONG now = sample.sampledAt;
    ULONGLONG downBps = 0;
    ULONGLONG upBps = 0;
    if (g_trafficHaveBaseline && now > g_trafficPrevTick) {
        const ULONGLONG elapsed = now - g_trafficPrevTick;
        const ULONGLONG din = sample.in >= g_trafficPrevIn ? sample.in - g_trafficPrevIn : 0;
        const ULONGLONG dout = sample.out >= g_trafficPrevOut ? sample.out - g_trafficPrevOut : 0;
        downBps = din * 1000 / elapsed;
        upBps = dout * 1000 / elapsed;
    }
    g_trafficPrevIn = sample.in;
    g_trafficPrevOut = sample.out;
    g_trafficPrevTick = now;
    g_trafficHaveBaseline = true;
    g_trafficTotalIn = sample.in;
    g_trafficTotalOut = sample.out;
    std::wostringstream script;
    script << L"window.onTrafficStats&&window.onTrafficStats({\"found\":true,"
        << L"\"down\":" << downBps << L",\"up\":" << upBps
        << L",\"totalDown\":" << g_trafficTotalIn
        << L",\"totalUp\":" << g_trafficTotalOut << L"});";
    ExecuteScript(script.str());
}

bool IsSocksReady(int port) {
    static const bool winsockReady = []() {
        WSADATA data = {};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!winsockReady) return false;
    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socketHandle == INVALID_SOCKET) return false;
    DWORD timeout = 500;
    setsockopt(socketHandle, SOL_SOCKET, SO_RCVTIMEO,
        reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(socketHandle, SOL_SOCKET, SO_SNDTIMEO,
        reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ready = false;
    if (connect(socketHandle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
        const char hello[] = { 5, 1, 0 };
        char reply[2] = {};
        if (send(socketHandle, hello, sizeof(hello), 0) == sizeof(hello) &&
            recv(socketHandle, reply, sizeof(reply), 0) == sizeof(reply))
            ready = reply[0] == 5 && reply[1] == 0;
    }
    closesocket(socketHandle);
    return ready;
}

bool IsLocalPortAvailable(int port) {
    static const bool winsockReady = []() {
        WSADATA data = {};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!winsockReady) return false;
    SOCKET socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socketHandle == INVALID_SOCKET) return false;
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool available = bind(socketHandle,
        reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    closesocket(socketHandle);
    return available;
}

bool StartXray(const std::wstring& profileId, std::wstring& error) {
    const std::wstring xrayExe = g_root + L"\\xray\\xray.exe";
    if (GetFileAttributesW(xrayExe.c_str()) == INVALID_FILE_ATTRIBUTES ||
        !StartChild(xrayExe, L"run -c \"" + g_configPath + L"\"", L"xray",
            g_xrayProcess, g_xrayLogThread, error)) {
        StopTunnel();
        NotifyError(error.empty() ? L"Не найден файл xray\\xray.exe" : error);
        return false;
    }
    g_activeId = profileId;
    g_connectStage = 2;
    g_connectDeadline = GetTickCount64() + 30000;
    const UINT interval = g_connectionMode == L"socks5" ? 400 : 1200;
    if (!SetTimer(g_window, CONNECT_TIMER, interval, nullptr)) {
        StopTunnel();
        NotifyError(L"Не удалось запустить таймер проверки Xray");
        return false;
    }
    return true;
}

void OnConnect(const std::wstring& profileId) {
    Profile* selected = FindProfile(profileId);
    if (!selected) {
        NotifyError(L"Выбранный профиль не найден");
        return;
    }
    StopTunnel();
    g_activeId = selected->id;
    NotifyState(L"connecting", L"Запуск туннеля");
    const std::wstring link = selected->link;
    const std::wstring mode = g_connectionMode;
    const SplitConfig splitConfig = { g_splitMode, g_splitApps };
    const std::uint64_t generation = ++g_connectGeneration;
    std::wstring error;
    if (!StartManagedWorker([profileId, link, mode, generation, splitConfig]() {
        Vless vless;
        Olcrtc olcrtc;
        std::wstring prepareError;
        bool isOlcrtc = false;
        ConnectResult result = { generation, profileId, L"", isOlcrtc, 0 };
        if (!ParseProfile(link, vless, olcrtc, isOlcrtc, prepareError)) {
            result.error = prepareError;
        } else if (!IsLocalPortAvailable(10809)) {
            result.error = L"Локальный порт 10809 занят. Закройте приложение, использующее этот порт, и повторите попытку.";
        } else if (isOlcrtc && !WriteUtf8File(g_olcrtcConfigPath, BuildOlcrtcYaml(olcrtc))) {
            result.error = L"Не удалось записать конфигурацию olcrtc";
        } else {
            const bool socksOnly = mode == L"socks5";
            int apiPort = 0;
            for (int candidate = 10085; candidate <= 10100; ++candidate) {
                if (IsLocalPortAvailable(candidate)) {
                    apiPort = candidate;
                    break;
                }
            }
            result.apiPort = apiPort;
            if (!WriteUtf8File(g_configPath, BuildXrayConfig(
                isOlcrtc ? nullptr : &vless, isOlcrtc ? 10808 : 0, socksOnly, 10809, &splitConfig, apiPort))) {
                result.error = L"Не удалось записать конфигурацию Xray";
            } else {
                DWORD exitCode = ERROR_PROCESS_ABORTED;
                const std::wstring output = CaptureCommand(
                    g_root + L"\\xray\\xray.exe",
                    L"run -test -c \"" + g_configPath + L"\"", &exitCode, 10000, false);
                if (exitCode != 0)
                    result.error = DescribeXrayConfigError(output);
            }
        }
        result.isOlcrtc = isOlcrtc;
        {
            std::lock_guard<std::mutex> lock(g_asyncMutex);
            g_connectResults.push_back(std::move(result));
        }
        if (!g_shuttingDown.load() && g_window)
            PostMessageW(g_window, WM_APP_CONNECT_RESULT, 0, 0);
    }, error)) {
        g_activeId.clear();
        NotifyError(error);
    }
}

void OnDisconnect() {
    if (g_vpnState == L"disconnected") return;
    NotifyState(L"disconnecting");
    StopTunnel();
    NotifyState(L"disconnected", L"Подключение отключено");
    NotifyProfiles();
}

bool AddProfile(const std::wstring& link, const std::wstring& name,
    const std::wstring& source, std::wstring& id, std::wstring& error,
    const std::wstring& subscriptionId = L"") {
    Vless vless;
    Olcrtc olcrtc;
    bool isOlcrtc = false;
    if (!ParseProfile(link, vless, olcrtc, isOlcrtc, error)) return false;
    for (const auto& existing : g_profiles) {
        if (existing.link == link) {
            id = existing.id;
            return true;
        }
    }
    Profile profile = { NewId(), Trim(name), Trim(link), source, subscriptionId };
    if (profile.name.empty()) profile.name = ProfileName(profile.link);
    id = profile.id;
    g_profiles.push_back(profile);
    if (g_selectedId.empty()) g_selectedId = profile.id;
    SaveStore();
    return true;
}

std::wstring ResultJson(bool ok, const std::wstring& message, bool loading = false) {
    return L"{\"ok\":" + JsonBool(ok) + L",\"message\":" + JsonQuote(message) +
        L",\"loading\":" + JsonBool(loading) + L"}";
}

struct InternetHandle {
    HINTERNET value = nullptr;
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
};

struct SchemeStart {
    std::size_t offset;
    std::wstring scheme;
};

bool IsSchemeCharacter(wchar_t ch) {
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
        (ch >= L'0' && ch <= L'9') || ch == L'+' || ch == L'.' || ch == L'-';
}

std::wstring UnwrapSubscriptionBase64(const std::wstring& input) {
    const std::wstring candidate = Trim(input);
    if (candidate.find(L"://") != std::wstring::npos) return candidate;
    std::wstring encoded;
    encoded.reserve(candidate.size() + 4);
    for (wchar_t ch : candidate) {
        if (ch == L'\r' || ch == L'\n') continue;
        if (ch == L' ') ch = L'+';
        if (ch == L'-') ch = L'+';
        if (ch == L'_') ch = L'/';
        encoded.push_back(ch);
    }
    if (encoded.empty()) return candidate;
    while (encoded.size() % 4) encoded.push_back(L'=');
    DWORD size = 0;
    if (!CryptStringToBinaryW(encoded.c_str(), static_cast<DWORD>(encoded.size()),
        CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr) || !size)
        return candidate;
    std::vector<BYTE> bytes(size);
    if (!CryptStringToBinaryW(encoded.c_str(), static_cast<DWORD>(encoded.size()),
        CRYPT_STRING_BASE64, bytes.data(), &size, nullptr, nullptr))
        return candidate;
    const std::string utf8(reinterpret_cast<const char*>(bytes.data()), size);
    const std::wstring decoded = Utf8ToWide(utf8);
    return decoded.find(L"://") == std::wstring::npos ? candidate : decoded;
}

int ParseRefreshMinutes(const std::wstring& value) {
    std::wstring normalized = Lower(Trim(value));
    if (normalized.size() >= 2 &&
        ((normalized.front() == L'"' && normalized.back() == L'"') ||
            (normalized.front() == L'\'' && normalized.back() == L'\'')))
        normalized = normalized.substr(1, normalized.size() - 2);
    std::size_t digits = 0;
    while (digits < normalized.size() && normalized[digits] >= L'0' && normalized[digits] <= L'9')
        ++digits;
    long long amount = digits ? _wtoi64(normalized.substr(0, digits).c_str()) : 0;
    const wchar_t unit = digits < normalized.size() ? normalized[digits] : L'\0';
    const long long multiplier = unit == L'd' ? 1440 : unit == L'm' ? 1 : 60;
    if (!digits) {
        if (unit != L'd' && unit != L'h' && unit != L'm') return 0;
        amount = 1;
    }
    if (amount > 525600 / multiplier) return 525600;
    return static_cast<int>(amount * multiplier);
}

void ParseSubscriptionDirectives(const std::wstring& text, ParsedSubscription& parsed) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'#' || (i + 1 < text.size() && text[i + 1] == L'#')) continue;
        const std::size_t keyStart = i + 1;
        std::size_t keyEnd = keyStart;
        while (keyEnd < text.size() && IsSchemeCharacter(text[keyEnd])) ++keyEnd;
        if (keyEnd == keyStart) continue;
        std::size_t colon = keyEnd;
        while (colon < text.size() && (text[colon] == L' ' || text[colon] == L'\t')) ++colon;
        if (colon >= text.size() || text[colon] != L':') continue;
        const std::size_t valueStart = colon + 1;
        std::size_t valueEnd = valueStart;
        while (valueEnd < text.size() && text[valueEnd] != L'#' &&
            text[valueEnd] != L'\r' && text[valueEnd] != L'\n') ++valueEnd;
        const std::wstring key = Lower(text.substr(keyStart, keyEnd - keyStart));
        const std::wstring value = Trim(text.substr(valueStart, valueEnd - valueStart));
        if (key == L"name") parsed.title = value;
        else if (key == L"refresh") parsed.refreshMinutes = ParseRefreshMinutes(value);
        else if (key == L"support-url") parsed.supportUrl = value;
        i = valueEnd ? valueEnd - 1 : valueEnd;
    }
}

std::vector<SchemeStart> FindSubscriptionSchemes(const std::wstring& text) {
    std::vector<SchemeStart> starts;
    std::size_t search = 0;
    while (search < text.size()) {
        const std::size_t separator = text.find(L"://", search);
        if (separator == std::wstring::npos) break;
        std::size_t start = separator;
        while (start > 0 && IsSchemeCharacter(text[start - 1])) --start;
        const bool valid = start < separator &&
            ((text[start] >= L'a' && text[start] <= L'z') ||
                (text[start] >= L'A' && text[start] <= L'Z'));
        const bool atBoundary = start == 0 || iswspace(text[start - 1]);
        std::size_t previous = start;
        while (previous > 0 && iswspace(text[previous - 1])) --previous;
        const bool directiveValue = previous > 0 && text[previous - 1] == L':';
        if (valid && atBoundary && !directiveValue) {
            std::wstring scheme = Lower(text.substr(start, separator - start));
            if (starts.empty() || starts.back().offset != start)
                starts.push_back({ start, std::move(scheme) });
        }
        search = separator + 3;
    }
    return starts;
}

ParsedSubscription ParseSubscriptionText(const std::wstring& raw) {
    std::wstring text = UnwrapSubscriptionBase64(raw);
    if (!text.empty() && text.front() == 0xfeff) text.erase(text.begin());
    ParsedSubscription parsed;
    const std::vector<SchemeStart> schemes = FindSubscriptionSchemes(text);
    if (schemes.empty()) {
        ParseSubscriptionDirectives(text, parsed);
        return parsed;
    }
    ParseSubscriptionDirectives(text.substr(0, schemes.front().offset), parsed);
    std::set<std::wstring> known;
    for (std::size_t index = 0; index < schemes.size(); ++index) {
        const std::size_t end = index + 1 < schemes.size()
            ? schemes[index + 1].offset : text.size();
        const std::wstring segment = text.substr(schemes[index].offset, end - schemes[index].offset);
        std::wistringstream lines(segment);
        std::wstring line;
        std::wstring link;
        std::wstring localName;
        while (std::getline(lines, line)) {
            const std::wstring trimmed = Trim(line);
            if (trimmed.empty()) continue;
            if (trimmed.compare(0, 2, L"##") == 0) {
                const std::size_t colon = trimmed.find(L':');
                if (colon != std::wstring::npos &&
                    Lower(Trim(trimmed.substr(2, colon - 2))) == L"name")
                    localName = Trim(trimmed.substr(colon + 1));
                continue;
            }
            if (trimmed[0] == L'#' && trimmed.find(L':') != std::wstring::npos &&
                (Lower(trimmed).compare(0, 6, L"#name:") == 0 ||
                    Lower(trimmed).compare(0, 8, L"#refresh") == 0 ||
                    Lower(trimmed).compare(0, 12, L"#support-url") == 0)) {
                ParseSubscriptionDirectives(trimmed, parsed);
                continue;
            }
            if (!link.empty()) link.push_back(L' ');
            link += trimmed;
        }
        link = Trim(link);
        if (!link.empty() && known.insert(link).second) {
            if (schemes[index].scheme == L"vless" || schemes[index].scheme == L"vmess" ||
                schemes[index].scheme == L"trojan" || schemes[index].scheme == L"ss" ||
                schemes[index].scheme == L"socks" || schemes[index].scheme == L"socks5" ||
                schemes[index].scheme == L"http" || schemes[index].scheme == L"https" ||
                schemes[index].scheme == L"olcrtc") {
                ParsedSubscriptionLink parsedLink = { link, schemes[index].scheme, localName };
                if (parsedLink.name.empty()) parsedLink.name = ProfileName(link);
                parsed.supported.push_back(std::move(parsedLink));
            } else {
                ++parsed.unsupported;
            }
        }
    }
    return parsed;
}

std::wstring QueryResponseHeader(HINTERNET request, LPCWSTR name) {
    DWORD size = 0;
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, name,
        WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(wchar_t))
        return L"";
    std::wstring value(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, name,
        value.data(), &size, WINHTTP_NO_HEADER_INDEX))
        return L"";
    value.resize(size / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return Trim(value);
}

std::wstring DecodeProfileTitle(const std::wstring& header) {
    const std::wstring value = Trim(header);
    if (value.size() >= 7 && Lower(value.substr(0, 7)) == L"base64:")
        return Trim(Base64DecodeWide(value.substr(7)));
    return value;
}

int ParseProfileUpdateInterval(const std::wstring& header) {
    std::wstring value = Trim(header);
    if (value.size() >= 2 &&
        ((value.front() == L'"' && value.back() == L'"') ||
            (value.front() == L'\'' && value.back() == L'\'')))
        value = Trim(value.substr(1, value.size() - 2));
    if (value.empty()) return 0;
    for (wchar_t ch : value)
        if (ch < L'0' || ch > L'9') return 0;
    const long long hours = _wtoi64(value.c_str());
    if (hours <= 0) return 0;
    if (hours > 525600 / 60) return 525600;
    return static_cast<int>(hours * 60);
}

DownloadedSubscription DownloadSubscription(const std::wstring& url) {
    URL_COMPONENTS components = {};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &components) ||
        !components.lpszHostName || !components.dwHostNameLength)
        throw std::runtime_error("Некорректный URL подписки");
    const std::wstring scheme(components.lpszScheme, components.dwSchemeLength);
    const bool secure = _wcsicmp(scheme.c_str(), L"https") == 0;
    if (!secure && _wcsicmp(scheme.c_str(), L"http") != 0)
        throw std::runtime_error("Поддерживаются только http:// и https:// подписки");
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring path = components.dwUrlPathLength
        ? std::wstring(components.lpszUrlPath, components.dwUrlPathLength) : L"/";
    if (components.dwExtraInfoLength) {
        std::wstring extra(components.lpszExtraInfo, components.dwExtraInfoLength);
        const std::size_t fragment = extra.find(L'#');
        if (fragment != std::wstring::npos) extra.resize(fragment);
        path += extra;
    }
    if (path.empty()) path = L"/";

    const std::wstring userAgent = CurrentUserAgent();
    InternetHandle session{ WinHttpOpen(userAgent.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0) };
    if (!session.value) throw std::runtime_error("Не удалось открыть HTTP-сессию");
    if (!WinHttpSetTimeouts(session.value, 15000, 15000, 15000, 20000))
        throw std::runtime_error("Не удалось задать таймаут HTTP-запроса");
    InternetHandle connection{ WinHttpConnect(session.value, host.c_str(), components.nPort, 0) };
    if (!connection.value) throw std::runtime_error("Не удалось подключиться к серверу подписки");
    InternetHandle request{ WinHttpOpenRequest(connection.value, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        secure ? WINHTTP_FLAG_SECURE : 0) };
    if (!request.value) throw std::runtime_error("Не удалось создать HTTP-запрос подписки");
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_DECOMPRESSION,
        &decompression, sizeof(decompression)))
        throw std::runtime_error("Не удалось включить распаковку ответа подписки");
    std::wstring requestHeaders = L"Accept: */*\r\n";
    if (g_hwidEnabled.load() && !g_hwid.empty())
        requestHeaders += L"X-HWID: " + g_hwid + L"\r\n";
    if (!WinHttpAddRequestHeaders(request.value, requestHeaders.c_str(),
        static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD) ||
        !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr))
        throw std::runtime_error("Ошибка HTTP-запроса подписки: " +
            std::to_string(GetLastError()));
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.value,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
        status < 200 || status >= 300)
        throw std::runtime_error("Сервер подписки вернул HTTP " +
            std::to_string(status ? status : GetLastError()));

    constexpr std::size_t maxResponseSize = 8 * 1024 * 1024;
    std::string body;
    DWORD available = 0;
    do {
        available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available))
            throw std::runtime_error("Ошибка чтения ответа подписки: " +
                std::to_string(GetLastError()));
        if (body.size() + available > maxResponseSize)
            throw std::runtime_error("Ответ подписки превышает 8 МБ");
        if (!available) break;
        std::vector<char> buffer(available);
        DWORD received = 0;
        if (!WinHttpReadData(request.value, buffer.data(), available, &received))
            throw std::runtime_error("Ошибка чтения ответа подписки: " +
                std::to_string(GetLastError()));
        body.append(buffer.data(), received);
    } while (available > 0);
    if (body.empty()) throw std::runtime_error("Сервер подписки вернул пустой ответ");
    DownloadedSubscription result;
    result.body = Utf8ToWide(body);
    if (result.body.empty()) throw std::runtime_error("Ответ подписки не является UTF-8");
    result.title = DecodeProfileTitle(QueryResponseHeader(request.value, L"profile-title"));
    result.refreshMinutes = ParseProfileUpdateInterval(
        QueryResponseHeader(request.value, L"profile-update-interval"));
    return result;
}

// ==== UPDATE HELPERS INSERTED ====
bool IsNewerVersion(const std::wstring& newVersion, const std::wstring& currentVersion) {
    auto split = [](const std::wstring& value) {
        std::vector<int> parts;
        std::wstring current;
        for (wchar_t ch : value) {
            if (ch == L'.') {
                parts.push_back(_wtoi(current.c_str()));
                current.clear();
            } else if (iswdigit(ch)) {
                current.push_back(ch);
            }
        }
        if (!current.empty()) parts.push_back(_wtoi(current.c_str()));
        return parts;
    };
    std::wstring nv = newVersion;
    if (!nv.empty() && (nv[0] == L'v' || nv[0] == L'V')) nv.erase(0, 1);
    std::vector<int> n = split(nv);
    std::vector<int> c = split(currentVersion);
    const std::size_t maxLen = (std::max)(n.size(), c.size());
    for (std::size_t i = 0; i < maxLen; ++i) {
        const int ni = i < n.size() ? n[i] : 0;
        const int ci = i < c.size() ? c[i] : 0;
        if (ni != ci) return ni > ci;
    }
    return false;
}

std::wstring ExtractJsonStringField(const std::wstring& object, const std::wstring& key) {
    const std::wstring needle = L"\"" + key + L"\"";
    std::size_t pos = object.find(needle);
    if (pos == std::wstring::npos) return L"";
    pos = object.find(L':', pos + needle.size());
    if (pos == std::wstring::npos) return L"";
    ++pos;
    while (pos < object.size() && iswspace(object[pos])) ++pos;
    if (pos >= object.size() || object[pos] != L'"') return L"";
    ++pos;
    std::wstring value;
    while (pos < object.size()) {
        wchar_t ch = object[pos++];
        if (ch == L'"') break;
        if (ch == L'\\') {
            if (pos >= object.size()) break;
            wchar_t esc = object[pos++];
            switch (esc) {
            case L'n': value.push_back(L'\n'); break;
            case L'r': value.push_back(L'\r'); break;
            case L't': value.push_back(L'\t'); break;
            case L'u': {
                if (pos + 4 <= object.size()) {
                    wchar_t* end = nullptr;
                    std::wstring hex = object.substr(pos, 4);
                    value.push_back(static_cast<wchar_t>(wcstol(hex.c_str(), &end, 16)));
                    pos += 4;
                }
                break;
            }
            default: value.push_back(esc); break;
            }
        } else {
            value.push_back(ch);
        }
    }
    return value;
}

std::wstring DownloadText(const std::wstring& url, const std::wstring& accept) {
    URL_COMPONENTS components = {};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &components) ||
        !components.lpszHostName || !components.dwHostNameLength)
        throw std::runtime_error("Некорректный URL");
    const std::wstring scheme(components.lpszScheme, components.dwSchemeLength);
    const bool secure = _wcsicmp(scheme.c_str(), L"https") == 0;
    if (!secure && _wcsicmp(scheme.c_str(), L"http") != 0)
        throw std::runtime_error("Поддерживаются только http:// и https://");
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring path = components.dwUrlPathLength
        ? std::wstring(components.lpszUrlPath, components.dwUrlPathLength) : L"/";
    if (components.dwExtraInfoLength) {
        std::wstring extra(components.lpszExtraInfo, components.dwExtraInfoLength);
        const std::size_t fragment = extra.find(L'#');
        if (fragment != std::wstring::npos) extra.resize(fragment);
        path += extra;
    }
    if (path.empty()) path = L"/";

    const std::wstring userAgent = CurrentUserAgent();
    InternetHandle session{ WinHttpOpen(userAgent.c_str(),
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0) };
    if (!session.value) throw std::runtime_error("Не удалось открыть HTTP-сессию");
    if (!WinHttpSetTimeouts(session.value, 15000, 15000, 15000, 20000))
        throw std::runtime_error("Не удалось задать таймаут HTTP-запроса");
    InternetHandle connection{ WinHttpConnect(session.value, host.c_str(), components.nPort, 0) };
    if (!connection.value) throw std::runtime_error("Не удалось подключиться");
    InternetHandle request{ WinHttpOpenRequest(connection.value, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        secure ? WINHTTP_FLAG_SECURE : 0) };
    if (!request.value) throw std::runtime_error("Не удалось создать HTTP-запрос");
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
    WinHttpSetOption(request.value, WINHTTP_OPTION_DECOMPRESSION,
        &decompression, sizeof(decompression));
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));
    std::wstring requestHeaders = L"Accept: " + accept + L"\r\n";
    if (g_hwidEnabled.load() && !g_hwid.empty())
        requestHeaders += L"X-HWID: " + g_hwid + L"\r\n";
    if (!WinHttpAddRequestHeaders(request.value, requestHeaders.c_str(),
            static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD) ||
        !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr))
        throw std::runtime_error("Ошибка HTTP-запроса: " + std::to_string(GetLastError()));
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.value,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
        status < 200 || status >= 300)
        throw std::runtime_error("Сервер вернул HTTP " + std::to_string(status ? status : GetLastError()));

    constexpr std::size_t maxSize = 8 * 1024 * 1024;
    std::string body;
    DWORD available = 0;
    do {
        available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available))
            throw std::runtime_error("Ошибка чтения ответа: " + std::to_string(GetLastError()));
        if (body.size() + available > maxSize)
            throw std::runtime_error("Ответ превышает 8 МБ");
        if (!available) break;
        std::vector<char> buffer(available);
        DWORD received = 0;
        if (!WinHttpReadData(request.value, buffer.data(), available, &received))
            throw std::runtime_error("Ошибка чтения ответа: " + std::to_string(GetLastError()));
        body.append(buffer.data(), received);
    } while (available > 0);
    if (body.empty()) throw std::runtime_error("Пустой ответ сервера");
    return Utf8ToWide(body);
}

void PerformUpdateCheck(bool force, bool notifyNotAvailableOnNoUpdate) {
    if (!force && !g_updateVersion.empty() && IsNewerVersion(g_updateVersion, APP_VERSION)) {
        PostMessageW(g_window, WM_APP_UPDATE_AVAILABLE, 0, 0);
        return;
    }
    if (!force && g_updateLastCheck > 0) {
        const std::uint64_t now = UnixTimeMs();
        if (now - g_updateLastCheck < 24ULL * 60 * 60 * 1000) return;
    }
    try {
        const std::wstring body = DownloadText(L"https://api.github.com/repos/hl2mp/nodetun/releases/latest",
            L"application/vnd.github+json");
        std::wstring version = ExtractJsonStringField(body, L"tag_name");
        if (!version.empty() && (version[0] == L'v' || version[0] == L'V')) version.erase(0, 1);
        if (version.empty()) throw std::runtime_error("Не найден tag_name");
        if (!IsNewerVersion(version, APP_VERSION)) {
            g_updateLastCheck = UnixTimeMs();
            g_updateVersion.clear();
            g_updateFileName.clear();
            g_updateDownloadUrl.clear();
            g_updateFileSize = 0;
            g_updateLocalFile.clear();
            SaveStore();
            if (force && notifyNotAvailableOnNoUpdate) PostMessageW(g_window, WM_APP_UPDATE_NOT_AVAILABLE, 0, 0);
            return;
        }
        std::wstring downloadUrl;
        std::wstring fileName;
        std::uint64_t fileSize = 0;
        std::size_t assetsPos = body.find(L"\"assets\"");
        if (assetsPos != std::wstring::npos) {
            std::size_t arrStart = body.find(L'[', assetsPos);
            if (arrStart != std::wstring::npos) {
                int depth = 0;
                std::size_t objStart = std::wstring::npos;
                for (std::size_t j = arrStart; j < body.size(); ++j) {
                    if (body[j] == L'{') {
                        if (depth == 0) objStart = j;
                        ++depth;
                    } else if (body[j] == L'}') {
                        --depth;
                        if (depth == 0 && objStart != std::wstring::npos) {
                            std::wstring obj = body.substr(objStart, j - objStart + 1);
                            std::wstring name = ExtractJsonStringField(obj, L"name");
                            if (name.size() >= 4 && Lower(name.substr(name.size() - 4)) == L".zip") {
                                downloadUrl = ExtractJsonStringField(obj, L"browser_download_url");
                                fileName = name;
                                std::size_t sp = obj.find(L"\"size\"");
                                if (sp != std::wstring::npos) {
                                    sp = obj.find(L':', sp);
                                    if (sp != std::wstring::npos) {
                                        ++sp;
                                        while (sp < obj.size() && iswspace(obj[sp])) ++sp;
                                        fileSize = static_cast<std::uint64_t>(_wtoi64(obj.c_str() + sp));
                                    }
                                }
                                break;
                            }
                            objStart = std::wstring::npos;
                        }
                    }
                }
            }
        }
        if (downloadUrl.empty()) throw std::runtime_error("Не найден архив обновления");
        g_updateVersion = version;
        g_updateFileName = fileName;
        g_updateDownloadUrl = downloadUrl;
        g_updateFileSize = fileSize;
        g_updateLocalFile.clear();
        SaveStore();
        PostMessageW(g_window, WM_APP_UPDATE_AVAILABLE, 0, 0);
    } catch (const std::exception& e) {
        g_updateError = Utf8ToWide(e.what());
        if (force && notifyNotAvailableOnNoUpdate) PostMessageW(g_window, WM_APP_UPDATE_ERROR, 0, 0);
        QueueLog(L"app", L"Проверка обновлений: " + Utf8ToWide(e.what()));
    }
}

void StartUpdateCheckOnStartup() {
    std::wstring error;
    StartManagedWorker([]() {
        Sleep(2000);
        PerformUpdateCheck(false, false);
    }, error);
}

void OnCheckUpdateRequested() {
    std::wstring error;
    StartManagedWorker([]() { PerformUpdateCheck(true, true); }, error);
}

void PerformUpdateDownload() {
    if (g_updateDownloading.load()) return;
    if (g_updateDownloadUrl.empty()) return;
    g_updateDownloading = true;
    g_updateCancelRequested = false;
    g_updateProgress = 0;
    PostMessageW(g_window, WM_APP_UPDATE_DOWNLOADING, TRUE, 0);
    
    wchar_t tempPath[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempPath);
    std::wstring dir = std::wstring(tempPath) + L"NodeTun-update\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring destination = dir + (g_updateFileName.empty() ? L"update.zip" : g_updateFileName);

    bool success = false;
    URL_COMPONENTS components = {};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (WinHttpCrackUrl(g_updateDownloadUrl.c_str(), 0, 0, &components) &&
        components.lpszHostName && components.dwHostNameLength) {
        const std::wstring scheme(components.lpszScheme, components.dwSchemeLength);
        const bool secure = _wcsicmp(scheme.c_str(), L"https") == 0;
        const std::wstring host(components.lpszHostName, components.dwHostNameLength);
        std::wstring path = components.dwUrlPathLength
            ? std::wstring(components.lpszUrlPath, components.dwUrlPathLength) : L"/";
        if (components.dwExtraInfoLength) {
            std::wstring extra(components.lpszExtraInfo, components.dwExtraInfoLength);
            const std::size_t fragment = extra.find(L'#');
            if (fragment != std::wstring::npos) extra.resize(fragment);
            path += extra;
        }
        if (path.empty()) path = L"/";

        const std::wstring userAgent = CurrentUserAgent();
        InternetHandle session{ WinHttpOpen(userAgent.c_str(),
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS, 0) };
        if (session.value && WinHttpSetTimeouts(session.value, 15000, 15000, 15000, 30000)) {
            InternetHandle connection{ WinHttpConnect(session.value, host.c_str(), components.nPort, 0) };
            if (connection.value) {
                InternetHandle request{ WinHttpOpenRequest(connection.value, L"GET", path.c_str(),
                    nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                    secure ? WINHTTP_FLAG_SECURE : 0) };
                if (request.value) {
                    {
                        std::lock_guard<std::mutex> lock(g_updateHttpMutex);
                        g_updateSession = session.value;
                        g_updateConnection = connection.value;
                        g_updateRequest = request.value;
                    }
                    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
                    WinHttpSetOption(request.value, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
                    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
                    WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));
                    std::wstring headers = L"Accept: */*\r\n";
                    if (WinHttpAddRequestHeaders(request.value, headers.c_str(), static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD) &&
                        WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                        WinHttpReceiveResponse(request.value, nullptr)) {
                        DWORD status = 0; DWORD ss = sizeof(status);
                        WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &ss, WINHTTP_NO_HEADER_INDEX);
                        if (status >= 200 && status < 300) {
                            HANDLE file = CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                            if (file != INVALID_HANDLE_VALUE) {
                                std::uint64_t total = g_updateFileSize;
                                wchar_t buf[64] = {};
                                DWORD bufSize = sizeof(buf);
                                if (WinHttpQueryHeaders(request.value, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, buf, &bufSize, WINHTTP_NO_HEADER_INDEX)) {
                                    std::uint64_t cl = _wtoi64(buf);
                                    if (cl > 0) total = cl;
                                }
                                std::uint64_t downloaded = 0;
                                int lastProgress = -1;
                                DWORD available = 0;
                                bool cancelled = false;
                                for (;;) {
                                    if (g_updateCancelRequested.load()) { cancelled = true; break; }
                                    available = 0;
                                    if (!WinHttpQueryDataAvailable(request.value, &available)) break;
                                    if (available == 0) break;
                                    std::vector<char> buffer(available);
                                    DWORD received = 0;
                                    if (!WinHttpReadData(request.value, buffer.data(), available, &received)) break;
                                    DWORD written = 0;
                                    if (!WriteFile(file, buffer.data(), received, &written, nullptr) || written != received) break;
                                    downloaded += received;
                                    if (total > 0) {
                                        int percent = static_cast<int>(downloaded * 100 / total);
                                        if (percent != lastProgress) {
                                            lastProgress = percent;
                                            g_updateProgress = percent;
                                            PostMessageW(g_window, WM_APP_UPDATE_PROGRESS, percent, 0);
                                        }
                                    }
                                }
                                CloseHandle(file);
                                if (cancelled) {
                                    DeleteFileW(destination.c_str());
                                } else if (downloaded > 0) {
                                    success = true;
                                } else {
                                    DeleteFileW(destination.c_str());
                                }
                            }
                        }
                    }
                    {
                        std::lock_guard<std::mutex> lock(g_updateHttpMutex);
                        g_updateSession = nullptr;
                        g_updateConnection = nullptr;
                        g_updateRequest = nullptr;
                    }
                }
            }
        }
    }

    g_updateDownloading = false;
    if (g_updateCancelRequested.load()) {
        g_updateCancelRequested = false;
        PostMessageW(g_window, WM_APP_UPDATE_DOWNLOADING, FALSE, 0);
        return;
    }
    if (success) {
                g_updateLocalFile = destination;
        PostMessageW(g_window, WM_APP_UPDATE_PROGRESS, 100, 0);
        PostMessageW(g_window, WM_APP_UPDATE_DOWNLOADED, 0, 0);
    } else {
        PostMessageW(g_window, WM_APP_UPDATE_DOWNLOADING, FALSE, 0);
        QueueLog(L"app", L"Не удалось скачать обновление");
    }
}

void CancelUpdateDownload() {
    g_updateCancelRequested = true;
    std::lock_guard<std::mutex> lock(g_updateHttpMutex);
    if (g_updateRequest) {
        WinHttpCloseHandle(g_updateRequest);
        g_updateRequest = nullptr;
    }
    if (g_updateConnection) {
        WinHttpCloseHandle(g_updateConnection);
        g_updateConnection = nullptr;
    }
    if (g_updateSession) {
        WinHttpCloseHandle(g_updateSession);
        g_updateSession = nullptr;
    }
}

void InstallUpdate() {
    if (g_updateLocalFile.empty()) return;
    wchar_t tempPath[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempPath);
    const std::wstring batPath = std::wstring(tempPath) + L"nodetun-update.bat";
    std::wstring appDir = g_root;
    std::wstring exePath = appDir + L"\\NodeTun.exe";
    std::wostringstream bat;
    bat << L"@echo off\r\n";
    bat << L"ping -n 6 127.0.0.1 >nul\r\n";
    bat << L"powershell -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" << g_updateLocalFile << L"' -DestinationPath '" << appDir << L"' -Force\"\r\n";
    bat << L"start \"\" \"" << exePath << L"\"\r\n";
    bat << L"del \"%~f0\"\r\n";
    std::string bytes = WideToUtf8(bat.str());
    HANDLE h = CreateFileW(batPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(h);
    }
    ShellExecuteW(nullptr, L"open", batPath.c_str(), nullptr, appDir.c_str(), SW_HIDE);
    PostMessageW(g_window, WM_CLOSE, 0, 0);
}

void OnStartUpdateRequested() {
            std::wstring error;
    StartManagedWorker(PerformUpdateDownload, error);
    }

void OnCancelUpdateRequested() {
    CancelUpdateDownload();
    // ensure state reset
    g_updateDownloading = false;
    NotifyUpdateDownloading(false);
}

void OnInstallUpdateRequested() {
    InstallUpdate();
}

void ClearUpdateState() {
    g_updateVersion.clear();
    g_updateFileName.clear();
    g_updateDownloadUrl.clear();
    g_updateFileSize = 0;
    g_updateLocalFile.clear();
}
// ==== END UPDATE HELPERS ====

void ReapWorkers() {
    for (auto it = g_workers.begin(); it != g_workers.end();) {
        if (it->done && it->done->load()) {
            if (it->thread.joinable()) it->thread.join();
            it = g_workers.erase(it);
        } else {
            ++it;
        }
    }
}

bool StartManagedWorker(std::function<void()> action, std::wstring& error) {
    ReapWorkers();
    try {
        g_workers.emplace_back();
        ManagedWorker& worker = g_workers.back();
        worker.done = std::make_shared<std::atomic<bool>>(false);
        const auto done = worker.done;
        worker.thread = std::thread([action = std::move(action), done]() {
            try {
                action();
            } catch (const std::exception& exception) {
                QueueLog(L"app", L"Фоновая операция завершилась ошибкой: " +
                    Utf8ToWide(exception.what()));
            } catch (...) {
                QueueLog(L"app", L"Фоновая операция завершилась неизвестной ошибкой");
            }
            done->store(true);
        });
        return true;
    } catch (const std::exception& exception) {
        if (!g_workers.empty() && !g_workers.back().thread.joinable())
            g_workers.pop_back();
        error = L"Не удалось запустить фоновую операцию: " + Utf8ToWide(exception.what());
        return false;
    }
}

void JoinManagedWorkers() {
    for (auto& worker : g_workers)
        if (worker.thread.joinable()) worker.thread.detach();
    g_workers.clear();
}

void QueueSubscriptionResult(SubscriptionLoadResult result) {
    if (g_shuttingDown.load()) return;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        g_subscriptionResults.push_back(std::move(result));
    }
    if (!g_window || !PostMessageW(g_window, WM_APP_SUBSCRIPTION, 0, 0))
        QueueLog(L"app", L"Не удалось передать результат загрузки подписки в интерфейс");
}

bool StartSubscriptionLoad(const std::wstring& id, bool isNew, std::wstring& error) {
    Subscription* subscription = FindSubscription(id);
    if (!subscription) {
        error = L"Подписка не найдена";
        return false;
    }
    if (!g_subscriptionsInFlight.insert(id).second) {
        error = L"Подписка уже обновляется";
        return false;
    }
    g_loadingSubscriptions.insert(id);
    const std::wstring url = subscription->url;
    NotifyProfiles();
    if (!StartManagedWorker([id, url, isNew]() {
        SubscriptionLoadResult result;
        result.id = id;
        result.isNew = isNew;
        try {
            const DownloadedSubscription download = DownloadSubscription(url);
            result.parsed = ParseSubscriptionText(download.body);
            if (!download.title.empty()) result.parsed.title = download.title;
            if (download.refreshMinutes > 0)
                result.parsed.refreshMinutes = download.refreshMinutes;
            result.ok = true;
        } catch (const std::exception& exception) {
            result.error = L"Не удалось загрузить подписку: " + Utf8ToWide(exception.what());
        }
        QueueSubscriptionResult(std::move(result));
    }, error)) {
        g_subscriptionsInFlight.erase(id);
        g_loadingSubscriptions.erase(id);
        NotifyProfiles();
        return false;
    }
    return true;
}

std::wstring AddOrRefreshSubscription(const std::wstring& url) {
    Subscription* subscription = nullptr;
    for (auto& existing : g_subscriptions) {
        if (existing.url == url) {
            subscription = &existing;
            break;
        }
    }
    bool isNew = false;
    if (!subscription) {
        g_subscriptions.push_back({ NewId(), url, L"", 0, L"", UnixTimeMs(), 0 });
        subscription = &g_subscriptions.back();
        isNew = true;
        if (!SaveStore()) {
            g_subscriptions.pop_back();
            return ResultJson(false, L"Не удалось сохранить подписку");
        }
    }
    std::wstring error;
    if (!StartSubscriptionLoad(subscription->id, isNew, error)) {
        if (isNew) {
            const std::wstring failedId = subscription->id;
            g_subscriptions.erase(std::remove_if(g_subscriptions.begin(), g_subscriptions.end(),
                [&](const Subscription& item) { return item.id == failedId; }), g_subscriptions.end());
            if (!SaveStore()) QueueLog(L"app", L"Не удалось удалить несостоявшуюся подписку из хранилища");
            NotifyProfiles();
        }
        return ResultJson(false, error);
    }
    return L"{\"ok\":true,\"added\":0,\"total\":0,\"unsupported\":0,\"title\":" +
        JsonQuote(subscription->name) + L",\"message\":" +
        JsonQuote(L"Загружаем подписку: " + HostOfUrl(subscription->url)) +
        L",\"loading\":true}";
}

std::wstring UnwrapImportPayload(const std::wstring& payload) {
    const std::wstring candidate = Trim(payload);
    if (candidate.find(L"://") != std::wstring::npos) return candidate;

    std::wstring normalized;
    normalized.reserve(candidate.size());
    for (wchar_t ch : candidate) {
        if (ch == L'\r' || ch == L'\n') continue;
        if (ch == L' ') normalized.push_back(L'+');
        else if (ch == L'-') normalized.push_back(L'+');
        else if (ch == L'_') normalized.push_back(L'/');
        else normalized.push_back(ch);
    }
    while (normalized.size() % 4 != 0) normalized.push_back(L'=');

    DWORD bytes = 0;
    if (!CryptStringToBinaryW(normalized.c_str(), static_cast<DWORD>(normalized.size()),
            CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr))
        return candidate;
    std::vector<BYTE> buffer(bytes);
    if (!CryptStringToBinaryW(normalized.c_str(), static_cast<DWORD>(normalized.size()),
            CRYPT_STRING_BASE64, buffer.data(), &bytes, nullptr, nullptr))
        return candidate;
    if (bytes == 0) return candidate;
    std::string utf8(reinterpret_cast<const char*>(buffer.data()), bytes);
    const std::wstring decoded = Utf8ToWide(utf8);
    return decoded.empty() ? candidate : decoded;
}

void HandleImportUrl(const std::wstring& rawUrl) {
    const std::wstring text = Trim(rawUrl);
    if (text.empty()) return;
    if (!(text.size() >= 10 && text.substr(0, 10) == L"nodeway://")) return;

    const std::size_t hash = text.find(L'#');
    if (hash == std::wstring::npos) {
        QueueLog(L"app", L"Ссылка импорта без адреса подписки");
        return;
    }
    std::wstring payload = Trim(text.substr(hash + 1));
    if (payload.empty()) {
        QueueLog(L"app", L"Ссылка импорта без адреса подписки");
        return;
    }
    if (payload.size() > 8192) {
        QueueLog(L"app", L"Адрес подписки в ссылке импорта слишком длинный");
        return;
    }
    const std::wstring url = UnwrapImportPayload(payload);
    if (url.compare(0, 7, L"http://") != 0 && url.compare(0, 8, L"https://") != 0) {
        QueueLog(L"app", L"Ссылка импорта не содержит адреса подписки");
        return;
    }
    for (const auto& subscription : g_subscriptions) {
        if (subscription.url == url) {
            QueueLog(L"app", L"Подписка уже в списке: " + url);
            return;
        }
    }
    QueueLog(L"app", L"Импорт подписки из ссылки: " + HostOfUrl(url));
    AddOrRefreshSubscription(url);
}

void RegisterProtocolHandler() {
    wchar_t modulePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, modulePath, MAX_PATH)) return;
    const std::wstring exe = modulePath;

    HKEY root = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\nodeway", 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_SET_VALUE | KEY_CREATE_SUB_KEY, nullptr, &root, nullptr) != ERROR_SUCCESS)
        return;

    const std::wstring description = L"URL:NodeTun Protocol";
    RegSetValueExW(root, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(description.c_str()),
        static_cast<DWORD>((description.size() + 1) * sizeof(wchar_t)));
    const std::wstring empty;
    RegSetValueExW(root, L"URL Protocol", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(empty.c_str()), sizeof(wchar_t));

    HKEY iconKey = nullptr;
    if (RegCreateKeyExW(root, L"DefaultIcon", 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE, nullptr, &iconKey, nullptr) == ERROR_SUCCESS) {
        const std::wstring iconValue = exe + L",0";
        RegSetValueExW(iconKey, nullptr, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(iconValue.c_str()),
            static_cast<DWORD>((iconValue.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(iconKey);
    }

    HKEY shellKey = nullptr;
    if (RegCreateKeyExW(root, L"shell", 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_CREATE_SUB_KEY, nullptr, &shellKey, nullptr) == ERROR_SUCCESS) {
        HKEY openKey = nullptr;
        if (RegCreateKeyExW(shellKey, L"open", 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_CREATE_SUB_KEY, nullptr, &openKey, nullptr) == ERROR_SUCCESS) {
            HKEY commandKey = nullptr;
            if (RegCreateKeyExW(openKey, L"command", 0, nullptr, REG_OPTION_NON_VOLATILE,
                    KEY_SET_VALUE, nullptr, &commandKey, nullptr) == ERROR_SUCCESS) {
                const std::wstring commandValue = L"\"" + exe + L"\" \"%1\"";
                RegSetValueExW(commandKey, nullptr, 0, REG_SZ,
                    reinterpret_cast<const BYTE*>(commandValue.c_str()),
                    static_cast<DWORD>((commandValue.size() + 1) * sizeof(wchar_t)));
                RegCloseKey(commandKey);
            }
            RegCloseKey(openKey);
        }
        RegCloseKey(shellKey);
    }
    RegCloseKey(root);
}

void ApplySubscriptionResult(SubscriptionLoadResult result) {
    g_subscriptionsInFlight.erase(result.id);
    g_loadingSubscriptions.erase(result.id);
    Subscription* subscription = FindSubscription(result.id);
    if (!subscription) return;
    if (!result.ok || result.parsed.supported.empty()) {
        std::wstring message = result.error;
        if (result.ok)
            message = result.parsed.unsupported
                ? L"Подписка не содержит поддерживаемых ссылок vless:// или olcrtc://"
                : L"В ответе подписки не найдены ссылки серверов";
        if (result.isNew) {
            g_subscriptions.erase(std::remove_if(g_subscriptions.begin(), g_subscriptions.end(),
                [&](const Subscription& item) { return item.id == result.id; }), g_subscriptions.end());
        } else {
            g_lastAutoAttempt[result.id] = UnixTimeMs();
        }
        if (!SaveStore()) QueueLog(L"app", L"Не удалось сохранить состояние после ошибки подписки");
        NotifyImport(L"{\"ok\":false,\"loading\":false,\"message\":" + JsonQuote(message) + L"}");
        NotifyProfiles();
        QueueLog(L"app", message);
        return;
    }

    std::vector<Profile> replacement;
    replacement.reserve(result.parsed.supported.size());
    unsigned invalid = 0;
    for (const auto& entry : result.parsed.supported) {
        Vless vless;
        Olcrtc olcrtc;
        std::wstring error;
        bool isOlcrtc = false;
        if (!ParseProfile(entry.raw, vless, olcrtc, isOlcrtc, error)) {
            ++invalid;
            continue;
        }
        const auto old = std::find_if(g_profiles.begin(), g_profiles.end(),
            [&](const Profile& profile) {
                return profile.subscriptionId == result.id && profile.link == entry.raw;
            });
        Profile profile = {
            old == g_profiles.end() ? NewId() : old->id,
            entry.name.empty() ? ProfileName(entry.raw) : entry.name,
            entry.raw,
            L"subscription",
            result.id
        };
        replacement.push_back(std::move(profile));
    }
    if (replacement.empty()) {
        const std::wstring message = L"В подписке нет корректных поддерживаемых профилей";
        if (result.isNew)
            g_subscriptions.erase(std::remove_if(g_subscriptions.begin(), g_subscriptions.end(),
                [&](const Subscription& item) { return item.id == result.id; }), g_subscriptions.end());
        else
            g_lastAutoAttempt[result.id] = UnixTimeMs();
        if (!SaveStore()) QueueLog(L"app", L"Не удалось сохранить состояние после ошибки подписки");
        NotifyImport(L"{\"ok\":false,\"loading\":false,\"message\":" + JsonQuote(message) + L"}");
        NotifyProfiles();
        QueueLog(L"app", message);
        return;
    }

    const std::vector<Profile> previousProfiles = g_profiles;
    const std::vector<Subscription> previousSubscriptions = g_subscriptions;
    const std::wstring previousSelectedId = g_selectedId;
    const Subscription previousSubscription = *subscription;
    g_profiles.erase(std::remove_if(g_profiles.begin(), g_profiles.end(),
        [&](const Profile& profile) { return profile.subscriptionId == result.id; }), g_profiles.end());
    g_profiles.insert(g_profiles.end(), replacement.begin(), replacement.end());
    if (std::none_of(g_profiles.begin(), g_profiles.end(),
        [&](const Profile& profile) { return profile.id == g_selectedId; }))
        g_selectedId = replacement.front().id;
    subscription = FindSubscription(result.id);
    if (subscription) {
        subscription->name = result.parsed.title.empty()
            ? HostOfUrl(subscription->url) : result.parsed.title;
        subscription->refreshMinutes = result.parsed.refreshMinutes;
        subscription->supportUrl = result.parsed.supportUrl;
        subscription->updatedAt = UnixTimeMs();
    }
    g_lastAutoAttempt.erase(result.id);
    if (!SaveStore()) {
        g_profiles = previousProfiles;
        g_subscriptions = previousSubscriptions;
        g_selectedId = previousSelectedId;
        if (Subscription* restored = FindSubscription(result.id)) *restored = previousSubscription;
        NotifyImport(L"{\"ok\":false,\"loading\":false,\"message\":" +
            JsonQuote(L"Не удалось сохранить загруженную подписку") + L"}");
        NotifyProfiles();
        QueueLog(L"app", L"Не удалось сохранить загруженную подписку");
        return;
    }
    const std::wstring message = L"Подписка обновлена: " +
        std::to_wstring(replacement.size()) + L" профилей" +
        (invalid ? L", пропущено некорректных: " + std::to_wstring(invalid) : L"") +
        (result.parsed.unsupported ? L", неподдерживаемых: " +
            std::to_wstring(result.parsed.unsupported) : L"");
    NotifyImport(L"{\"ok\":true,\"loading\":false,\"added\":" +
        std::to_wstring(replacement.size()) + L",\"total\":" +
        std::to_wstring(replacement.size() + invalid + result.parsed.unsupported) +
        L",\"unsupported\":" + std::to_wstring(result.parsed.unsupported + invalid) +
        L",\"title\":" + JsonQuote(subscription->name) +
        L",\"message\":" + JsonQuote(message) + L"}");
    NotifyProfiles();
    QueueLog(L"app", message);
}

void HandleSubscriptionResults() {
    std::vector<SubscriptionLoadResult> results;
    {
        std::lock_guard<std::mutex> lock(g_asyncMutex);
        results.swap(g_subscriptionResults);
    }
    for (auto& result : results) ApplySubscriptionResult(std::move(result));
}

std::wstring RefreshSubscription(const std::wstring& id) {
    std::wstring error;
    if (!StartSubscriptionLoad(id, false, error)) {
        NotifyImport(L"{\"ok\":false,\"loading\":false,\"message\":" + JsonQuote(error) + L"}");
        return ResultJson(false, error);
    }
    return L"{\"ok\":true,\"loading\":true,\"message\":" +
        JsonQuote(L"Обновление подписки запущено") + L"}";
}

std::wstring RemoveSubscription(const std::wstring& id) {
    if (!FindSubscription(id)) {
        NotifyImport(L"{\"ok\":false,\"message\":\"Подписка не найдена\"}");
        return ResultJson(false, L"Подписка не найдена");
    }
    for (const auto& profile : g_profiles) {
        if (profile.subscriptionId == id && profile.id == g_activeId)
            PostMessageW(g_window, WM_APP_DISCONNECT, 0, 0);
    }
    const auto oldSubscriptions = g_subscriptions;
    const auto oldProfiles = g_profiles;
    const std::wstring oldSelectedId = g_selectedId;
    g_subscriptions.erase(std::remove_if(g_subscriptions.begin(), g_subscriptions.end(),
        [&](const Subscription& item) { return item.id == id; }), g_subscriptions.end());
    g_profiles.erase(std::remove_if(g_profiles.begin(), g_profiles.end(),
        [&](const Profile& profile) { return profile.subscriptionId == id; }), g_profiles.end());
    g_loadingSubscriptions.erase(id);
    g_subscriptionsInFlight.erase(id);
    g_lastAutoAttempt.erase(id);
    if (!FindProfile(g_selectedId)) g_selectedId.clear();
    if (!SaveStore()) {
        g_subscriptions = oldSubscriptions;
        g_profiles = oldProfiles;
        g_selectedId = oldSelectedId;
        NotifyImport(L"{\"ok\":false,\"message\":" +
            JsonQuote(L"Не удалось сохранить удаление подписки") + L"}");
        return ResultJson(false, L"Не удалось сохранить удаление подписки");
    }
    NotifyProfiles();
    return ResultJson(true, L"Подписка удалена");
}

void OnSubscriptionTimer() {
    const std::uint64_t now = UnixTimeMs();
    for (const auto& subscription : g_subscriptions) {
        if (g_subscriptionsInFlight.count(subscription.id) ||
            (subscription.updatedAt && subscription.refreshMinutes <= 0))
            continue;
        const std::uint64_t next = NextRefreshAt(subscription);
        if (next && now >= next) {
            g_lastAutoAttempt[subscription.id] = now;
            std::wstring error;
            if (!StartSubscriptionLoad(subscription.id, false, error)) {
                QueueLog(L"app", L"Не удалось запустить автообновление подписки: " + error);
            }
        }
    }

    // Reschedule the subscription timer to fire at the nearest upcoming
    // due time, so the refresh happens as close as possible to the exact
    // due moment instead of waiting up to a full minute for the next tick.
    {
        std::uint64_t nearest = 0;
        for (const auto& subscription : g_subscriptions) {
            if (g_subscriptionsInFlight.count(subscription.id) ||
                (subscription.updatedAt && subscription.refreshMinutes <= 0))
                continue;
            const std::uint64_t due = NextRefreshAt(subscription);
            if (!due) continue;
            if (due > now && (nearest == 0 || due < nearest)) nearest = due;
        }
        if (nearest > now) {
            const std::uint64_t delta = nearest - now;
            // SetTimer takes a DWORD of milliseconds; cap the exact delay at
            // one day to avoid overflow (and busy-looping) for far-future
            // due times, falling back to one-minute polling in that case.
            const DWORD delay = delta <= 86400000ULL
                ? static_cast<DWORD>(delta) : 60000;
            KillTimer(g_window, SUBSCRIPTION_TIMER);
            SetTimer(g_window, SUBSCRIPTION_TIMER, delay, nullptr);
        } else {
            KillTimer(g_window, SUBSCRIPTION_TIMER);
            SetTimer(g_window, SUBSCRIPTION_TIMER, 60000, nullptr);
        }
    }
}

std::wstring ReadClipboardText() {
    if (!OpenClipboard(g_window)) return L"";
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (!handle) {
        CloseClipboard();
        return L"";
    }
    const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(handle));
    std::wstring value = text ? text : L"";
    if (text) GlobalUnlock(handle);
    CloseClipboard();
    return value;
}

std::wstring ImportText(const std::wstring& input, const std::wstring& source = L"clipboard") {
    const std::wstring text = Trim(input);
    if (text.empty())
        return ResultJson(false, source == L"clipboard" ? L"В буфере обмена нет текста" : L"Не указана ссылка");
    const std::wstring first = Trim(text.substr(0, text.find_first_of(L"\r\n")));
    const std::wstring normalizedFirst = Lower(first);
    if (normalizedFirst.compare(0, 10, L"nodeway://") == 0) {
        const std::size_t hash = first.find(L'#');
        if (hash == std::wstring::npos)
            return ResultJson(false, L"Ссылка импорта не содержит адреса подписки");
        const std::wstring payload = Trim(first.substr(hash + 1));
        if (payload.empty() || payload.size() > 8192)
            return ResultJson(false, L"Ссылка импорта не содержит адреса подписки");
        const std::wstring url = UnwrapImportPayload(payload);
        if (url.compare(0, 7, L"http://") != 0 && url.compare(0, 8, L"https://") != 0)
            return ResultJson(false, L"Ссылка импорта не содержит адреса подписки");
        return AddOrRefreshSubscription(url);
    }
    if (normalizedFirst.compare(0, 7, L"http://") == 0 ||
        normalizedFirst.compare(0, 8, L"https://") == 0) {
        return AddOrRefreshSubscription(first);
    }

    const ParsedSubscription parsed = ParseSubscriptionText(text);
    if (parsed.supported.empty())
        return ResultJson(false, L"Не найдены ссылки vless:// или olcrtc://");

    unsigned added = 0;
    std::wstring firstError;
    for (const auto& entry : parsed.supported) {
        std::wstring id, error;
        const std::size_t before = g_profiles.size();
        if (AddProfile(entry.raw, entry.name, source, id, error) &&
            g_profiles.size() > before) {
            ++added;
        } else if (!error.empty() && firstError.empty()) {
            firstError = error;
        }
    }
    if (added > 0) {
        NotifyProfiles();
        return L"{\"ok\":true,\"added\":" + std::to_wstring(added) +
            L",\"total\":" + std::to_wstring(parsed.supported.size()) +
            L",\"unsupported\":" + std::to_wstring(parsed.unsupported) +
            L",\"message\":" + JsonQuote(L"Добавлено профилей: " + std::to_wstring(added)) + L"}";
    }
    if (!firstError.empty()) return ResultJson(false, firstError);
    return ResultJson(false, L"Такие ссылки уже были добавлены");
}

void AppendQueuedLogs() {
    std::vector<std::wstring> entries;
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        entries.swap(g_pendingLogs);
    }
    if (entries.empty()) return;
    const std::uint64_t now = UnixTimeMs();
    std::wostringstream json;
    json << L"window.onJournalEntries&&window.onJournalEntries([";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::size_t separator = entries[i].find(L'\t');
        const std::wstring source = entries[i].substr(0, separator);
        const std::wstring message = separator == std::wstring::npos ? entries[i] : entries[i].substr(separator + 1);
        if (i) json << L',';
        json << L"{\"t\":" << now << L",\"s\":" << JsonQuote(source)
            << L",\"l\":\"info\",\"m\":" << JsonQuote(message) << L'}';
    }
    json << L"]);";
    ExecuteScript(json.str());
}

std::wstring GetArgumentString(DISPPARAMS* params, UINT index) {
    if (!params || index >= params->cArgs) return L"";
    VARIANT converted;
    VariantInit(&converted);
    const UINT actual = params->cArgs - index - 1;
    if (FAILED(VariantChangeType(&converted, &params->rgvarg[actual], 0, VT_BSTR))) {
        VariantClear(&converted);
        return L"";
    }
    std::wstring value(converted.bstrVal ? converted.bstrVal : L"");
    VariantClear(&converted);
    return value;
}

bool GetArgumentBool(DISPPARAMS* params, UINT index) {
    if (!params || index >= params->cArgs) return false;
    VARIANT converted;
    VariantInit(&converted);
    const UINT actual = params->cArgs - index - 1;
    if (FAILED(VariantChangeType(&converted, &params->rgvarg[actual], 0, VT_BOOL))) {
        VariantClear(&converted);
        return false;
    }
    const bool value = converted.boolVal == VARIANT_TRUE;
    VariantClear(&converted);
    return value;
}

void SetReturnString(VARIANT* result, const std::wstring& value) {
    if (!result) return;
    result->vt = VT_BSTR;
    result->bstrVal = SysAllocStringLen(value.data(), static_cast<UINT>(value.size()));
}

bool ParseJsonStringArray(const std::wstring& text, std::vector<std::wstring>& out) {
    out.clear();
    std::size_t i = 0;
    const auto skip = [&]() { while (i < text.size() && iswspace(text[i])) ++i; };
    skip();
    if (i >= text.size() || text[i++] != L'[') return false;
    skip();
    if (i < text.size() && text[i] == L']') return true;
    for (;;) {
        skip();
        if (i >= text.size() || text[i++] != L'"') return false;
        std::wstring value;
        for (;;) {
            if (i >= text.size()) return false;
            wchar_t ch = text[i++];
            if (ch == L'"') break;
            if (ch == L'\\') {
                if (i >= text.size()) return false;
                ch = text[i++];
                switch (ch) {
                case L'b': ch = L'\b'; break;
                case L'f': ch = L'\f'; break;
                case L'n': ch = L'\n'; break;
                case L'r': ch = L'\r'; break;
                case L't': ch = L'\t'; break;
                case L'u': {
                    if (i + 4 > text.size()) return false;
                    wchar_t* end = nullptr;
                    const std::wstring hex = text.substr(i, 4);
                    ch = static_cast<wchar_t>(wcstol(hex.c_str(), &end, 16));
                    if (!end || *end != L'\0') return false;
                    i += 4;
                    break;
                }
                default: break; // \\ \" \/ — символ как есть
                }
            }
            value.push_back(ch);
        }
        out.push_back(std::move(value));
        skip();
        if (i >= text.size()) return false;
        if (text[i] == L',') { ++i; continue; }
        return text[i] == L']';
    }
}

std::wstring SplitEffectiveKey() {
    if (g_splitMode == L"all" || g_splitApps.empty()) return L"";
    std::wstring key = g_splitMode;
    for (const auto& app : g_splitApps) key += L"\n" + app;
    return key;
}

// Настройки split применяются при следующем подключении; если туннель уже работает
// и действующие правила изменились — перезапускаем активный профиль.
std::wstring ApplySplitChange(const std::wstring& previousKey) {
    const bool reconnecting = SplitEffectiveKey() != previousKey && !g_activeId.empty() &&
        g_connectionMode == L"vpn" && (g_vpnState == L"connected" || g_vpnState == L"connecting");
    bool posted = false;
    if (reconnecting) {
        auto* copy = new std::wstring(g_activeId);
        posted = PostMessageW(g_window, WM_APP_SET_MODE, 0, reinterpret_cast<LPARAM>(copy)) != FALSE;
        if (!posted) delete copy;
    }
    return L"{\"ok\":true,\"reconnecting\":" + JsonBool(posted) + L"}";
}

std::wstring Base64EncodeBytes(const uint8_t* data, DWORD len) {
    if (!data || len == 0) return L"";
    DWORD chars = 0;
    if (!CryptBinaryToStringW(data, len, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &chars))
        return L"";
    std::wstring result(chars, L'\0');
    if (!CryptBinaryToStringW(data, len, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &result[0], &chars))
        return L"";
    while (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

// Извлекает иконку из .exe и возвращает data:image/bmp;base64,... URL с прозрачным фоном.
std::wstring ExtractIconDataUrl(const std::wstring& exePath, int size = 64) {
    HICON hIcon = nullptr;

    // Сначала пробуем иконку оболочки (читаем файл, чтобы получить уникальную иконку этого EXE).
    SHFILEINFOW shfi = {};
    if (SHGetFileInfoW(exePath.c_str(), 0, &shfi, sizeof(shfi),
            SHGFI_ICON | SHGFI_LARGEICON)) {
        hIcon = shfi.hIcon;
    }

    // Fallback: иконка из ресурса самого файла.
    if (!hIcon) {
        HICON hLarge = nullptr, hSmall = nullptr;
        if (ExtractIconExW(exePath.c_str(), 0, &hLarge, &hSmall, 1) > 0)
            hIcon = hLarge ? hLarge : hSmall;
        if (hSmall && hSmall != hIcon) DestroyIcon(hSmall);
    }
    if (!hIcon) return L"";

    HDC hdcScreen = GetDC(nullptr);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateDIBSection(hdcScreen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP hbmOld = (HBITMAP)SelectObject(hdcMem, hbm);

    // Прозрачный фон; DrawIconEx с DI_IMAGE сохранит альфа-канал иконки.
    std::memset(bits, 0x00, static_cast<size_t>(size) * size * 4);

    DrawIconEx(hdcMem, 0, 0, hIcon, size, size, 0, nullptr, DI_IMAGE);

    SelectObject(hdcMem, hbmOld);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
    DestroyIcon(hIcon);

    const uint32_t rowSize = static_cast<uint32_t>((size * 32 + 31) / 32) * 4;
    const uint32_t imageSize = rowSize * size;

    const uint32_t headerSize = 14 + sizeof(BITMAPV4HEADER);
    std::vector<uint8_t> bmp;
    bmp.reserve(headerSize + imageSize);

    bmp.push_back('B'); bmp.push_back('M');
    uint32_t bfSize = headerSize + imageSize;
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((bfSize >> (i * 8)) & 0xFF));
    for (int i = 0; i < 4; ++i) bmp.push_back(0);
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((headerSize >> (i * 8)) & 0xFF));

    uint32_t biSize = sizeof(BITMAPV4HEADER);
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((biSize >> (i * 8)) & 0xFF));
    int32_t biWidth = size;
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((biWidth >> (i * 8)) & 0xFF));
    int32_t biHeight = size;
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((biHeight >> (i * 8)) & 0xFF));
    bmp.push_back(1); bmp.push_back(0);
    bmp.push_back(32); bmp.push_back(0);
    uint32_t biCompression = BI_BITFIELDS;
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((biCompression >> (i * 8)) & 0xFF));
    uint32_t biSizeImage = imageSize;
    for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((biSizeImage >> (i * 8)) & 0xFF));
    for (int i = 0; i < 16; ++i) bmp.push_back(0);

    uint32_t masks[4] = { 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000 };
    for (uint32_t m : masks)
        for (int i = 0; i < 4; ++i) bmp.push_back(static_cast<uint8_t>((m >> (i * 8)) & 0xFF));

    for (size_t i = 0; i < sizeof(BITMAPV4HEADER) - 40 - 16; ++i) bmp.push_back(0);

    const uint8_t* src = static_cast<const uint8_t*>(bits);
    for (int y = 0; y < size; ++y)
        bmp.insert(bmp.end(), src + (size - 1 - y) * rowSize, src + (size - 1 - y) * rowSize + rowSize);

    DeleteObject(hbm);

    return L"data:image/bmp;base64," + Base64EncodeBytes(bmp.data(), static_cast<DWORD>(bmp.size()));
}

std::wstring ListRunningProcessesJson(bool includeSystem, const std::wstring& query) {
    struct Entry { std::wstring path, name, lowerName; };
    std::vector<Entry> entries;
    std::set<std::wstring> seen;
    wchar_t windowsDir[MAX_PATH] = {};
    GetWindowsDirectoryW(windowsDir, ARRAYSIZE(windowsDir));
    const std::wstring systemPrefix = Lower(std::wstring(windowsDir) + L"\\");
    const std::wstring corePrefix = Lower(g_root + L"\\");
    const std::wstring needle = Lower(query);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
            if (entry.th32ProcessID == 0 || entry.th32ProcessID == 4 ||
                entry.th32ProcessID == GetCurrentProcessId()) continue;
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) continue;
            wchar_t buffer[1024] = {};
            DWORD size = ARRAYSIZE(buffer);
            const BOOL got = QueryFullProcessImageNameW(process, 0, buffer, &size);
            CloseHandle(process);
            if (!got || size == 0) continue;
            const std::wstring path(buffer, size);
            const std::wstring lowerPath = Lower(path);
            if (!IsValidSplitPath(path)) continue;
            if (!includeSystem && lowerPath.compare(0, systemPrefix.size(), systemPrefix) == 0) continue;
            // Ядра NodeTun (xray, olcrtc) уже обходят туннель сами.
            if (lowerPath.compare(0, corePrefix.size(), corePrefix) == 0 &&
                (lowerPath.find(L"\\xray\\", corePrefix.size()) == corePrefix.size() ||
                 lowerPath.find(L"\\olcrtc\\", corePrefix.size()) == corePrefix.size())) continue;
            if (!seen.insert(lowerPath).second) continue;
            const std::wstring name = path.substr(path.find_last_of(L'\\') + 1);
            if (!needle.empty() && Lower(name).find(needle) == std::wstring::npos &&
                lowerPath.find(needle) == std::wstring::npos) continue;
            entries.push_back({ path, name, Lower(name) });
        }
        CloseHandle(snapshot);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.lowerName != b.lowerName ? a.lowerName < b.lowerName : a.path < b.path;
    });
    std::wostringstream json;
    json << L'[';
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i) json << L',';
        json << L"{\"pkg\":" << JsonQuote(entries[i].path) << L",\"label\":" << JsonQuote(entries[i].name) << L'}';
    }
    json << L']';
    return json.str();
}

// Диалог «Обзор»: возвращает JSON-массив выбранных путей к .exe.
std::wstring BrowseExecutablesJson() {
    std::vector<std::wstring> paths;
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM |
            FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
        const COMDLG_FILTERSPEC filters[] = { { L"Программы (*.exe)", L"*.exe" } };
        dialog->SetFileTypes(ARRAYSIZE(filters), filters);
        dialog->SetTitle(L"Выберите программы");
        if (SUCCEEDED(dialog->Show(g_window))) {
            IShellItemArray* items = nullptr;
            if (SUCCEEDED(dialog->GetResults(&items))) {
                DWORD count = 0;
                items->GetCount(&count);
                for (DWORD i = 0; i < count; ++i) {
                    IShellItem* item = nullptr;
                    if (FAILED(items->GetItemAt(i, &item))) continue;
                    PWSTR name = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name) {
                        if (IsValidSplitPath(name)) paths.emplace_back(name);
                        CoTaskMemFree(name);
                    }
                    item->Release();
                }
                items->Release();
            }
        }
        dialog->Release();
    }
    std::wostringstream json;
    json << L'[';
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (i) json << L',';
        json << JsonQuote(paths[i]);
    }
    json << L']';
    return json.str();
}

class HostObject final : public IDispatch {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDispatch) {
            *object = static_cast<IDispatch*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = InterlockedDecrement(&references_);
        if (count == 0) delete this;
        return count;
    }

    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (!count) return E_POINTER;
        *count = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR* names, UINT count,
        LCID, DISPID* ids) override {
        if (!names || !ids) return E_POINTER;
        static const struct { const wchar_t* name; DISPID id; } methods[] = {
            { L"getInitialState", 1 }, { L"importFromClipboard", 2 }, { L"readClipboardText", 3 },
            { L"saveProfile", 4 }, { L"selectProfile", 5 }, { L"requestConnect", 6 },
            { L"requestDisconnect", 7 }, { L"removeProfile", 8 }, { L"setThemeMode", 9 },
            { L"getSplitTunnelSettings", 10 }, { L"setSplitTunnelMode", 11 },
            { L"setSelectedPackages", 12 }, { L"listInstalledApps", 13 },
            { L"listInstalledAppsAsync", 14 }, { L"setJournalEnabled", 15 },
            { L"journalEnabled", 16 }, { L"coreVersion", 17 }, { L"olcrtcVersion", 18 },
            { L"appVersion", 19 }, { L"pingProfiles", 20 }, { L"cancelPing", 21 },
            { L"probeLatency", 22 }, { L"refreshSubscription", 23 },
            { L"removeSubscription", 24 }, { L"checkUpdate", 25 }, { L"startUpdate", 26 },
            { L"cancelUpdate", 27 }, { L"installUpdate", 28 },
            { L"setConnectionMode", 29 }, { L"browseExecutable", 30 },
            { L"setHwidEnabled", 31 }, { L"hwidEnabled", 32 }, { L"getHwid", 33 }, { L"getAppIcon", 34 },
            { L"setUserAgent", 35 }, { L"getUserAgent", 36 },
            { L"getDefaultUserAgent", 37 }, { L"resetUserAgent", 38 },
            { L"importFromText", 39 }
        };
        for (UINT i = 0; i < count; ++i) {
            ids[i] = DISPID_UNKNOWN;
            for (const auto& method : methods) {
                if (_wcsicmp(names[i], method.name) == 0) {
                    ids[i] = method.id;
                    break;
                }
            }
            if (ids[i] == DISPID_UNKNOWN) return DISP_E_UNKNOWNNAME;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD flags,
        DISPPARAMS* params, VARIANT* result, EXCEPINFO*, UINT*) override {
        if (!(flags & DISPATCH_METHOD)) return DISP_E_MEMBERNOTFOUND;
        if (result) VariantInit(result);
        switch (id) {
        case 1:
            SetReturnString(result, InitialStateJson());
            break;
        case 2:
            SetReturnString(result, ImportText(ReadClipboardText()));
            break;
        case 3:
            SetReturnString(result, ReadClipboardText());
            break;
        case 4: {
            const std::wstring idArg = GetArgumentString(params, 0);
            const std::wstring link = Trim(GetArgumentString(params, 1));
            const std::wstring name = Trim(GetArgumentString(params, 2));
            Vless vless;
            Olcrtc olcrtc;
            std::wstring error;
            bool isOlcrtc = false;
            if (!ParseProfile(link, vless, olcrtc, isOlcrtc, error)) {
                SetReturnString(result, ResultJson(false, error));
                break;
            }
            Profile* existing = idArg.empty() ? nullptr : FindProfile(idArg);
            if (existing) {
                existing->link = link;
                existing->name = name;
                if (existing->name.empty()) existing->name = ProfileName(link);
            } else {
                std::wstring newId;
                if (!AddProfile(link, name, L"manual", newId, error)) {
                    SetReturnString(result, ResultJson(false, error));
                    break;
                }
            }
            SaveStore();
            NotifyProfiles();
            SetReturnString(result, ResultJson(true, L"Профиль сохранён"));
            break;
        }
        case 5: {
            const std::wstring selected = GetArgumentString(params, 0);
            if (FindProfile(selected)) {
                g_selectedId = selected;
                SaveStore();
                NotifyProfiles();
            }
            break;
        }
        case 6: {
            const std::wstring profileId = GetArgumentString(params, 0);
            auto* copy = new std::wstring(profileId);
            if (!PostMessageW(g_window, WM_APP_CONNECT, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
            break;
        }
        case 7:
            PostMessageW(g_window, WM_APP_DISCONNECT, 0, 0);
            break;
        case 8: {
            const std::wstring removeId = GetArgumentString(params, 0);
            if (removeId == g_activeId) PostMessageW(g_window, WM_APP_DISCONNECT, 0, 0);
            g_profiles.erase(std::remove_if(g_profiles.begin(), g_profiles.end(),
                [&](const Profile& profile) { return profile.id == removeId; }), g_profiles.end());
            if (g_selectedId == removeId) g_selectedId.clear();
            SaveStore();
            NotifyProfiles();
            break;
        }
        case 9:
            g_theme = GetArgumentString(params, 0);
            if (g_theme != L"light" && g_theme != L"dark" && g_theme != L"system") g_theme = L"system";
            SaveStore();
            ApplyTitleBarTheme();
            ExecuteScript(L"window.onThemeMode&&window.onThemeMode(" + JsonQuote(g_theme) + L");");
            break;
        case 10: {
            std::wostringstream json;
            json << L"{\"mode\":" << JsonQuote(g_splitMode) << L",\"packages\":[";
            for (std::size_t i = 0; i < g_splitApps.size(); ++i) {
                if (i) json << L',';
                json << JsonQuote(g_splitApps[i]);
            }
            json << L"]}";
            SetReturnString(result, json.str());
            break;
        }
        case 11: {
            const std::wstring mode = GetArgumentString(params, 0);
            if (mode != L"all" && mode != L"allow" && mode != L"exclude") {
                SetReturnString(result, ResultJson(false, L"Неизвестный режим раздельного туннелирования"));
                break;
            }
            const std::wstring previousKey = SplitEffectiveKey();
            const std::wstring previousMode = g_splitMode;
            g_splitMode = mode;
            if (!SaveStore()) {
                g_splitMode = previousMode;
                SetReturnString(result, ResultJson(false, L"Не удалось сохранить режим"));
                break;
            }
            SetReturnString(result, ApplySplitChange(previousKey));
            break;
        }
        case 12: {
            std::vector<std::wstring> requested;
            if (!ParseJsonStringArray(GetArgumentString(params, 0), requested) || requested.size() > 500) {
                SetReturnString(result, ResultJson(false, L"Некорректный список программ"));
                break;
            }
            std::vector<std::wstring> apps;
            std::set<std::wstring> seen;
            std::wstring invalid;
            for (const auto& path : requested) {
                if (!IsValidSplitPath(path)) { invalid = path; break; }
                if (seen.insert(Lower(path)).second) apps.push_back(path);
            }
            if (!invalid.empty()) {
                SetReturnString(result, ResultJson(false, L"Некорректный путь к программе: " + invalid));
                break;
            }
            const std::wstring previousKey = SplitEffectiveKey();
            const std::vector<std::wstring> previousApps = g_splitApps;
            g_splitApps = apps;
            if (!SaveStore()) {
                g_splitApps = previousApps;
                SetReturnString(result, ResultJson(false, L"Не удалось сохранить список программ"));
                break;
            }
            SetReturnString(result, ApplySplitChange(previousKey));
            break;
        }
        case 13:
            SetReturnString(result, ListRunningProcessesJson(
                GetArgumentBool(params, 0), Trim(GetArgumentString(params, 1))));
            break;
        case 14: {
            std::wstring token = GetArgumentString(params, 0);
            if (token.empty() || !std::all_of(token.begin(), token.end(), iswdigit)) token = L"0";
            const std::wstring list = ListRunningProcessesJson(
                GetArgumentBool(params, 1), Trim(GetArgumentString(params, 2)));
            ExecuteScript(L"window.onSplitApps&&window.onSplitApps(" + token + L"," + list + L");");
            break;
        }
        case 15:
            g_journalEnabled = GetArgumentBool(params, 0);
            SaveStore();
            SetReturnString(result, L"{\"enabled\":" + JsonBool(g_journalEnabled.load()) + L"}");
            break;
        case 16:
            if (result) { result->vt = VT_BOOL; result->boolVal = g_journalEnabled.load() ? VARIANT_TRUE : VARIANT_FALSE; }
            break;
        case 31:
            g_hwidEnabled = GetArgumentBool(params, 0);
            SaveStore();
            SetReturnString(result, L"{\"enabled\":" + JsonBool(g_hwidEnabled.load()) + L"}");
            break;
        case 32:
            if (result) { result->vt = VT_BOOL; result->boolVal = g_hwidEnabled.load() ? VARIANT_TRUE : VARIANT_FALSE; }
            break;
        case 33:
            SetReturnString(result, g_hwid);
            break;
        case 34: {
            const std::wstring exePath = GetArgumentString(params, 0);
            SetReturnString(result, ExtractIconDataUrl(exePath));
            break;
        }
        case 35: {
            std::wstring userAgent = Trim(GetArgumentString(params, 0));
            if (userAgent.empty()) userAgent = kDefaultUserAgent;
            if (!IsValidUserAgent(userAgent)) {
                SetReturnString(result, ResultJson(false, L"Некорректный User-Agent"));
                break;
            }
            const std::wstring previous = CurrentUserAgent();
            AssignUserAgent(userAgent);
            if (!SaveStore()) {
                AssignUserAgent(previous);
                SetReturnString(result, ResultJson(false, L"Не удалось сохранить User-Agent"));
                break;
            }
            SetReturnString(result, L"{\"ok\":true,\"message\":" +
                JsonQuote(L"User-Agent сохранён") + L",\"userAgent\":" +
                JsonQuote(userAgent) + L'}');
            break;
        }
        case 36:
            SetReturnString(result, CurrentUserAgent());
            break;
        case 37:
            SetReturnString(result, kDefaultUserAgent);
            break;
        case 38: {
            const std::wstring previous = CurrentUserAgent();
            AssignUserAgent(kDefaultUserAgent);
            if (!SaveStore()) {
                AssignUserAgent(previous);
                SetReturnString(result, ResultJson(false, L"Не удалось сохранить User-Agent"));
                break;
            }
            SetReturnString(result, L"{\"ok\":true,\"message\":" +
                JsonQuote(L"User-Agent восстановлен по умолчанию") + L",\"userAgent\":" +
                JsonQuote(kDefaultUserAgent) + L'}');
            break;
        }
        case 39:
            SetReturnString(result, ImportText(GetArgumentString(params, 0), L"link"));
            break;
        case 17:
            SetReturnString(result, g_xrayVersion);
            break;
        case 18:
            SetReturnString(result, g_olcrtcVersion);
            break;
        case 19:
            SetReturnString(result, APP_VERSION);
            break;
        case 20:
            StartPingProfiles(GetArgumentString(params, 0));
            break;
        case 21:
            g_cancelPing = true;
            break;
        case 22:
            StartLatencyProbe();
            break;
        case 23:
            SetReturnString(result, RefreshSubscription(GetArgumentString(params, 0)));
            break;
        case 24:
            SetReturnString(result, RemoveSubscription(GetArgumentString(params, 0)));
            break;
        case 25:
            OnCheckUpdateRequested();
            break;
        case 26:
            OnStartUpdateRequested();
            break;
        case 27:
            OnCancelUpdateRequested();
            break;
        case 28:
            OnInstallUpdateRequested();
            break;
        case 29: {
            const std::wstring mode = GetArgumentString(params, 0);
            if (mode != L"vpn" && mode != L"socks5") {
                SetReturnString(result, ResultJson(false, L"Неизвестный режим подключения"));
                break;
            }
            if (mode == g_connectionMode) {
                SetReturnString(result, L"{\"ok\":true,\"reconnecting\":false}");
                break;
            }
            const std::wstring previousMode = g_connectionMode;
            const std::wstring activeId = g_activeId;
            const bool reconnecting = !activeId.empty() &&
                (g_vpnState == L"connected" || g_vpnState == L"connecting");
            g_connectionMode = mode;
            if (!SaveStore()) {
                g_connectionMode = previousMode;
                SetReturnString(result, ResultJson(false, L"Не удалось сохранить режим подключения"));
                break;
            }
            if (reconnecting) {
                auto* copy = new std::wstring(activeId);
                if (!PostMessageW(g_window, WM_APP_SET_MODE, 0, reinterpret_cast<LPARAM>(copy))) {
                    delete copy;
                    g_connectionMode = previousMode;
                    SaveStore();
                    SetReturnString(result, ResultJson(false, L"Не удалось перезапустить подключение"));
                    break;
                }
            }
            NotifyProfiles();
            SetReturnString(result, L"{\"ok\":true,\"reconnecting\":" + JsonBool(reconnecting) + L"}");
            break;
        }
        case 30:
            // Диалог открывается из оконной процедуры, чтобы не блокировать синхронный вызов JS.
            PostMessageW(g_window, WM_APP_BROWSE, 0, 0);
            break;
        default:
            return DISP_E_MEMBERNOTFOUND;
        }
        return S_OK;
    }

private:
    volatile LONG references_ = 1;
};

// ---------------------------------------------------------------------------
// Startup splash. The WebView2 environment, controller and code.html are all
// created asynchronously, so until the UI has loaded the native window paints
// a themed loading screen instead of an empty client area. The WebView2
// control stays hidden (and its default background matches the theme) until
// the page has finished loading and the saved theme has been applied.
// ---------------------------------------------------------------------------
bool g_uiShown = false;
bool g_splashFailed = false;
int g_splashStep = 0;
std::wstring g_splashStatus = L"Запуск WebView2\u2026";

bool IsDarkUi() {
    if (g_theme == L"dark") return true;
    if (g_theme == L"light") return false;
    DWORD value = 1;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return false;
    return value == 0;
}

void ApplyTitleBarTheme() {
    if (!g_window) return;
    const bool dark = IsDarkUi();
    const COLORREF caption = dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
    const COLORREF text = dark ? RGB(255, 255, 255) : RGB(32, 32, 32);
    const COLORREF border = caption;
    DwmSetWindowAttribute(g_window, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(g_window, DWMWA_TEXT_COLOR, &text, sizeof(text));
    DwmSetWindowAttribute(g_window, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

// Same values as --bg-mica / --text-* / --accent / --status-error in code.html.
COLORREF SplashBackground(bool dark) { return dark ? RGB(32, 32, 32) : RGB(243, 243, 243); }

void SetSplashStatus(const wchar_t* status) {
    g_splashStatus = status;
    if (g_window && !g_uiShown) InvalidateRect(g_window, nullptr, FALSE);
}

void SetSplashFailed(const wchar_t* status) {
    g_splashFailed = true;
    g_splashStatus = status;
    if (g_window && !g_uiShown) {
        KillTimer(g_window, SPLASH_TIMER);
        InvalidateRect(g_window, nullptr, FALSE);
        UpdateWindow(g_window);
    }
}

void ShowUi() {
    if (g_uiShown) return;
    g_uiShown = true;
    if (g_window) KillTimer(g_window, SPLASH_TIMER);
    if (g_controller) g_controller->put_IsVisible(TRUE);
    if (g_window) InvalidateRect(g_window, nullptr, TRUE);
}

COLORREF BlendColor(COLORREF from, COLORREF to, int percent) {
    auto mix = [percent](int a, int b) { return a + (b - a) * percent / 100; };
    return RGB(mix(GetRValue(from), GetRValue(to)), mix(GetGValue(from), GetGValue(to)),
        mix(GetBValue(from), GetBValue(to)));
}

void PaintSplash(HWND window, HDC target) {
    RECT client = {};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    const bool dark = IsDarkUi();
    const COLORREF background = SplashBackground(dark);
    const COLORREF textPrimary = dark ? RGB(255, 255, 255) : RGB(28, 28, 28);
    const COLORREF textSecondary = dark ? RGB(146, 146, 146) : RGB(135, 135, 135);
    const COLORREF accent = dark ? RGB(76, 194, 255) : RGB(0, 103, 192);
    const COLORREF errorColor = dark ? RGB(255, 153, 164) : RGB(196, 43, 28);

    const UINT dpi = GetDpiForWindow(window);
    auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi ? dpi : 96), 96); };

    // Draw off-screen and blit once, so the animation does not flicker.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);

    HBRUSH backgroundBrush = CreateSolidBrush(background);
    FillRect(dc, &client, backgroundBrush);
    DeleteObject(backgroundBrush);

    const int iconSize = scale(64);
    const int titleHeight = scale(40);
    const int statusHeight = scale(22);
    const int spinnerSize = scale(30);
    const int gapIcon = scale(14);
    const int gapStatus = scale(4);
    const int gapSpinner = scale(26);
    const int blockHeight = iconSize + gapIcon + titleHeight + gapStatus + statusHeight +
        (g_splashFailed ? 0 : gapSpinner + spinnerSize);
    int y = (height - blockHeight) * 45 / 100;
    if (y < 0) y = 0;

    static HICON icon = nullptr;
    static int loadedIconSize = 0;
    if (!icon || loadedIconSize != iconSize) {
        if (icon) DestroyIcon(icon);
        icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
            MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, iconSize, iconSize, LR_DEFAULTCOLOR));
        loadedIconSize = iconSize;
    }
    if (icon) DrawIconEx(dc, (width - iconSize) / 2, y, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
    y += iconSize + gapIcon;

    SetBkMode(dc, TRANSPARENT);
    const UINT flags = DT_CENTER | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER;

    HFONT titleFont = CreateFontW(-scale(26), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, titleFont);
    SetTextColor(dc, textPrimary);
    RECT titleRect = { 0, y, width, y + titleHeight };
    DrawTextW(dc, L"NodeTun", -1, &titleRect, flags);
    y += titleHeight + gapStatus;

    HFONT statusFont = CreateFontW(-scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    SelectObject(dc, statusFont);
    SetTextColor(dc, g_splashFailed ? errorColor : textSecondary);
    RECT statusRect = { scale(24), y, width - scale(24), y + statusHeight };
    DrawTextW(dc, g_splashStatus.c_str(), -1, &statusRect, flags | DT_END_ELLIPSIS);
    y += statusHeight + gapSpinner;

    if (!g_splashFailed) {
        // Ring of dots; the "head" dot is fully accented and the tail fades into the background.
        // GDI shapes are not anti-aliased, so the ring is drawn 4x larger off-screen and then
        // shrunk with HALFTONE filtering, which gives smooth round dots.
        const int dots = 8;
        const int oversample = 4;
        const double pi = 3.14159265358979323846;
        const int side = spinnerSize;
        const int bigSide = side * oversample;
        HDC bigDc = CreateCompatibleDC(target);
        HBITMAP bigBitmap = CreateCompatibleBitmap(target, bigSide, bigSide);
        HGDIOBJ oldBigBitmap = SelectObject(bigDc, bigBitmap);
        RECT bigRect = { 0, 0, bigSide, bigSide };
        HBRUSH bigBackground = CreateSolidBrush(background);
        FillRect(bigDc, &bigRect, bigBackground);
        DeleteObject(bigBackground);

        const double center = bigSide / 2.0;
        const double ringRadius = (side / 2.0 - scale(3)) * oversample;
        const double dotRadius = scale(3) * oversample;
        HGDIOBJ oldPen = SelectObject(bigDc, GetStockObject(NULL_PEN));
        for (int i = 0; i < dots; ++i) {
            const int age = ((g_splashStep - i) % dots + dots) % dots; // 0 = head
            HBRUSH brush = CreateSolidBrush(BlendColor(background, accent, 100 - age * 80 / (dots - 1)));
            HGDIOBJ oldBrush = SelectObject(bigDc, brush);
            const double angle = 2.0 * pi * i / dots - pi / 2.0;
            const double cx = center + ringRadius * cos(angle);
            const double cy = center + ringRadius * sin(angle);
            Ellipse(bigDc, static_cast<int>(cx - dotRadius + 0.5), static_cast<int>(cy - dotRadius + 0.5),
                static_cast<int>(cx + dotRadius + 0.5) + 1, static_cast<int>(cy + dotRadius + 0.5) + 1);
            SelectObject(bigDc, oldBrush);
            DeleteObject(brush);
        }
        SelectObject(bigDc, oldPen);

        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, (width - side) / 2, y, side, side, bigDc, 0, 0, bigSide, bigSide, SRCCOPY);

        SelectObject(bigDc, oldBigBitmap);
        DeleteObject(bigBitmap);
        DeleteDC(bigDc);
    }

    SelectObject(dc, oldFont);
    DeleteObject(titleFont);
    DeleteObject(statusFont);

    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

HRESULT ReportWebViewError(HWND window, HRESULT result, const wchar_t* message) {
    SetSplashFailed(L"Не удалось загрузить интерфейс");
    std::wostringstream text;
    text << message << L"\n\nHRESULT: 0x" << std::hex
        << static_cast<unsigned long>(result);
    MessageBoxW(window, text.str().c_str(), L"NodeTun", MB_ICONERROR | MB_OK);
    return result;
}

HRESULT NavigateToUi() {
    if (!g_webView) return E_UNEXPECTED;
    ComPtr<ICoreWebView2_3> webView3;
    HRESULT result = g_webView.As(&webView3);
    if (FAILED(result)) return result;
    result = webView3->SetVirtualHostNameToFolderMapping(L"nodeway.local", g_root.c_str(),
        COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
    if (FAILED(result)) return result;
    return g_webView->Navigate(L"https://nodeway.local/code.html");
}

HRESULT InitializeWebView(HWND window) {
    const std::wstring dataPath = g_dataDir + L"\\WebView2";
    const std::wstring fixedRuntimePath = g_root + L"\\runtimes\\win-x64\\webview2";
    const std::wstring fixedRuntimeExe = fixedRuntimePath + L"\\msedgewebview2.exe";
    const wchar_t* browserExecutableFolder =
        GetFileAttributesW(fixedRuntimeExe.c_str()) != INVALID_FILE_ATTRIBUTES
            ? fixedRuntimePath.c_str() : nullptr;
    return CreateCoreWebView2EnvironmentWithOptions(browserExecutableFolder, dataPath.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [window](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                if (FAILED(result) || !environment) {
                    return ReportWebViewError(window, FAILED(result) ? result : E_FAIL,
                        L"Не удалось создать среду WebView2.");
                }
                return environment->CreateCoreWebView2Controller(window,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [window](HRESULT controllerResult, ICoreWebView2Controller* controller) -> HRESULT {
                            if (FAILED(controllerResult) || !controller) {
                                return ReportWebViewError(window,
                                    FAILED(controllerResult) ? controllerResult : E_FAIL,
                                    L"Не удалось создать окно WebView2.");
                            }
                            g_controller = controller;
                            HRESULT result = S_OK;
                            // Keep the control hidden until code.html has loaded, so the
                            // splash stays visible; match its background to the theme in
                            // case a frame is shown before the page paints.
                            g_controller->put_IsVisible(FALSE);
                            ComPtr<ICoreWebView2Controller2> controller2;
                            if (SUCCEEDED(g_controller.As(&controller2))) {
                                const bool dark = IsDarkUi();
                                const COLORREF bg = SplashBackground(dark);
                                COREWEBVIEW2_COLOR color = { 255, GetRValue(bg), GetGValue(bg), GetBValue(bg) };
                                controller2->put_DefaultBackgroundColor(color);
                            }
                            SetSplashStatus(L"Загрузка интерфейса\u2026");
                            ComPtr<ICoreWebView2Controller3> controller3;
                            if (SUCCEEDED(g_controller.As(&controller3))) {
                                result = controller3->put_ShouldDetectMonitorScaleChanges(TRUE);
                                if (FAILED(result))
                                    return ReportWebViewError(window, result,
                                        L"Не удалось включить масштабирование WebView2 для DPI монитора.");
                            }
                            result = g_controller->get_CoreWebView2(&g_webView);
                            if (FAILED(result) || !g_webView)
                                return ReportWebViewError(window, FAILED(result) ? result : E_FAIL,
                                    L"Не удалось получить интерфейс WebView2.");
                            RECT bounds = {};
                            GetClientRect(window, &bounds);
                            result = g_controller->put_Bounds(bounds);
                            if (FAILED(result))
                                return ReportWebViewError(window, result, L"Не удалось задать размер WebView2.");

                            ComPtr<IDispatch> host;
                            host.Attach(new HostObject());
                            VARIANT object;
                            VariantInit(&object);
                            object.vt = VT_DISPATCH;
                            object.pdispVal = host.Get();
                            object.pdispVal->AddRef();
                            result = g_webView->AddHostObjectToScript(L"NodewayVpn", &object);
                            VariantClear(&object);
                            if (FAILED(result))
                                return ReportWebViewError(window, result, L"Не удалось установить JS-мост.");

                            ComPtr<ICoreWebView2NavigationStartingEventHandler> navigationHandler =
                                Callback<ICoreWebView2NavigationStartingEventHandler>(
                                    [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                                        LPWSTR uri = nullptr;
                                        HRESULT result = args->get_Uri(&uri);
                                        if (FAILED(result)) return result;
                                        const wchar_t localPrefix[] = L"https://nodeway.local/";
                                        const bool localPage = uri &&
                                            _wcsnicmp(uri, localPrefix, ARRAYSIZE(localPrefix) - 1) == 0;
                                        CoTaskMemFree(uri);
                                        if (!localPage) return args->put_Cancel(TRUE);
                                        return S_OK;
                                    }).Get();
                            EventRegistrationToken startingToken = {};
                            result = g_webView->add_NavigationStarting(navigationHandler.Get(), &startingToken);
                            if (FAILED(result))
                                return ReportWebViewError(window, result, L"Не удалось настроить защиту навигации.");
                            EventRegistrationToken frameStartingToken = {};
                            result = g_webView->add_FrameNavigationStarting(navigationHandler.Get(), &frameStartingToken);
                            if (FAILED(result))
                                return ReportWebViewError(window, result, L"Не удалось настроить защиту фреймов.");
                            EventRegistrationToken navigationToken = {};
                            result = g_webView->add_NavigationCompleted(
                                Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                    [](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                                        BOOL success = TRUE;
                                        if (args) args->get_IsSuccess(&success);
                                        if (g_theme != L"system")
                                            ExecuteScript(L"window.setUiMode&&window.setUiMode(" + JsonQuote(g_theme) + L");");
                                        ExecuteScript(L"window.onThemeMode&&window.onThemeMode(" + JsonQuote(g_theme) + L");");
                                        ApplyTitleBarTheme();
                                        if (g_uiShown) return S_OK;
                                        if (!success) {
                                            ShowUi(); // let the user see the browser error page
                                            return S_OK;
                                        }
                                        // Scripts run in order, so the splash is removed only after
                                        // the saved theme is applied and the page never flashes the
                                        // wrong colours.
                                        const HRESULT revealResult = g_webView->ExecuteScript(L"0",
                                            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                                                [](HRESULT, LPCWSTR) -> HRESULT {
                                                    ShowUi();
                                                    return S_OK;
                                                }).Get());
                                        if (FAILED(revealResult)) ShowUi();
                                        return S_OK;
                                    }).Get(), &navigationToken);
                            if (FAILED(result))
                                return ReportWebViewError(window, result, L"Не удалось отслеживать загрузку интерфейса.");
                            return g_webView->AddScriptToExecuteOnDocumentCreated(
                                L"window.NodewayVpn=window.chrome.webview.hostObjects.sync.NodewayVpn;",
                                Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                                    [](HRESULT scriptResult, LPCWSTR) -> HRESULT {
                                        if (FAILED(scriptResult)) {
                                            return ReportWebViewError(g_window, scriptResult,
                                                L"Не удалось установить JS-мост приложения.");
                                        }
                                         g_hostReady = true;
                                         StartUpdateCheckOnStartup();
                                         const HRESULT navigationResult = NavigateToUi();
                                        if (FAILED(navigationResult)) {
                                            return ReportWebViewError(g_window, navigationResult,
                                                L"Не удалось открыть локальный интерфейс NodeTun.");
                                        }
                                        return navigationResult;
                                    }).Get());
                        }).Get());
            }).Get());
}

void UpdateWebViewBounds() {
    if (!g_controller) return;
    RECT bounds = {};
    GetClientRect(g_window, &bounds);
    g_controller->put_Bounds(bounds);
}

void OnTimer() {
    if (g_connectStage == 1) {
        if (!g_olcrtcProcess || WaitForSingleObject(g_olcrtcProcess, 0) != WAIT_TIMEOUT) {
            StopTunnel();
            NotifyError(L"Процесс " + g_externalCoreName + L" завершился до запуска SOCKS5. Проверьте журнал приложения.");
            return;
        }
        if (IsSocksReady()) {
            KillTimer(g_window, CONNECT_TIMER);
            std::wstring error;
            StartXray(g_activeId, error);
            return;
        }
        if (GetTickCount64() >= g_connectDeadline) {
            StopTunnel();
            NotifyError(g_externalCoreName + L" не поднял локальный SOCKS5 за 90 секунд");
            return;
        }
        SetTimer(g_window, CONNECT_TIMER, 400, nullptr);
        return;
    }
    if (g_connectStage != 2) return;
    KillTimer(g_window, CONNECT_TIMER);
    if (!g_xrayProcess || WaitForSingleObject(g_xrayProcess, 0) != WAIT_TIMEOUT) {
        StopTunnel();
        NotifyError(L"Ядро Xray завершилось при запуске. Подробности доступны в журнале приложения.");
        return;
    }
    if (g_connectionMode == L"socks5" && !IsSocksReady(10809)) {
        if (GetTickCount64() >= g_connectDeadline) {
            StopTunnel();
            NotifyError(L"Xray не запустил локальный SOCKS5-сервер за 30 секунд");
            return;
        }
        SetTimer(g_window, CONNECT_TIMER, 400, nullptr);
        return;
    }
    g_connectedAt = UnixTimeMs();
    NotifyState(L"connected", g_connectionMode == L"socks5"
        ? L"SOCKS5-сервер запущен" : L"VPN-туннель запущен");
    
    SetTimer(g_window, LATENCY_TIMER, 60000, nullptr);
    ResetTrafficStats();
    SetTimer(g_window, TRAFFIC_TIMER, 1500, nullptr);
    g_connectStage = 0;
    NotifyProfiles();
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            KillTimer(window, RESUME_TIMER);
            ++g_resumeGeneration;
            g_resumeCheckInFlight = false;
            g_resumeProfileId = g_vpnState == L"connected" ? g_activeId : L"";
            return TRUE;
        }
        if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
            if (!g_resumeProfileId.empty()) {
                KillTimer(window, RESUME_TIMER);
                if (!SetTimer(window, RESUME_TIMER, 5000, nullptr)) {
                    QueueLog(L"app", L"Не удалось отложить проверку соединения после пробуждения");
                    StartResumeCheck();
                }
            }
            return TRUE;
        }
        break;
    case WM_SETTINGCHANGE:
        if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0)
            ApplyTitleBarTheme();
        break;
    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(window, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            UpdateWebViewBounds();
        }
        return 0;
    }
    case WM_SIZE:
        UpdateWebViewBounds();
        if (!g_uiShown) InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1; // the splash / WebView2 paint the whole client area
    case WM_PAINT:
        if (!g_uiShown) {
            PAINTSTRUCT paint = {};
            HDC dc = BeginPaint(window, &paint);
            PaintSplash(window, dc);
            EndPaint(window, &paint);
            return 0;
        }
        break;
    case WM_APP_CONNECT: {
        std::unique_ptr<std::wstring> id(reinterpret_cast<std::wstring*>(lParam));
        // Rapid profile changes should start only the latest queued target.
        MSG pending = {};
        while (PeekMessageW(&pending, window, WM_APP_CONNECT, WM_APP_CONNECT, PM_REMOVE)) {
            std::unique_ptr<std::wstring> newerId(
                reinterpret_cast<std::wstring*>(pending.lParam));
            if (newerId) id = std::move(newerId);
        }
        if (id) OnConnect(*id);
        return 0;
    }
    case WM_APP_SET_MODE: {
        std::unique_ptr<std::wstring> id(reinterpret_cast<std::wstring*>(lParam));
        if (id) OnConnect(*id);
        return 0;
    }
    case WM_APP_DISCONNECT:
        OnDisconnect();
        return 0;
    case WM_APP_BROWSE:
        ExecuteScript(L"window.onSplitBrowse&&window.onSplitBrowse(" + BrowseExecutablesJson() + L");");
        return 0;
    case WM_APP_LOG:
        AppendQueuedLogs();
        return 0;
    case WM_APP_SUBSCRIPTION:
        HandleSubscriptionResults();
        return 0;
    case WM_APP_PING:
        HandlePingEvents();
        return 0;
    case WM_APP_LATENCY:
        HandleLatencyResults();
        return 0;
    case WM_APP_CONNECT_RESULT:
        HandleConnectResults();
        return 0;
    case WM_APP_RESUME_RESULT:
        HandleResumeResults();
        return 0;
    case WM_APP_TRAFFIC:
        HandleTrafficResults();
        return 0;
    case WM_TIMER:
        if (wParam == CONNECT_TIMER) OnTimer();
        else if (wParam == SUBSCRIPTION_TIMER) OnSubscriptionTimer();
        else if (wParam == LATENCY_TIMER) StartLatencyProbe();
        else if (wParam == TRAFFIC_TIMER) RequestTrafficQuery();
        else if (wParam == RESUME_TIMER) {
            KillTimer(window, RESUME_TIMER);
            StartResumeCheck();
        }
        else if (wParam == SPLASH_TIMER) {
            if (g_uiShown || g_splashFailed) KillTimer(window, SPLASH_TIMER);
            else {
                g_splashStep = (g_splashStep + 1) % 8;
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_APP_UPDATE_AVAILABLE:
        NotifyUpdateAvailable(g_updateVersion, g_updateFileName, g_updateFileSize);
        return 0;
    case WM_APP_UPDATE_DOWNLOADING:
        NotifyUpdateDownloading(wParam == TRUE);
        return 0;
    case WM_APP_UPDATE_PROGRESS:
        NotifyUpdateProgress(static_cast<int>(wParam));
        return 0;
    case WM_APP_UPDATE_DOWNLOADED:
        NotifyUpdateDownloaded();
        return 0;
    case WM_APP_UPDATE_NOT_AVAILABLE:
        NotifyUpdateNotAvailable();
        return 0;
    case WM_APP_UPDATE_ERROR:
        NotifyUpdateError(g_updateError);
        return 0;
    case WM_COPYDATA: {
        const COPYDATASTRUCT* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (cds && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
            std::size_t chars = cds->cbData / sizeof(wchar_t);
            const wchar_t* data = static_cast<const wchar_t*>(cds->lpData);
            std::wstring url(data, chars);
            while (!url.empty() && url.back() == L'\0') url.pop_back();
            HandleImportUrl(url);
        }
        return TRUE;
    }
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        g_shuttingDown = true;
        g_cancelPing = true;
        KillTimer(window, RESUME_TIMER);
        ++g_resumeGeneration;
        StopTunnel();
        JoinManagedWorkers();
        if (g_childJob) {
            CloseHandle(g_childJob);
            g_childJob = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

static std::wstring GetHardwareId() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography",
            0, KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        wchar_t buffer[256] = {};
        DWORD size = sizeof(buffer);
        DWORD type = 0;
        if (RegQueryValueExW(key, L"MachineGuid", nullptr, &type,
                reinterpret_cast<LPBYTE>(buffer), &size) == ERROR_SUCCESS &&
            type == REG_SZ && buffer[0]) {
            RegCloseKey(key);
            return std::wstring(buffer);
        }
        RegCloseKey(key);
    }
    wchar_t name[256] = {};
    DWORD length = ARRAYSIZE(name);
    if (GetComputerNameW(name, &length) && length) return std::wstring(name, length);
    return L"unknown";
}

int RunApplication(HINSTANCE instance) {
    g_shuttingDown = false;
    EnsureDirectories();
    LoadStore();
    RegisterProtocolHandler();
    if (!g_initialImportUrl.empty()) {
        HandleImportUrl(g_initialImportUrl);
        g_initialImportUrl.clear();
    }
    if (!g_updateVersion.empty() && !IsNewerVersion(g_updateVersion, APP_VERSION)) {
        g_updateVersion.clear();
        g_updateFileName.clear();
        g_updateDownloadUrl.clear();
        g_updateFileSize = 0;
        g_updateLocalFile.clear();
    }
    g_hwid = GetHardwareId();
    if (!GetConsoleWindow() && AllocConsole()) {
        g_allocatedConsole = true;
        ShowWindow(GetConsoleWindow(), SW_HIDE);
    }
    SetConsoleCtrlHandler(nullptr, TRUE);
    std::wstring workerError;
    StartManagedWorker([]() {
        g_xrayVersion = CaptureCommand(g_root + L"\\xray\\xray.exe", L"version",
            nullptr, 5000);
        g_olcrtcVersion = CaptureCommand(g_root + L"\\olcrtc\\olcrtc.exe", L"--version",
            nullptr, 5000);
    }, workerError);
    const wchar_t className[] = L"NodewayVpnWindow";
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = className;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // Themed class brush: no white flash before the first splash paint.
    wc.hbrBackground = CreateSolidBrush(SplashBackground(IsDarkUi()));
    if (!RegisterClassExW(&wc)) return 1;
    const UINT systemDpi = GetDpiForSystem();
    const int initialDpi = static_cast<int>(systemDpi ? systemDpi : 96);
    g_window = CreateWindowExW(0, className, L"NodeTun",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        MulDiv(1120, initialDpi, 96), MulDiv(760, initialDpi, 96),
        nullptr, nullptr, instance, nullptr);
    if (!g_window) return 1;
    ApplyTitleBarTheme();
    ChangeWindowMessageFilterEx(g_window, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    SetTimer(g_window, SUBSCRIPTION_TIMER, 60000, nullptr);
    OnSubscriptionTimer();
    SetTimer(g_window, SPLASH_TIMER, 90, nullptr);
    ShowWindow(g_window, SW_SHOW);
    UpdateWindow(g_window);
    const HRESULT webViewResult = InitializeWebView(g_window);
    if (FAILED(webViewResult)) {
        SetSplashFailed(L"Не удалось запустить WebView2");
        MessageBoxW(g_window,
            L"Не удалось запустить WebView2. Установите Microsoft Edge WebView2 Runtime.",
            L"NodeTun", MB_ICONERROR | MB_OK);
        DestroyWindow(g_window);
    }
    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (g_allocatedConsole) FreeConsole();
    return static_cast<int>(message.wParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring importUrl;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (argv[i] && _wcsnicmp(argv[i], L"nodeway://", 10) == 0) {
                importUrl = argv[i];
                break;
            }
        }
        LocalFree(argv);
    }
    (void)commandLine;
    g_singleInstanceMutex = CreateMutexW(nullptr, TRUE,
        L"Local\\NodeTun-SingleInstance-Mutex");
    if (!g_singleInstanceMutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = nullptr;
        for (int i = 0; i < 50 && !existing; ++i) {
            existing = FindWindowW(L"NodewayVpnWindow", nullptr);
            if (!existing) Sleep(100);
        }
        if (existing) {
            if (!importUrl.empty()) {
                COPYDATASTRUCT cds = {};
                cds.dwData = 1;
                cds.cbData = static_cast<DWORD>((importUrl.size() + 1) * sizeof(wchar_t));
                cds.lpData = const_cast<wchar_t*>(importUrl.c_str());
                SendMessageW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds));
            }
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(g_singleInstanceMutex);
        g_singleInstanceMutex = nullptr;
        return 0;
    }
    g_initialImportUrl = importUrl;
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        if (g_singleInstanceMutex) {
            CloseHandle(g_singleInstanceMutex);
            g_singleInstanceMutex = nullptr;
        }
        return 1;
    }
    const int result = RunApplication(instance);
    if (SUCCEEDED(comResult)) CoUninitialize();
    if (g_singleInstanceMutex) {
        CloseHandle(g_singleInstanceMutex);
        g_singleInstanceMutex = nullptr;
    }
    return result;
}
