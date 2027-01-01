// The in-app update on PC (1.2): pc_update.h says what it does. The same file in the PC programs of MHGU, MHXX, MH4U
// and MH3U. Windows only: WinHTTP (the download, redirects by hand), BCrypt (SHA-256), unzip.c (the zip).

#include "pc_update.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#include "unzip.h"

#include <windows.h>  // (last: its macros)
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#if defined(PC_OFFICIAL_BUILD) && defined(PC_UPDATER_TEST)
#error "the updater's test build is never a release build"
#endif

namespace fs = std::filesystem;

namespace {

PcUpdateConfig g_cfg;
std::mutex g_lock;  // (g_state: the worker's thread and the screens')
PcUpdate g_state;
std::atomic<bool> g_cancel{false}, g_busy{false};
constexpr uint64_t kMaxZip = 1ull << 30, kMaxJson = 1u << 20, kMaxSha = 4u << 10, kMaxUnpacked = 2ull << 30;
constexpr int kMaxHops = 5;

void Log(const std::string& line) { std::fprintf(stderr, "[update] %s\n", line.c_str()); }

std::wstring W(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string U8(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
fs::path P(const std::string& utf8) { return fs::path(W(utf8)); }

void Set(const std::function<void(PcUpdate&)>& f) {
    std::lock_guard<std::mutex> hold(g_lock);
    f(g_state);
}
// (the reason as the screens show it: a sentence, its first letter a capital)
std::string Sentence(std::string s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 'a' + 'A');
    return s;
}
void Fail(const std::string& en, const std::string& es) {
    Log("failed: " + en);
    Set([&](PcUpdate& s) { s.stage = PcUpdate::Failed, s.error_en = Sentence(en), s.error_es = Sentence(es); });
}

std::string Folder() { return g_cfg.home + "/update"; }

// ---- versions
bool Parts(std::string v, std::vector<int>* out) {
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(v.begin());
    if (v.empty() || v.size() > 24) return false;
    std::stringstream ss(v);
    for (std::string part; std::getline(ss, part, '.');) {
        if (part.empty() || part.size() > 4 || part.find_first_not_of("0123456789") != std::string::npos) return false;
        out->push_back(std::atoi(part.c_str()));
    }
    return !out->empty() && out->size() <= 5 && v.back() != '.';
}
std::string Plain(const std::string& tag) { return !tag.empty() && (tag[0] == 'v' || tag[0] == 'V') ? tag.substr(1) : tag; }
std::string ZipName(const std::string& version) { return g_cfg.name + "-PC-" + version + ".zip"; }

// ---- the addresses, built here (never one from the release's text)
#ifdef PC_UPDATER_TEST
const std::wstring kApiBase = L"http://127.0.0.1:8765/repos/khorne-hub/";
const std::wstring kDownloadBase = L"http://127.0.0.1:8765/khorne-hub/";
#else
const std::wstring kApiBase = L"https://api.github.com/repos/khorne-hub/";
const std::wstring kDownloadBase = L"https://github.com/khorne-hub/";
#endif
std::wstring ApiUrl() { return kApiBase + W(g_cfg.repo) + L"/releases/latest"; }
std::wstring FileUrl(const std::string& tag, const std::string& file) {
    return kDownloadBase + W(g_cfg.repo) + L"/releases/download/" + W(tag) + L"/" + W(file);
}

struct Url {
    bool https = false;
    std::wstring host, path;
    INTERNET_PORT port = 0;
};
bool Crack(const std::wstring& text, Url* u) {
    URL_COMPONENTS c{};
    c.dwStructSize = sizeof c;
    c.dwSchemeLength = c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = static_cast<DWORD>(-1);
    c.dwUserNameLength = c.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(text.c_str(), static_cast<DWORD>(text.size()), 0, &c)) return false;
    if (c.dwUserNameLength > 0 || c.dwPasswordLength > 0) return false;
    if (c.nScheme != INTERNET_SCHEME_HTTPS && c.nScheme != INTERNET_SCHEME_HTTP) return false;
    u->https = c.nScheme == INTERNET_SCHEME_HTTPS;
    u->host.assign(c.lpszHostName, c.dwHostNameLength);
    for (auto& ch : u->host) ch = static_cast<wchar_t>(towlower(ch));
    u->port = c.nPort;
    u->path.assign(c.lpszUrlPath, c.dwUrlPathLength);
    if (c.dwExtraInfoLength > 0) u->path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    if (u->path.empty()) u->path = L"/";
    return true;
}
// Where a request may go: the API only to api.github.com; a download's first address to github.com, its redirects to
// GitHub's download hosts; HTTPS on 443 (a test build: only its own server, http://127.0.0.1:8765)
bool Allowed(const Url& u, bool api, bool first) {
#ifdef PC_UPDATER_TEST
    (void)api, (void)first;
    return !u.https && u.host == L"127.0.0.1" && u.port == 8765;
#else
    if (!u.https || u.port != INTERNET_DEFAULT_HTTPS_PORT) return false;
    if (api) return u.host == L"api.github.com";
    if (first) return u.host == L"github.com";
    for (const wchar_t* h : {L"github.com", L"objects.githubusercontent.com", L"release-assets.githubusercontent.com",
                             L"github-releases.githubusercontent.com"})
        if (u.host == h) return true;
    return false;
#endif
}

struct Error {
    std::string code, en, es;
};

// One GET (its redirects followed by hand, each Allowed), its body handed to `sink` as it comes; at most `max` bytes.
// progress(done, total): as it goes. false: `err` says why (code "cancel" when g_cancel stopped it)
bool Get(const std::wstring& address, bool api, uint64_t max, const std::function<void(const char*, size_t)>& sink,
         const std::function<void(uint64_t, uint64_t)>& progress, Error* err) {
    const std::wstring agent = W(g_cfg.repo);
    HINTERNET ses = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) ses = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) {
        *err = {"net", "no internet access (" + std::to_string(GetLastError()) + ")", "sin acceso a internet (" + std::to_string(GetLastError()) + ")"};
        return false;
    }
    WinHttpSetTimeouts(ses, 10000, 15000, 30000, 30000);
    std::wstring url = address;
    bool ok = false;
    for (int hop = 0; hop <= kMaxHops; ++hop) {
        Url u;
        if (!Crack(url, &u) || !Allowed(u, api, hop == 0)) {
            const std::string where = U8(u.host.empty() ? url : (u.https ? L"https://" : L"http://") + u.host);
            *err = {"redirect", "the address isn't GitHub's (" + where + ")", "la dirección no es de GitHub (" + where + ")"};
            Log("refused: " + U8(url));
            break;
        }
        HINTERNET con = WinHttpConnect(ses, u.host.c_str(), u.port, 0);
        HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", u.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, u.https ? WINHTTP_FLAG_SECURE : 0)
                            : nullptr;
        DWORD off = WINHTTP_DISABLE_REDIRECTS;
        if (req) WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
        const wchar_t* headers = api ? L"Accept: application/vnd.github+json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS;
        DWORD status = 0, size = sizeof status;
        const bool sent = req && WinHttpSendRequest(req, headers, api ? static_cast<DWORD>(-1L) : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                          WinHttpReceiveResponse(req, nullptr) &&
                          WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                              WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        const auto close = [&] {
            if (req) WinHttpCloseHandle(req);
            if (con) WinHttpCloseHandle(con);
        };
        if (!sent) {
            const DWORD e = GetLastError();
            close();
            *err = {"net", "no answer (" + std::to_string(e) + ")", "no hubo respuesta (" + std::to_string(e) + ")"};
            break;
        }
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            wchar_t loc[4096];
            DWORD n = sizeof loc;
            const bool has = WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &n, WINHTTP_NO_HEADER_INDEX);
            close();
            if (!has) {
                *err = {"net", "a redirect without an address", "una redirección sin dirección"};
                break;
            }
            url = loc;
            if (!url.empty() && url[0] == L'/')  // (one on the same host)
                url = std::wstring(u.https ? L"https://" : L"http://") + u.host + L":" + std::to_wstring(u.port) + url;
            continue;
        }
        if (status != 200) {
            close();
            *err = {"http", status == 404 ? "the release has no such file (404)" : "GitHub answered " + std::to_string(status),
                    status == 404 ? "la versión no tiene ese archivo (404)" : "GitHub respondió " + std::to_string(status)};
            break;
        }
        wchar_t len[32];
        DWORD ln = sizeof len;
        uint64_t total = 0;
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &ln, WINHTTP_NO_HEADER_INDEX))
            total = std::wcstoull(len, nullptr, 10);
        if (total > max) {
            close();
            *err = {"size", "the file is too big (" + std::to_string(total) + " bytes)", "el archivo es demasiado grande (" + std::to_string(total) + " bytes)"};
            break;
        }
        uint64_t done = 0;
        std::vector<char> buf(64 << 10);
        ok = true;
        for (;;) {
            if (g_cancel.load()) {
                ok = false, *err = {"cancel", "cancelled", "cancelado"};
                break;
            }
            DWORD got = 0;
            if (!WinHttpReadData(req, buf.data(), static_cast<DWORD>(buf.size()), &got)) {
                ok = false, *err = {"net", "the download stopped (" + std::to_string(GetLastError()) + ")", "la descarga se cortó (" + std::to_string(GetLastError()) + ")"};
                break;
            }
            if (got == 0) break;
            done += got;
            if (done > max) {
                ok = false, *err = {"size", "the file is too big", "el archivo es demasiado grande"};
                break;
            }
            sink(buf.data(), got);
            if (progress) progress(done, total);
        }
        if (ok && total > 0 && done != total) ok = false, *err = {"net", "the download stopped before its end", "la descarga se cortó antes de terminar"};
        close();
        break;
    }
    WinHttpCloseHandle(ses);
    return ok;
}

// ---- GitHub's answer: a small JSON reader (objects, arrays, strings, numbers, true, false, null)
struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    std::string text;  // String's (UTF-8); Number's digits
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> fields;
    const Json* get(const char* key) const {
        for (const auto& [k, v] : fields)
            if (k == key) return &v;
        return nullptr;
    }
    std::string str(const char* key) const {
        const Json* v = get(key);
        return v && v->type == String ? v->text : std::string();
    }
};
struct JsonReader {
    const char *p, *end;
    int depth = 0;
    void space() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    static void Put(std::string* s, unsigned c) {
        if (c < 0x80) s->push_back(static_cast<char>(c));
        else if (c < 0x800) s->push_back(static_cast<char>(0xc0 | c >> 6)), s->push_back(static_cast<char>(0x80 | (c & 63)));
        else if (c < 0x10000) {
            s->push_back(static_cast<char>(0xe0 | c >> 12)), s->push_back(static_cast<char>(0x80 | (c >> 6 & 63)));
            s->push_back(static_cast<char>(0x80 | (c & 63)));
        } else {
            s->push_back(static_cast<char>(0xf0 | c >> 18)), s->push_back(static_cast<char>(0x80 | (c >> 12 & 63)));
            s->push_back(static_cast<char>(0x80 | (c >> 6 & 63))), s->push_back(static_cast<char>(0x80 | (c & 63)));
        }
    }
    bool hex4(unsigned* v) {
        if (end - p < 4) return false;
        *v = 0;
        for (int i = 0; i < 4; ++i, ++p) {
            const char c = *p;
            *v = *v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99);
            if (*v > 0xffff) return false;
        }
        return true;
    }
    bool string(std::string* out) {
        if (p >= end || *p != '"') return false;
        ++p;
        while (p < end && *p != '"') {
            if (*p != '\\') {
                out->push_back(*p++);
                continue;
            }
            if (++p >= end) return false;
            const char c = *p++;
            switch (c) {
            case 'n': out->push_back('\n'); break;
            case 't': out->push_back('\t'); break;
            case 'r': break;
            case 'b': case 'f': break;
            case 'u': {
                unsigned v;
                if (!hex4(&v)) return false;
                if (v >= 0xd800 && v < 0xdc00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    unsigned lo;
                    if (!hex4(&lo)) return false;
                    v = 0x10000 + ((v - 0xd800) << 10) + (lo - 0xdc00);
                }
                Put(out, v);
                break;
            }
            default: out->push_back(c);
            }
        }
        if (p >= end) return false;
        ++p;
        return true;
    }
    bool value(Json* v) {
        space();
        if (p >= end || ++depth > 64) return false;
        bool ok = true;
        if (*p == '{') {
            v->type = Json::Object, ++p, space();
            if (p < end && *p == '}') ++p;
            else
                for (;;) {
                    std::string k;
                    space();
                    Json item;
                    if (!string(&k)) return false;
                    space();
                    if (p >= end || *p++ != ':' || !value(&item)) return false;
                    v->fields.emplace_back(std::move(k), std::move(item));
                    space();
                    if (p < end && *p == ',') { ++p; continue; }
                    if (p < end && *p == '}') { ++p; break; }
                    return false;
                }
        } else if (*p == '[') {
            v->type = Json::Array, ++p, space();
            if (p < end && *p == ']') ++p;
            else
                for (;;) {
                    Json item;
                    if (!value(&item)) return false;
                    v->items.push_back(std::move(item));
                    space();
                    if (p < end && *p == ',') { ++p; continue; }
                    if (p < end && *p == ']') { ++p; break; }
                    return false;
                }
        } else if (*p == '"') {
            v->type = Json::String, ok = string(&v->text);
        } else if (end - p >= 4 && !std::strncmp(p, "true", 4)) {
            v->type = Json::Bool, v->text = "true", p += 4;
        } else if (end - p >= 5 && !std::strncmp(p, "false", 5)) {
            v->type = Json::Bool, p += 5;
        } else if (end - p >= 4 && !std::strncmp(p, "null", 4)) {
            p += 4;
        } else {
            v->type = Json::Number;
            while (p < end && (std::strchr("+-.eE", *p) || (*p >= '0' && *p <= '9'))) v->text.push_back(*p++);
            ok = !v->text.empty();
        }
        --depth;
        return ok;
    }
};

// The release's text, as text: Markdown's marks taken off, at most 16 KB
std::string PlainText(const std::string& md) {
    std::string out;
    std::stringstream ss(md);
    for (std::string line; std::getline(ss, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t h = 0;
        while (h < line.size() && h < 6 && line[h] == '#') ++h;
        if (h > 0) {  // (a heading: its text)
            const size_t text = line.find_first_not_of(' ', h);
            line = text == std::string::npos ? std::string() : line.substr(text);
        }
        for (const char* mark : {"**", "__", "`"})
            for (size_t at; (at = line.find(mark)) != std::string::npos;) line.erase(at, std::strlen(mark));
        const size_t lead = line.find_first_not_of(' ');
        if (lead != std::string::npos && lead + 1 < line.size() && (line[lead] == '-' || line[lead] == '*') && line[lead + 1] == ' ')
            line.replace(lead, 1, "\xe2\x80\xa2");  // (a bullet)
        for (size_t open; (open = line.find('[')) != std::string::npos;) {  // ([text](link): the text)
            const size_t close = line.find("](", open), stop = close == std::string::npos ? close : line.find(')', close);
            if (close == std::string::npos || stop == std::string::npos) break;
            line = line.substr(0, open) + line.substr(open + 1, close - open - 1) + line.substr(stop + 1);
        }
        out += line + "\n";
        if (out.size() > (16u << 10)) {
            out += "...";
            break;
        }
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

bool Fetch(std::string* tag, uint64_t* size, std::string* notes, Error* err) {
    std::string body;
    if (!Get(ApiUrl(), true, kMaxJson, [&](const char* d, size_t n) { body.append(d, n); }, nullptr, err)) return false;
    Json root;
    JsonReader r{body.data(), body.data() + body.size()};
    if (!r.value(&root) || root.type != Json::Object) {
        *err = {"json", "GitHub's answer can't be read", "no se entiende la respuesta de GitHub"};
        return false;
    }
    *tag = root.str("tag_name");
    std::vector<int> parts;
    if (!Parts(*tag, &parts)) {
        *err = {"tag", "the release's tag isn't a version (" + tag->substr(0, 40) + ")", "la etiqueta de la versión no es un número de versión (" + tag->substr(0, 40) + ")"};
        return false;
    }
    *size = 0;
    const std::string want = ZipName(Plain(*tag));
    if (const Json* assets = root.get("assets"); assets && assets->type == Json::Array)
        for (const Json& a : assets->items)
            if (a.type == Json::Object && a.str("name") == want)
                if (const Json* s = a.get("size"); s && s->type == Json::Number) *size = std::strtoull(s->text.c_str(), nullptr, 10);
    *notes = PlainText(root.str("body"));
    return true;
}

// ---- the checks
std::string Sha256File(const fs::path& file) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    std::string out;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return out;
    if (BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0) {
        std::ifstream in(file, std::ios::binary);
        std::vector<char> buf(1 << 20);
        bool ok = static_cast<bool>(in);
        while (ok && in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            if (in.gcount() > 0) ok = BCryptHashData(h, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(in.gcount()), 0) == 0;
        }
        unsigned char d[32];
        if (ok && BCryptFinishHash(h, d, sizeof d, 0) == 0) {
            char hex[65];
            for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", d[i]);
            out.assign(hex, 64);
        }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return out;
}

void DeleteTree(const std::string& utf8) {
    std::error_code ec;
    fs::remove_all(P(utf8), ec);  // (no junctions in these folders: only what the update made)
}

// The zip into <home>/update/new: every entry under <NAME>/, each path checked; the plan the helper follows beside it
bool Unpack(const std::string& zip, const std::string& version, Error* err) {
    const std::string dest = Folder() + "/new", top = g_cfg.name + "/";
    DeleteTree(dest);
    Unzip z{};
    UnzipResult r = unzip_open(&z, zip.c_str());
    std::vector<std::string> files;
    uint64_t total = 0;
    bool ok = r == UNZIP_OK;
    for (int i = 0; ok && i < z.count; ++i) {
        const std::string name = z.entries[i].name;
        if (name.compare(0, top.size(), top) != 0) {
            *err = {"zip", "the zip has a file outside " + top + " (" + name + ")", "el zip tiene un archivo fuera de " + top + " (" + name + ")"};
            ok = false;
            break;
        }
        std::string rel = name.substr(top.size());
        if (z.entries[i].dir || rel.empty()) continue;
        if (!pc_update_path_ok(rel)) {
            *err = {"zip", "the zip would write a file of yours (" + rel + ")", "el zip escribiría un archivo tuyo (" + rel + ")"};
            ok = false;
            break;
        }
        total += z.entries[i].size;
        if (total > kMaxUnpacked) {
            *err = {"zip", "the zip is too big", "el zip es demasiado grande"};
            ok = false;
            break;
        }
        std::error_code ec;
        const std::string to = dest + "/" + name;
        fs::create_directories(P(to).parent_path(), ec);
        r = unzip_extract(&z, i, to.c_str(), nullptr, nullptr);
        if (r != UNZIP_OK) break;
        files.push_back(rel);
    }
    unzip_close(&z);
    if (ok && r != UNZIP_OK) {
        *err = {"zip", std::string("the zip can't be unpacked (") + (r == UNZIP_DAMAGED ? "damaged" : r == UNZIP_NOT_ZIP ? "not a zip" : "unzip " + std::to_string(r)) + ")",
                std::string("el zip no se puede descomprimir (") + (r == UNZIP_DAMAGED ? "dañado" : r == UNZIP_NOT_ZIP ? "no es un zip" : "unzip " + std::to_string(r)) + ")"};
        ok = false;
    }
    const std::string exe = g_cfg.exe_name;
    if (ok && std::find(files.begin(), files.end(), exe) == files.end()) {
        *err = {"zip", "the zip has no " + exe, "el zip no trae " + exe};
        ok = false;
    }
    if (!ok) {
        DeleteTree(dest);
        return false;
    }
    std::ofstream plan(P(Folder() + "/plan.txt"), std::ios::binary | std::ios::trunc);
    plan << "version=" << version << "\nfrom=" << dest << "/" << g_cfg.name << "\nto=" << g_cfg.exe_dir << "\nrun=" << exe
         << "\nresult=" << g_cfg.home << "/update_result.txt\nlog=" << g_cfg.home << "/update_log.txt\n";
    for (const std::string& f : files) plan << "file=" << f << "\n";
    if (!plan) {
        *err = {"disk", "the plan can't be written", "no se pudo escribir el plan"};
        return false;
    }
    Log("unpacked " + std::to_string(files.size()) + " files of " + version + " (" + std::to_string(total >> 10) + " KB)");
    return true;
}

void Work(std::string tag) {
    const std::string version = Plain(tag), zip_name = ZipName(version);
    const std::string zip = Folder() + "/" + zip_name, sha = zip + ".sha256";
    std::error_code ec;
    fs::create_directories(P(Folder()), ec);
    Error err;
    std::string sha_text;
    std::ofstream out;
    bool ok = Get(FileUrl(tag, zip_name + ".sha256"), false, kMaxSha, [&](const char* d, size_t n) { sha_text.append(d, n); }, nullptr, &err);
    if (ok) {
        out.open(P(zip), std::ios::binary | std::ios::trunc);
        ok = static_cast<bool>(out);
        if (!ok) err = {"disk", "the download can't be written in " + Folder(), "no se puede escribir la descarga en " + Folder()};
    }
    if (ok)
        ok = Get(FileUrl(tag, zip_name), false, kMaxZip, [&](const char* d, size_t n) { out.write(d, static_cast<std::streamsize>(n)); },
                 [](uint64_t done, uint64_t total) { Set([&](PcUpdate& s) { s.done = done, s.total = total ? total : s.size; }); }, &err);
    if (out.is_open()) {
        out.close();
        if (ok && !out) ok = false, err = {"disk", "the download can't be written (is the disk full?)", "no se pudo escribir la descarga (¿el disco está lleno?)"};
    }
    if (!ok) {
        DeleteTree(Folder());
        g_busy = false;
        if (err.code == "cancel") {
            Log("cancelled");
            Set([](PcUpdate& s) { s.stage = PcUpdate::Available, s.done = 0; });
        } else {
            Fail("the download failed: " + err.en, "la descarga falló: " + err.es);
        }
        return;
    }
    Set([](PcUpdate& s) { s.stage = PcUpdate::Verifying; });
    // the .sha256 the release publishes: "<64 hex> *<name>" (the name, when there, must be the zip's)
    std::string want, named;
    {
        std::stringstream ss(sha_text);
        ss >> want >> named;
        if (!named.empty() && named[0] == '*') named.erase(0, 1);
        std::transform(want.begin(), want.end(), want.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    }
    const std::string got = Sha256File(P(zip));
    std::string en, es;
    if (want.size() != 64 || want.find_first_not_of("0123456789abcdef") != std::string::npos || (!named.empty() && named != zip_name))
        en = "the release's .sha256 file can't be read", es = "no se puede leer el archivo .sha256 de la versión";
    else if (got != want)
        en = "the download doesn't match the SHA-256 the release publishes (" + got.substr(0, 16) + "... instead of " + want.substr(0, 16) +
             "...): it was damaged on the way, or it isn't the release's file",
        es = "la descarga no coincide con la suma SHA-256 que publica la versión (" + got.substr(0, 16) + "... en vez de " + want.substr(0, 16) +
             "...): se dañó en el camino o no es el archivo de la versión";
    else if (!Unpack(zip, version, &err))
        en = err.en, es = err.es;
    g_busy = false;
    if (!en.empty()) {
        DeleteTree(Folder());
        Fail(en + ". Nothing was changed.", es + ". No se cambió nada.");
        return;
    }
    Log(zip_name + " checked (SHA-256 " + got + ") and unpacked: it goes in when the program closes");
    Set([](PcUpdate& s) { s.stage = PcUpdate::Ready; });
}

}  // namespace

void pc_update_init(const PcUpdateConfig& c) { g_cfg = c; }
const PcUpdateConfig& pc_update_config() { return g_cfg; }

bool pc_update_on() {
#if defined(PC_OFFICIAL_BUILD) || defined(PC_UPDATER_TEST)
    return true;
#else
    return false;
#endif
}

bool pc_update_newer(const std::string& tag, const std::string& mine) {
    std::vector<int> a, b;
    if (!Parts(tag, &a) || !Parts(mine, &b)) return false;
    for (size_t i = 0; i < std::max(a.size(), b.size()); i++) {
        const int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
        if (x != y) return x > y;
    }
    return false;
}

PcUpdate pc_update_get() {
    std::lock_guard<std::mutex> hold(g_lock);
    return g_state;
}

bool pc_update_fetch(std::string* tag, uint64_t* size, std::string* notes, std::string* error) {
    Error err;
    if (Fetch(tag, size, notes, &err)) return true;
    if (error) *error = err.en;
    return false;
}

void pc_update_check() {
    if (!pc_update_on() || g_busy.exchange(true)) return;
    Set([](PcUpdate& s) { s = PcUpdate{}, s.stage = PcUpdate::Checking; });
    std::thread([] {
        std::string tag, notes;
        uint64_t size = 0;
        Error err;
        const bool ok = Fetch(&tag, &size, &notes, &err);
        g_busy = false;
        Set([&](PcUpdate& s) {
            if (!ok) {
                s.stage = PcUpdate::CheckFailed, s.error_en = err.en, s.error_es = err.es;
                return;
            }
            s.tag = tag, s.version = Plain(tag), s.size = size, s.notes = notes;
            s.stage = !pc_update_newer(tag, g_cfg.mine) ? PcUpdate::UpToDate : size > 0 ? PcUpdate::Available : PcUpdate::NoZip;
        });
        Log("checked: the latest release is " + (ok ? tag : "unknown (" + err.en + ")"));
    }).detach();
}

void pc_update_offer(const std::string& tag, uint64_t size, const std::string& notes) {
    if (!pc_update_on() || g_busy.load() || !pc_update_newer(tag, g_cfg.mine)) return;
    Set([&](PcUpdate& s) {
        s = PcUpdate{};
        s.tag = tag, s.version = Plain(tag), s.size = size, s.notes = notes;
        s.stage = size > 0 ? PcUpdate::Available : PcUpdate::NoZip;
    });
}

void pc_update_start() {
    const PcUpdate now = pc_update_get();
    if (!pc_update_on() || (now.stage != PcUpdate::Available && now.stage != PcUpdate::Failed) || now.tag.empty()) return;
    if (g_busy.exchange(true)) return;
    g_cancel = false;
    Set([](PcUpdate& s) { s.stage = PcUpdate::Downloading, s.done = 0, s.total = s.size, s.error_en.clear(), s.error_es.clear(); });
    Log("downloading " + ZipName(now.version) + " from the release " + now.tag);
    std::thread(Work, now.tag).detach();
}

void pc_update_cancel() { g_cancel = true; }

bool pc_update_apply() {
    if (pc_update_get().stage != PcUpdate::Ready) return false;
    const std::string helper_name = g_cfg.name + "-updater.exe", run = Folder() + "/" + helper_name;
    // (this version's helper, run from a copy: the one beside the program is one of the files it replaces)
    std::string from = g_cfg.exe_dir + "/" + helper_name;
    std::error_code ec;
    if (!fs::exists(P(from), ec)) from = Folder() + "/new/" + g_cfg.name + "/" + helper_name;
    if (!CopyFileW(P(from).c_str(), P(run).c_str(), FALSE)) {
        Fail("the updater program " + helper_name + " is missing", "falta el programa de actualización " + helper_name);
        return false;
    }
    // the plan: this process's id first (the helper waits for it to end)
    const std::string plan = Folder() + "/plan.txt";
    std::string text;
    {
        std::ifstream in(P(plan), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        text = ss.str();
    }
    {
        std::ofstream out(P(plan), std::ios::binary | std::ios::trunc);
        out << "pid=" << GetCurrentProcessId() << "\n" << text;
    }
    std::wstring cmd = L"\"" + P(run).wstring() + L"\" \"" + P(plan).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const std::wstring dir = P(Folder()).wstring();
    bool started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, dir.c_str(), &si, &pi);
    if (!started) started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi);
    if (!started) {
        Fail("the updater program didn't start (" + std::to_string(GetLastError()) + ")",
             "el programa de actualización no arrancó (" + std::to_string(GetLastError()) + ")");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Log("the helper (pid " + std::to_string(pi.dwProcessId) + ") puts the new files in once this program ends");
    return true;
}

std::string pc_update_result() {
    const fs::path file = P(g_cfg.home + "/update_result.txt");
    std::string result;
    {
        std::ifstream in(file, std::ios::binary);
        std::getline(in, result);
        std::string why;
        if (std::getline(in, why) && !why.empty()) result += " " + why;
    }
    while (!result.empty() && (result.back() == '\r' || result.back() == ' ')) result.pop_back();
    std::error_code ec;
    fs::remove(file, ec);
    // (what an update left: the download and the files it replaced; a download that never finished, too)
    DeleteTree(Folder());
    DeleteTree(g_cfg.exe_dir + "/update_backup");
    if (!result.empty()) Log("the last update: " + result);
    return result;
}

std::string pc_update_failure_text(const std::string& result, bool es) {
    std::string rest = result.rfind("failed", 0) == 0 ? result.substr(std::min<size_t>(result.size(), 7)) : result;
    const size_t sp = rest.find(' ');
    const std::string code = rest.substr(0, sp), file = sp == std::string::npos ? "" : rest.substr(sp + 1);
    if (code == "busy")
        return es ? "otro programa estaba usando un archivo del juego (" + file + ")"
                  : "another program was using a file of the game (" + file + ")";
    if (code == "write") return es ? "no se pudo escribir " + file : file + " couldn't be written";
    if (code == "timeout") return es ? "el juego tardó demasiado en cerrarse" : "the game took too long to close";
    if (code == "missing") return es ? "faltaba un archivo de la versión nueva" : "a file of the new version was missing";
    if (code == "path")
        return es ? "la versión nueva quería escribir un archivo tuyo (" + file + ")"
                  : "the new version wanted to write a file of yours (" + file + ")";
    return rest;
}

void pc_update_open_page(const std::string& tag) {
    std::vector<int> parts;
    const std::string page = "https://github.com/khorne-hub/" + g_cfg.repo + "/releases" + (Parts(tag, &parts) ? "/tag/" + tag : "/latest");
    ShellExecuteW(nullptr, L"open", W(page).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool pc_update_path_ok(const std::string& rel) {
    if (rel.empty() || rel.size() > 400 || rel[0] == '/' || rel.find_first_of("\\:*?\"<>|") != std::string::npos) return false;
    for (unsigned char c : rel)
        if (c < 0x20) return false;
    std::vector<std::string> parts;
    std::stringstream ss(rel);
    for (std::string p; std::getline(ss, p, '/');) {
        if (p.empty() || p == "." || p == ".." || p.back() == '.' || p.back() == ' ') return false;
        std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        parts.push_back(p);
    }
    if (rel.back() == '/' || parts.empty()) return false;
    // never a folder of the player's: their saves, settings' folders, mods, texture packs, game files, caches, the builder
    static const char* const kTheirs[] = {"user", "game", "data", "save", "saves", "save_backups", "backups", "sdmc", "mods",
                                          "textures", "builder", "update", "update_backup", "cache", "logs", "profiles",
                                          "layout profiles", "screenshots", "pictures", "gpu_drivers", "shader_cache",
                                          "sysdata", "nand", "extdata"};
    if (parts.size() > 1)
        for (const char* t : kTheirs)
            if (parts[0] == t) return false;
    const std::string& leaf = parts.back();
    const auto ends = [&](const char* s) { const size_t n = std::strlen(s); return leaf.size() >= n && leaf.compare(leaf.size() - n, n, s) == 0; };
    // ...nor a file of theirs: settings, logs, the folders chosen, the game code they made
    if (ends(".ini") || (leaf.rfind("log", 0) == 0 && ends(".txt"))) return false;
    for (const char* f : {"game_folder.txt", "save_folder.txt", "notices.txt", "notices_notes.txt", "update_result.txt",
                          "update_log.txt", "launch.txt"})
        if (leaf == f) return false;
    if (leaf.rfind("mhgugame", 0) == 0 || leaf.find("_code_native") != std::string::npos) return false;
    if (parts.size() == 1 && leaf.size() > 5 && leaf.rfind("mh", 0) == 0 && leaf[4] == '_' && (ends(".dll") || ends(".id"))) return false;
    return true;
}
