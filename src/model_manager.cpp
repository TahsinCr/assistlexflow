#include "assistlexflow/model_manager.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(ALF_CATALOG_EMBED_HEADER)
#include ALF_CATALOG_EMBED_HEADER
#endif

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  ifdef ALF_ENABLE_MODEL_DOWNLOAD
#    include <winhttp.h>
#    pragma comment(lib, "winhttp.lib")
#  endif
#else
#  include <dlfcn.h>
#  include <fcntl.h>
#  include <sys/file.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

namespace assistlexflow {

namespace {

using json = nlohmann::json;

std::string to_lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trim(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

bool valid_sha256_hex(std::string_view s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Minimal dependency-free FIPS 180-4 SHA-256
// ---------------------------------------------------------------------------
class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        h_ = {
            0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
            0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
        };
        buf_len_ = 0;
        total_bytes_ = 0;
    }

    void update(const std::uint8_t * data, std::size_t len) {
        total_bytes_ += len;
        while (len > 0) {
            const std::size_t take = std::min<std::size_t>(64 - buf_len_, len);
            std::memcpy(buf_.data() + buf_len_, data, take);
            buf_len_ += take;
            data += take;
            len -= take;
            if (buf_len_ == 64) {
                compress(buf_.data());
                buf_len_ = 0;
            }
        }
    }

    std::string final_hex() {
        const std::uint64_t total_bits = total_bytes_ * 8ULL;
        const std::uint8_t pad = 0x80;
        update(&pad, 1);
        const std::uint8_t zero = 0;
        while (buf_len_ != 56) {
            update(&zero, 1);
        }
        std::uint8_t len_be[8]{};
        for (int i = 0; i < 8; ++i) {
            len_be[i] = static_cast<std::uint8_t>((total_bits >> (56 - i * 8)) & 0xffu);
        }
        // Append without disturbing total_bytes_
        std::memcpy(buf_.data() + 56, len_be, 8);
        compress(buf_.data());

        std::ostringstream oss;
        oss << std::hex << std::setfill('0');
        for (std::uint32_t word : h_) {
            oss << std::setw(8) << word;
        }
        return oss.str();
    }

private:
    static constexpr std::array<std::uint32_t, 64> K = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    static inline std::uint32_t rotr(std::uint32_t x, std::uint32_t n) {
        return (x >> n) | (x << (32 - n));
    }

    void compress(const std::uint8_t * block) {
        std::uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
                   (static_cast<std::uint32_t>(block[i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        std::uint32_t e = h_[4], f = h_[5], g = h_[6], hh = h_[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = hh + S1 + ch + K[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
        h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += hh;
    }

    std::array<std::uint32_t, 8> h_{};
    std::array<std::uint8_t, 64> buf_{};
    std::size_t buf_len_ = 0;
    std::uint64_t total_bytes_ = 0;
};

// ---------------------------------------------------------------------------
// Advisory cross-process file lock for safe concurrent downloads
// ---------------------------------------------------------------------------
class FileLock {
public:
    explicit FileLock(const std::filesystem::path & lock_path) {
        std::error_code ec;
        if (lock_path.has_parent_path()) {
            std::filesystem::create_directories(lock_path.parent_path(), ec);
        }
#if defined(_WIN32)
        h_ = CreateFileW(lock_path.wstring().c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            if (LockFileEx(h_, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &ov)) {
                locked_ = true;
            }
        }
#else
        fd_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0644);
        if (fd_ >= 0 && ::flock(fd_, LOCK_EX) == 0) {
            locked_ = true;
        }
#endif
    }

    ~FileLock() {
#if defined(_WIN32)
        if (h_ != INVALID_HANDLE_VALUE) {
            if (locked_) {
                OVERLAPPED ov{};
                UnlockFileEx(h_, 0, 1, 0, &ov);
            }
            CloseHandle(h_);
        }
#else
        if (fd_ >= 0) {
            if (locked_) ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
#endif
    }

    FileLock(const FileLock &) = delete;
    FileLock & operator=(const FileLock &) = delete;

private:
#if defined(_WIN32)
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
    bool locked_ = false;
};

std::filesystem::path resolve_cache_root(const std::filesystem::path & override_dir) {
    if (!override_dir.empty()) {
        return override_dir;
    }
    return default_model_cache_dir();
}

std::string safe_segment(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else {
            out.push_back('_');
        }
    }
    while (!out.empty() && (out.front() == '.' || out.front() == '_')) out.erase(out.begin());
    while (!out.empty() && out.back() == '.') out.pop_back();
    return out.empty() ? std::string("model") : out;
}

std::filesystem::path safe_model_dest(
    const std::filesystem::path & cache_root,
    const CatalogEntry & entry
) {
    const std::filesystem::path fname = std::filesystem::path(entry.filename).filename();
    const std::string bucket = safe_segment(entry.name.empty() ? entry.family : entry.name);
    return cache_root / safe_segment(entry.kind) / bucket / fname;
}

std::filesystem::path verified_sidecar_path(const std::filesystem::path & file_path) {
    return std::filesystem::path(file_path.string() + ".verified");
}

struct FileStatStamp {
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;
};

bool stat_file_stamp(const std::filesystem::path & path, FileStatStamp & out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec) return false;
    const auto mt = std::filesystem::last_write_time(path, ec);
    if (ec) return false;
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(mt.time_since_epoch()).count();
    out.size = static_cast<std::uint64_t>(sz);
    out.mtime_ns = static_cast<std::int64_t>(ns);
    return true;
}

bool verified_sidecar_matches(
    const std::filesystem::path & model_path,
    std::string_view expected_sha256
) {
    FileStatStamp st;
    if (!stat_file_stamp(model_path, st)) return false;
    std::ifstream ifs(verified_sidecar_path(model_path), std::ios::binary);
    if (!ifs) return false;
    const json j = json::parse(ifs, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    if (j.value("size", std::uint64_t{0}) != st.size) return false;
    if (j.value("mtime_ns", std::int64_t{0}) != st.mtime_ns) return false;
    const std::string recorded = to_lower(j.value("sha256", ""));
    return !recorded.empty() && recorded == to_lower(expected_sha256);
}

void write_verified_sidecar(
    const std::filesystem::path & model_path,
    std::string_view sha256_hex
) {
    FileStatStamp st;
    if (!stat_file_stamp(model_path, st)) return;
    const auto sidecar = verified_sidecar_path(model_path);
    const auto tmp = std::filesystem::path(sidecar.string() + ".tmp");
    json j = {
        {"size", st.size},
        {"mtime_ns", st.mtime_ns},
        {"sha256", to_lower(sha256_hex)},
    };
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return;
        const std::string s = j.dump();
        ofs.write(s.data(), static_cast<std::streamsize>(s.size()));
        ofs.flush();
        if (!ofs) return;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, sidecar, ec);
    if (ec) {
        std::filesystem::remove(sidecar, ec);
        ec.clear();
        std::filesystem::rename(tmp, sidecar, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
        }
    }
}

void remove_verified_sidecar(const std::filesystem::path & model_path) {
    std::error_code ec;
    std::filesystem::remove(verified_sidecar_path(model_path), ec);
}

bool check_free_space(const std::filesystem::path & dir, std::uint64_t needed_bytes, std::string & err_msg) {
    if (needed_bytes == 0) return true;
    std::error_code ec;
    const auto sp = std::filesystem::space(dir, ec);
    if (ec) return true;  // Best-effort check.
    constexpr std::uint64_t kHeadroom = 64ULL * 1024ULL * 1024ULL;
    const std::uint64_t required = needed_bytes + kHeadroom;
    if (sp.available < required) {
        err_msg = "insufficient disk space for download (need " +
                  std::to_string(required / (1024ULL * 1024ULL)) + " MiB, have " +
                  std::to_string(sp.available / (1024ULL * 1024ULL)) + " MiB)";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Platform-native HTTPS downloader with Range resume, cancel & progress
// ---------------------------------------------------------------------------
#ifdef ALF_ENABLE_MODEL_DOWNLOAD

#if defined(_WIN32)

struct ParsedUrl {
    std::wstring host;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    std::wstring path;
    bool secure = true;
};

bool parse_url_win(const std::string & url, ParsedUrl & out) {
    int wlen = MultiByteToWideChar(CP_UTF8, 0, url.c_str(), static_cast<int>(url.size()), nullptr, 0);
    if (wlen <= 0) return false;
    std::wstring wurl(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, url.c_str(), static_cast<int>(url.size()), wurl.data(), wlen);

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return false;
    }
    out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
    out.path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0) {
        out.path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    out.port = uc.nPort;
    out.secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    return !out.host.empty();
}

ModelManagerResult http_download_once(
    const std::string & url,
    const std::filesystem::path & part_path,
    std::uint64_t resume_from,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress,
    bool & out_retryable,
    long & out_http_status
) {
    out_retryable = false;
    out_http_status = 0;
    ParsedUrl pu;
    if (!parse_url_win(url, pu)) {
        return {ModelManagerError::InvalidArg, "invalid download URL", {}};
    }
    HINTERNET hSession = WinHttpOpen(L"AssistLexFlow/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { out_retryable = true; return {ModelManagerError::Network, "WinHttpOpen failed", {}}; }
    auto cleanup_session = [&]() { WinHttpCloseHandle(hSession); };

    WinHttpSetTimeouts(hSession, 15000, 30000, 30000, 60000);
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    HINTERNET hConnect = WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0);
    if (!hConnect) { cleanup_session(); out_retryable = true; return {ModelManagerError::Network, "WinHttpConnect failed", {}}; }
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pu.path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            pu.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        out_retryable = true;
        return {ModelManagerError::Network, "WinHttpOpenRequest failed", {}};
    }

    std::wstring headers;
    if (resume_from > 0) {
        headers = L"Range: bytes=" + std::to_wstring(resume_from) + L"-\r\n";
    }
    const BOOL sent = WinHttpSendRequest(
        hRequest,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        headers.empty() ? 0 : static_cast<DWORD>(headers.size()),
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        out_retryable = true;
        return {ModelManagerError::Network, "WinHTTP request failed", {}};
    }

    DWORD status_code = 0;
    DWORD sc_size = sizeof(status_code);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_size, WINHTTP_NO_HEADER_INDEX);
    out_http_status = static_cast<long>(status_code);
    if (status_code == 416 && resume_from > 0) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        return {ModelManagerError::Ok, "", part_path};
    }
    if (status_code < 200 || status_code >= 300) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        out_retryable = (status_code == 429 || status_code >= 500);
        return {ModelManagerError::Network, "HTTP status " + std::to_string(status_code), {}};
    }

    const bool appending = (resume_from > 0 && status_code == 206);
    std::uint64_t content_len = 0;
    wchar_t cl_buf[64]{};
    DWORD cl_buf_size = sizeof(cl_buf);
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_buf_size, WINHTTP_NO_HEADER_INDEX)) {
        content_len = std::wcstoull(cl_buf, nullptr, 10);
    }
    const std::uint64_t total = appending ? (resume_from + content_len) : content_len;
    std::uint64_t downloaded = appending ? resume_from : 0;

    std::vector<char> file_buf(1024 * 1024);
    std::ofstream ofs;
    ofs.rdbuf()->pubsetbuf(file_buf.data(), static_cast<std::streamsize>(file_buf.size()));
    ofs.open(part_path, std::ios::binary | (appending ? std::ios::app : std::ios::trunc));
    if (!ofs) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        return {ModelManagerError::Io, "failed to open temp file for writing", {}};
    }

    std::vector<char> buf(256 * 1024);
    auto last_report_tp = std::chrono::steady_clock::now();
    std::uint64_t last_reported = downloaded;
    for (;;) {
        if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            cleanup_session();
            return {ModelManagerError::Cancelled, "download cancelled", {}};
        }
        DWORD read_bytes = 0;
        if (!WinHttpReadData(hRequest, buf.data(), static_cast<DWORD>(buf.size()), &read_bytes)) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            cleanup_session();
            out_retryable = true;
            return {ModelManagerError::Network, "WinHttpReadData failed", {}};
        }
        if (read_bytes == 0) break;
        ofs.write(buf.data(), static_cast<std::streamsize>(read_bytes));
        if (!ofs) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            cleanup_session();
            return {ModelManagerError::Io, "disk write failed", {}};
        }
        downloaded += read_bytes;
        if (on_progress) {
            const auto now = std::chrono::steady_clock::now();
            const bool done = (total > 0 && downloaded >= total);
            const bool elapsed = (now - last_report_tp) >= std::chrono::milliseconds(100);
            const bool step = (downloaded >= last_reported + (512ULL * 1024ULL));
            if (done || elapsed || step) {
                last_report_tp = now;
                last_reported = downloaded;
                if (!on_progress(downloaded, total)) {
                    WinHttpCloseHandle(hRequest);
                    WinHttpCloseHandle(hConnect);
                    cleanup_session();
                    return {ModelManagerError::Cancelled, "download cancelled by progress callback", {}};
                }
            }
        }
    }
    ofs.flush();
    if (!ofs) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        return {ModelManagerError::Io, "disk flush failed", {}};
    }
    ofs.close();

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    cleanup_session();
    return {ModelManagerError::Ok, "", part_path};
}

ModelManagerResult http_download_to_file(
    const std::string & url,
    const std::filesystem::path & part_path,
    std::uint64_t resume_from,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress
) {
    constexpr int kMaxAttempts = 3;
    std::uint64_t offset = resume_from;
    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        bool retryable = false;
        long http_status = 0;
        auto res = http_download_once(url, part_path, offset, cancel_flag, on_progress, retryable, http_status);
        if (res.ok() || res.error == ModelManagerError::Cancelled || !retryable || attempt == kMaxAttempts) {
            return res;
        }
        std::error_code ec;
        if (std::filesystem::is_regular_file(part_path, ec)) {
            offset = static_cast<std::uint64_t>(std::filesystem::file_size(part_path, ec));
        }
        const int sleep_ms = 500 * (1 << (attempt - 1));
        for (int i = 0; i < sleep_ms; i += 50) {
            if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
                return {ModelManagerError::Cancelled, "download cancelled", {}};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    return {ModelManagerError::Network, "download failed after retries", {}};
}

#else  // POSIX: dynamic libcurl loader (zero OpenSSL link-time bloat)

using CurlHandle = void;
struct CurlApi {
    void * so = nullptr;
    CurlHandle * (*easy_init)() = nullptr;
    int (*easy_setopt)(CurlHandle *, int, ...) = nullptr;
    int (*easy_perform)(CurlHandle *) = nullptr;
    int (*easy_getinfo)(CurlHandle *, int, ...) = nullptr;
    void (*easy_cleanup)(CurlHandle *) = nullptr;
    const char * (*easy_strerror)(int) = nullptr;

    bool loaded() const noexcept {
        return easy_init && easy_setopt && easy_perform && easy_getinfo && easy_cleanup;
    }
};

const CurlApi & load_curl() {
    static CurlApi api = []() {
        CurlApi a;
#if defined(__APPLE__)
        const char * candidates[] = {"/usr/lib/libcurl.dylib", "libcurl.4.dylib", "libcurl.dylib"};
#else
        const char * candidates[] = {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so"};
#endif
        for (const char * name : candidates) {
            a.so = ::dlopen(name, RTLD_LAZY | RTLD_LOCAL);
            if (a.so) break;
        }
        if (!a.so) return a;
        a.easy_init = reinterpret_cast<decltype(a.easy_init)>(::dlsym(a.so, "curl_easy_init"));
        a.easy_setopt = reinterpret_cast<decltype(a.easy_setopt)>(::dlsym(a.so, "curl_easy_setopt"));
        a.easy_perform = reinterpret_cast<decltype(a.easy_perform)>(::dlsym(a.so, "curl_easy_perform"));
        a.easy_getinfo = reinterpret_cast<decltype(a.easy_getinfo)>(::dlsym(a.so, "curl_easy_getinfo"));
        a.easy_cleanup = reinterpret_cast<decltype(a.easy_cleanup)>(::dlsym(a.so, "curl_easy_cleanup"));
        a.easy_strerror = reinterpret_cast<decltype(a.easy_strerror)>(::dlsym(a.so, "curl_easy_strerror"));
        return a;
    }();
    return api;
}

// Stable libcurl option / info numeric constants (from curl.h ABI)
constexpr int ALF_CURLOPT_WRITEDATA = 10001;
constexpr int ALF_CURLOPT_URL = 10002;
constexpr int ALF_CURLOPT_LOW_SPEED_LIMIT = 19;
constexpr int ALF_CURLOPT_LOW_SPEED_TIME = 20;
constexpr int ALF_CURLOPT_WRITEFUNCTION = 20011;
constexpr int ALF_CURLOPT_HEADERFUNCTION = 20079;
constexpr int ALF_CURLOPT_HEADERDATA = 10029;
constexpr int ALF_CURLOPT_USERAGENT = 10018;
constexpr int ALF_CURLOPT_FOLLOWLOCATION = 52;
constexpr int ALF_CURLOPT_FAILONERROR = 45;
constexpr int ALF_CURLOPT_NOPROGRESS = 43;
constexpr int ALF_CURLOPT_NOSIGNAL = 99;
constexpr int ALF_CURLOPT_BUFFERSIZE = 98;
constexpr int ALF_CURLOPT_TCP_KEEPALIVE = 213;
constexpr int ALF_CURLOPT_XFERINFOFUNCTION = 20219;
constexpr int ALF_CURLOPT_XFERINFODATA = 10057;
constexpr int ALF_CURLOPT_RESUME_FROM_LARGE = 30116;
constexpr int ALF_CURLOPT_CONNECTTIMEOUT = 78;
constexpr int ALF_CURLINFO_RESPONSE_CODE = 0x200002;
constexpr int ALF_CURLE_COULDNT_CONNECT = 7;
constexpr int ALF_CURLE_PARTIAL_FILE = 18;
constexpr int ALF_CURLE_OPERATION_TIMEDOUT = 28;
constexpr int ALF_CURLE_RANGE_ERROR = 33;
constexpr int ALF_CURLE_ABORTED_BY_CALLBACK = 42;
constexpr int ALF_CURLE_GOT_NOTHING = 52;
constexpr int ALF_CURLE_RECV_ERROR = 56;

struct CurlTransferState {
    std::filesystem::path part_path;
    std::ofstream * ofs = nullptr;
    std::uint64_t resume_offset = 0;
    const std::atomic<bool> * cancel_flag = nullptr;
    const DownloadProgressFn * on_progress = nullptr;
    bool opened = false;
    bool cancelled = false;
    bool io_error = false;
    bool saw_200_reset = false;
    long status_code = 0;
    std::uint64_t last_reported = 0;
    std::chrono::steady_clock::time_point last_report_tp{};
};

size_t curl_header_cb(char * ptr, size_t size, size_t nmemb, void * userdata) {
    auto * st = static_cast<CurlTransferState *>(userdata);
    const size_t total = size * nmemb;
    const std::string_view line(ptr, total);
    if (line.rfind("HTTP/", 0) == 0) {
        const size_t sp = line.find(' ');
        if (sp != std::string_view::npos) {
            st->status_code = std::strtol(line.data() + sp + 1, nullptr, 10);
            if (st->status_code == 200 && st->resume_offset > 0) {
                st->saw_200_reset = true;
            } else if (st->status_code == 206) {
                st->saw_200_reset = false;
            }
        }
    }
    return total;
}

size_t curl_write_cb(char * ptr, size_t size, size_t nmemb, void * userdata) {
    auto * st = static_cast<CurlTransferState *>(userdata);
    if (st->cancel_flag && st->cancel_flag->load(std::memory_order_relaxed)) {
        st->cancelled = true;
        return 0;
    }
    if (!st->opened) {
        const bool truncate = (st->resume_offset == 0) || st->saw_200_reset;
        if (truncate) {
            st->resume_offset = 0;
        }
        st->ofs->open(
            st->part_path,
            std::ios::binary | (truncate ? std::ios::trunc : std::ios::app)
        );
        if (!(*st->ofs)) {
            st->io_error = true;
            return 0;
        }
        st->opened = true;
    }
    const size_t total = size * nmemb;
    st->ofs->write(ptr, static_cast<std::streamsize>(total));
    if (!(*st->ofs)) {
        st->io_error = true;
        return 0;
    }
    return total;
}

int curl_xfer_cb(void * clientp, long long dltotal, long long dlnow, long long, long long) {
    auto * st = static_cast<CurlTransferState *>(clientp);
    if (st->cancel_flag && st->cancel_flag->load(std::memory_order_relaxed)) {
        st->cancelled = true;
        return 1;
    }
    if (st->on_progress && *st->on_progress && st->opened) {
        const std::uint64_t cur = st->resume_offset + (dlnow > 0 ? static_cast<std::uint64_t>(dlnow) : 0);
        const std::uint64_t tot = (dltotal > 0) ? (st->resume_offset + static_cast<std::uint64_t>(dltotal)) : 0;
        const auto now = std::chrono::steady_clock::now();
        const bool done = (tot > 0 && cur >= tot);
        const bool elapsed = (now - st->last_report_tp) >= std::chrono::milliseconds(100);
        const bool step = (cur >= st->last_reported + (512ULL * 1024ULL));
        if (done || (cur != st->last_reported && (elapsed || step))) {
            st->last_reported = cur;
            st->last_report_tp = now;
            if (!(*st->on_progress)(cur, tot)) {
                st->cancelled = true;
                return 1;
            }
        }
    }
    return 0;
}

bool is_retryable_curl(int rc, long http_code) {
    if (http_code == 429 || http_code == 500 || http_code == 502 || http_code == 503 || http_code == 504) {
        return true;
    }
    return rc == ALF_CURLE_COULDNT_CONNECT ||
           rc == ALF_CURLE_PARTIAL_FILE ||
           rc == ALF_CURLE_OPERATION_TIMEDOUT ||
           rc == ALF_CURLE_GOT_NOTHING ||
           rc == ALF_CURLE_RECV_ERROR;
}

ModelManagerResult http_download_once(
    const CurlApi & curl,
    const std::string & url,
    const std::filesystem::path & part_path,
    std::uint64_t resume_from,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress,
    bool & out_retryable,
    long & out_http_code
) {
    out_retryable = false;
    out_http_code = 0;

    std::vector<char> file_buf(1024 * 1024);
    std::ofstream ofs;
    ofs.rdbuf()->pubsetbuf(file_buf.data(), static_cast<std::streamsize>(file_buf.size()));

    CurlHandle * h = curl.easy_init();
    if (!h) {
        out_retryable = true;
        return {ModelManagerError::Network, "curl_easy_init failed", {}};
    }

    CurlTransferState st;
    st.part_path = part_path;
    st.ofs = &ofs;
    st.resume_offset = resume_from;
    st.cancel_flag = cancel_flag;
    st.on_progress = on_progress ? &on_progress : nullptr;
    st.last_report_tp = std::chrono::steady_clock::now();

    curl.easy_setopt(h, ALF_CURLOPT_URL, url.c_str());
    curl.easy_setopt(h, ALF_CURLOPT_USERAGENT, "AssistLexFlow/1.1");
    curl.easy_setopt(h, ALF_CURLOPT_FOLLOWLOCATION, 1L);
    curl.easy_setopt(h, ALF_CURLOPT_FAILONERROR, 1L);
    curl.easy_setopt(h, ALF_CURLOPT_NOSIGNAL, 1L);
    curl.easy_setopt(h, ALF_CURLOPT_TCP_KEEPALIVE, 1L);
    curl.easy_setopt(h, ALF_CURLOPT_BUFFERSIZE, 512L * 1024L);
    curl.easy_setopt(h, ALF_CURLOPT_CONNECTTIMEOUT, 20L);
    curl.easy_setopt(h, ALF_CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl.easy_setopt(h, ALF_CURLOPT_LOW_SPEED_TIME, 30L);
    curl.easy_setopt(h, ALF_CURLOPT_HEADERFUNCTION, &curl_header_cb);
    curl.easy_setopt(h, ALF_CURLOPT_HEADERDATA, &st);
    curl.easy_setopt(h, ALF_CURLOPT_WRITEFUNCTION, &curl_write_cb);
    curl.easy_setopt(h, ALF_CURLOPT_WRITEDATA, &st);
    curl.easy_setopt(h, ALF_CURLOPT_NOPROGRESS, 0L);
    curl.easy_setopt(h, ALF_CURLOPT_XFERINFOFUNCTION, &curl_xfer_cb);
    curl.easy_setopt(h, ALF_CURLOPT_XFERINFODATA, &st);
    if (resume_from > 0) {
        curl.easy_setopt(h, ALF_CURLOPT_RESUME_FROM_LARGE, static_cast<long long>(resume_from));
    }

    const int rc = curl.easy_perform(h);
    long http_code = 0;
    curl.easy_getinfo(h, ALF_CURLINFO_RESPONSE_CODE, &http_code);
    out_http_code = http_code;
    curl.easy_cleanup(h);
    if (ofs.is_open()) {
        ofs.flush();
        if (!ofs) st.io_error = true;
        ofs.close();
    }

    if (st.cancelled || rc == ALF_CURLE_ABORTED_BY_CALLBACK) {
        return {ModelManagerError::Cancelled, "download cancelled", {}};
    }
    if (st.io_error) {
        return {ModelManagerError::Io, "failed while writing downloaded bytes", {}};
    }
    if ((rc == ALF_CURLE_RANGE_ERROR || http_code == 416) && resume_from > 0) {
        return {ModelManagerError::Ok, "", part_path};
    }
    if (rc != 0) {
        out_retryable = is_retryable_curl(rc, http_code);
        std::string msg = "download failed";
        if (curl.easy_strerror) {
            msg += ": ";
            msg += curl.easy_strerror(rc);
        }
        if (http_code > 0) {
            msg += " (HTTP " + std::to_string(http_code) + ")";
        }
        return {ModelManagerError::Network, msg, {}};
    }
    return {ModelManagerError::Ok, "", part_path};
}

ModelManagerResult http_download_to_file(
    const std::string & url,
    const std::filesystem::path & part_path,
    std::uint64_t resume_from,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress
) {
    const CurlApi & curl = load_curl();
    if (!curl.loaded()) {
        return {ModelManagerError::Unsupported, "system libcurl is not available", {}};
    }

    constexpr int kMaxAttempts = 3;
    std::uint64_t offset = resume_from;
    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        bool retryable = false;
        long http_code = 0;
        auto res = http_download_once(curl, url, part_path, offset, cancel_flag, on_progress, retryable, http_code);
        if (res.ok() || res.error == ModelManagerError::Cancelled || !retryable || attempt == kMaxAttempts) {
            return res;
        }
        std::error_code ec;
        if (std::filesystem::is_regular_file(part_path, ec)) {
            offset = static_cast<std::uint64_t>(std::filesystem::file_size(part_path, ec));
        }
        const int sleep_ms = 500 * (1 << (attempt - 1));
        for (int i = 0; i < sleep_ms; i += 50) {
            if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
                return {ModelManagerError::Cancelled, "download cancelled", {}};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    return {ModelManagerError::Network, "download failed after retries", {}};
}

#endif  // _WIN32

#endif  // ALF_ENABLE_MODEL_DOWNLOAD

}  // namespace

std::string load_catalog_json() {
    if (const char * env_path = std::getenv("ASSISTLEXFLOW_CATALOG_PATH"); env_path && env_path[0]) {
        std::ifstream ifs(env_path, std::ios::binary);
        if (ifs) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            return oss.str();
        }
    }
#if defined(ALF_CATALOG_EMBED_HEADER)
    return std::string(kEmbeddedModelsCatalogJson, kEmbeddedModelsCatalogJsonSize);
#else
    return R"({"schema_version":2,"default_context":65536,"models":[]})";
#endif
}

std::filesystem::path default_cache_root() {
    if (const char * env = std::getenv("ASSISTLEXFLOW_CACHE_DIR"); env && env[0]) {
        return std::filesystem::path(env);
    }
#if defined(_WIN32)
    if (const char * local = std::getenv("LOCALAPPDATA"); local && local[0]) {
        return std::filesystem::path(local) / "assistlexflow";
    }
    if (const char * home = std::getenv("USERPROFILE"); home && home[0]) {
        return std::filesystem::path(home) / ".cache" / "assistlexflow";
    }
#elif defined(__APPLE__)
    if (const char * home = std::getenv("HOME"); home && home[0]) {
        return std::filesystem::path(home) / "Library" / "Caches" / "assistlexflow";
    }
#else
    if (const char * xdg = std::getenv("XDG_CACHE_HOME"); xdg && xdg[0]) {
        return std::filesystem::path(xdg) / "assistlexflow";
    }
    if (const char * home = std::getenv("HOME"); home && home[0]) {
        return std::filesystem::path(home) / ".cache" / "assistlexflow";
    }
#endif
    return std::filesystem::temp_directory_path() / "assistlexflow";
}

std::filesystem::path default_model_cache_dir() {
    return default_cache_root() / "models";
}

std::filesystem::path default_runtime_dir(std::string_view version) {
    const std::string ver = version.empty() ? std::string("1.1.0-beta") : std::string(version);
    return default_cache_root() / "runtime" / safe_segment(ver);
}

std::optional<CatalogEntry> find_catalog_entry(
    std::string_view kind,
    std::string_view name_or_family,
    std::string_view quant
) {
    const std::string raw = load_catalog_json();
    const json payload = json::parse(raw, nullptr, false);
    if (payload.is_discarded() || !payload.is_object()) {
        return std::nullopt;
    }
    const auto it = payload.find("models");
    if (it == payload.end() || !it->is_array()) {
        return std::nullopt;
    }

    const std::string k_key = to_lower(trim(kind));
    const std::string n_key = to_lower(trim(name_or_family));
    const std::string q_key = to_lower(trim(quant));

    for (const auto & item : *it) {
        if (!item.is_object()) continue;
        const std::string ik = to_lower(item.value("kind", "llm"));
        const std::string iname = to_lower(item.value("name", ""));
        const std::string ifam = to_lower(item.value("family", ""));
        const std::string iquant = to_lower(item.value("quant", ""));
        if (!k_key.empty() && ik != k_key) continue;
        if (iname != n_key && ifam != n_key) continue;
        if (!q_key.empty() && iquant != q_key) continue;

        CatalogEntry e;
        e.kind = ik;
        e.name = item.value("name", item.value("family", ""));
        e.family = item.value("family", e.name);
        e.quant = item.value("quant", "");
        e.filename = item.value("filename", "");
        e.url = item.value("url", "");
        e.sha256 = to_lower(item.value("sha256", ""));
        e.min_vram_mb = item.value("min_vram_mb", 0u);
        e.min_ram_mb = item.value("min_ram_mb", 0u);
        e.estimated_vram_mb = item.value("estimated_vram_mb", e.min_vram_mb);
        e.estimated_ram_mb = item.value("estimated_ram_mb", e.min_ram_mb);
        e.max_context = item.value("max_context", item.value("recommended_context", 65536u));
        e.download_size_mb = item.value("download_size_mb", 0.0);
        if (e.filename.empty()) continue;
        return e;
    }
    return std::nullopt;
}

std::string compute_file_sha256(const std::filesystem::path & path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return {};
    Sha256 hasher;
    std::vector<std::uint8_t> buf(1024 * 1024);
    while (ifs) {
        ifs.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto got = static_cast<std::size_t>(ifs.gcount());
        if (got > 0) hasher.update(buf.data(), got);
    }
    return hasher.final_hex();
}

bool verify_file_sha256(const std::filesystem::path & path, std::string_view expected_hex) {
    const std::string exp = to_lower(trim(expected_hex));
    if (!valid_sha256_hex(exp)) return false;
    const std::string actual = compute_file_sha256(path);
    return !actual.empty() && actual == exp;
}

ModelManagerResult resolve_cached_model(
    std::string_view kind,
    std::string_view name_or_family,
    std::string_view quant,
    const std::filesystem::path & cache_dir,
    bool verify
) {
    if (name_or_family.empty()) {
        return {ModelManagerError::InvalidArg, "model name/family must not be empty", {}};
    }
    const auto entry = find_catalog_entry(kind, name_or_family, quant);
    if (!entry.has_value()) {
        return {ModelManagerError::NotFound, "model not found in catalog", {}};
    }
    const auto root = resolve_cache_root(cache_dir);
    const auto dest = safe_model_dest(root, *entry);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(dest, ec)) {
        return {ModelManagerError::NotFound, "model not present in local cache", {}};
    }
    if (!entry->sha256.empty()) {
        if (!verify && verified_sidecar_matches(dest, entry->sha256)) {
            return {ModelManagerError::Ok, "", dest};
        }
        if (!verify_file_sha256(dest, entry->sha256)) {
            remove_verified_sidecar(dest);
            return {ModelManagerError::Checksum, "cached model SHA-256 mismatch: " + dest.string(), {}};
        }
        write_verified_sidecar(dest, entry->sha256);
    }
    return {ModelManagerError::Ok, "", dest};
}

ModelManagerResult download_model(
    std::string_view kind,
    std::string_view name_or_family,
    std::string_view quant,
    const std::filesystem::path & cache_dir,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress
) {
#ifndef ALF_ENABLE_MODEL_DOWNLOAD
    (void)kind; (void)name_or_family; (void)quant; (void)cache_dir; (void)cancel_flag; (void)on_progress;
    return {ModelManagerError::Unsupported, "built with ALF_ENABLE_MODEL_DOWNLOAD=OFF", {}};
#else
    if (name_or_family.empty()) {
        return {ModelManagerError::InvalidArg, "model name/family must not be empty", {}};
    }
    if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
        return {ModelManagerError::Cancelled, "download cancelled", {}};
    }
    const auto entry = find_catalog_entry(kind, name_or_family, quant);
    if (!entry.has_value()) {
        return {ModelManagerError::NotFound, "model not found in catalog", {}};
    }
    if (entry->url.empty()) {
        return {ModelManagerError::InvalidArg, "catalog entry has no download URL", {}};
    }

    const auto root = resolve_cache_root(cache_dir);
    const auto dest = safe_model_dest(root, *entry);
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
    if (ec) {
        return {ModelManagerError::Io, "failed to create cache directory: " + ec.message(), {}};
    }

    const auto lock_path = std::filesystem::path(dest.string() + ".lock");
    FileLock guard(lock_path);

    // Re-check cache after acquiring lock (use sidecar fast path)
    if (std::filesystem::is_regular_file(dest, ec)) {
        if (entry->sha256.empty() || verified_sidecar_matches(dest, entry->sha256)) {
            return {ModelManagerError::Ok, "", dest};
        }
        if (verify_file_sha256(dest, entry->sha256)) {
            write_verified_sidecar(dest, entry->sha256);
            return {ModelManagerError::Ok, "", dest};
        }
        remove_verified_sidecar(dest);
        std::filesystem::remove(dest, ec);
    }

    const auto part_path = std::filesystem::path(dest.string() + ".part");
    std::uint64_t resume_from = 0;
    if (std::filesystem::is_regular_file(part_path, ec)) {
        resume_from = static_cast<std::uint64_t>(std::filesystem::file_size(part_path, ec));
    }

    if (entry->download_size_mb > 0.0) {
        const std::uint64_t est_bytes = static_cast<std::uint64_t>(entry->download_size_mb * 1024.0 * 1024.0);
        const std::uint64_t needed = (est_bytes > resume_from) ? (est_bytes - resume_from) : 0;
        std::string space_err;
        if (!check_free_space(dest.parent_path(), needed, space_err)) {
            return {ModelManagerError::Io, space_err, {}};
        }
    }

    auto dl_res = http_download_to_file(entry->url, part_path, resume_from, cancel_flag, on_progress);
    if (!dl_res.ok()) {
        return dl_res;
    }

    if (!entry->sha256.empty()) {
        if (!verify_file_sha256(part_path, entry->sha256)) {
            std::filesystem::remove(part_path, ec);
            return {ModelManagerError::Checksum, "downloaded model SHA-256 verification failed", {}};
        }
    }

    std::filesystem::rename(part_path, dest, ec);
    if (ec) {
        // Windows rename does not overwrite existing files.
        std::filesystem::remove(dest, ec);
        ec.clear();
        std::filesystem::rename(part_path, dest, ec);
        if (ec) {
            return {ModelManagerError::Io, "failed to move verified model into cache: " + ec.message(), {}};
        }
    }
    if (!entry->sha256.empty()) {
        write_verified_sidecar(dest, entry->sha256);
    }
    return {ModelManagerError::Ok, "", dest};
#endif
}

ModelManagerResult delete_cached_model(
    std::string_view kind,
    std::string_view name_or_family,
    std::string_view quant,
    const std::filesystem::path & cache_dir
) {
    const auto entry = find_catalog_entry(kind, name_or_family, quant);
    if (!entry.has_value()) {
        return {ModelManagerError::NotFound, "model not found in catalog", {}};
    }
    const auto root = resolve_cache_root(cache_dir);
    const auto dest = safe_model_dest(root, *entry);
    std::error_code ec;
    bool removed = false;
    if (std::filesystem::exists(dest, ec)) {
        removed |= std::filesystem::remove(dest, ec);
    }
    remove_verified_sidecar(dest);
    const auto part_path = std::filesystem::path(dest.string() + ".part");
    if (std::filesystem::exists(part_path, ec)) {
        removed |= std::filesystem::remove(part_path, ec);
    }
    if (!removed) {
        return {ModelManagerError::NotFound, "cached model not found", {}};
    }
    return {ModelManagerError::Ok, "", dest};
}

bool extract_tar_gz(
    const std::filesystem::path & archive,
    const std::filesystem::path & staging,
    std::string & err_msg
) {
#if defined(_WIN32)
    std::wstring cmd =
        L"tar.exe -xzf \"" + archive.wstring() + L"\" -C \"" + staging.wstring() +
        L"\" --strip-components=1 package/bin";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            nullptr,
            cmd.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi)) {
        err_msg = "failed to execute tar.exe to extract llama-server runtime archive";
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (exit_code != 0) {
        err_msg = "tar.exe failed to extract llama-server runtime archive (exit " +
                  std::to_string(exit_code) + ")";
        return false;
    }
    return true;
#else
    const pid_t pid = ::fork();
    if (pid < 0) {
        err_msg = "fork failed while executing tar";
        return false;
    }
    if (pid == 0) {
        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::close(devnull);
        }
        const std::string arch_s = archive.string();
        const std::string stage_s = staging.string();
        char * const argv[] = {
            const_cast<char *>("tar"),
            const_cast<char *>("-xzf"),
            const_cast<char *>(arch_s.c_str()),
            const_cast<char *>("-C"),
            const_cast<char *>(stage_s.c_str()),
            const_cast<char *>("--strip-components=1"),
            const_cast<char *>("package/bin"),
            const_cast<char *>("package/lib"),
            nullptr,
        };
        ::execvp("tar", argv);
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            err_msg = "waitpid failed while waiting for tar";
            return false;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        err_msg = "failed to extract llama-server runtime archive";
        return false;
    }
    return true;
#endif
}

ModelManagerResult ensure_llama_server_runtime(
    std::string_view version,
    const std::filesystem::path & cache_dir,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress
) {
#ifndef ALF_ENABLE_MODEL_DOWNLOAD
    (void)version; (void)cache_dir; (void)cancel_flag; (void)on_progress;
    return {ModelManagerError::Unsupported, "built with ALF_ENABLE_MODEL_DOWNLOAD=OFF", {}};
#else
    if (cancel_flag && cancel_flag->load(std::memory_order_relaxed)) {
        return {ModelManagerError::Cancelled, "runtime download cancelled", {}};
    }
    const std::string ver = version.empty() ? std::string("1.1.0-beta") : std::string(version);
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    const std::string pkg = "assistlexflow-win32-x64";
    const std::string bin_name = "llama-server.exe";
#elif defined(__linux__) && defined(__x86_64__)
    const std::string pkg = "assistlexflow-linux-x64";
    const std::string bin_name = "llama-server";
#elif defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    const std::string pkg = "assistlexflow-darwin-arm64";
    const std::string bin_name = "llama-server";
#else
    return {ModelManagerError::Unsupported, "no prebuilt llama-server runtime is published for this platform", {}};
#endif
    const std::filesystem::path dest = cache_dir.empty()
        ? default_runtime_dir(ver)
        : (cache_dir / "runtime" / safe_segment(ver));
    const std::filesystem::path final_bin = dest / "bin" / bin_name;
    std::error_code ec;
    if (std::filesystem::is_regular_file(final_bin, ec)) {
        return {ModelManagerError::Ok, "", final_bin};
    }

    const std::filesystem::path parent = dest.parent_path();
    std::filesystem::create_directories(parent, ec);
    if (ec) {
        return {ModelManagerError::Io, "failed to create runtime cache dir: " + ec.message(), {}};
    }
    FileLock guard(parent / (safe_segment(ver) + ".lock"));
    if (std::filesystem::is_regular_file(final_bin, ec)) {
        return {ModelManagerError::Ok, "", final_bin};
    }

    const std::filesystem::path staging = parent / (safe_segment(ver) + ".tmp");
    std::filesystem::remove_all(staging, ec);
    ec.clear();
    std::filesystem::create_directories(staging, ec);
    if (ec) {
        return {ModelManagerError::Io, "failed to create runtime staging dir: " + ec.message(), {}};
    }
    const std::filesystem::path archive = staging / "runtime.tgz.part";
    const std::string url = "https://registry.npmjs.org/@tahsincr/" + pkg + "/-/" + pkg + "-" + ver + ".tgz";

    auto dl = http_download_to_file(url, archive, 0, cancel_flag, on_progress);
    if (!dl.ok()) {
        std::filesystem::remove_all(staging, ec);
        return dl;
    }

    std::string tar_err;
    const bool extracted = extract_tar_gz(archive, staging, tar_err);
    std::filesystem::remove(archive, ec);
    if (!extracted) {
        std::filesystem::remove_all(staging, ec);
        return {ModelManagerError::Io, tar_err, {}};
    }

    const std::filesystem::path staged_bin = staging / "bin" / bin_name;
    if (!std::filesystem::is_regular_file(staged_bin, ec)) {
        std::filesystem::remove_all(staging, ec);
        return {ModelManagerError::NotFound, "llama-server binary missing from downloaded runtime archive", {}};
    }
#ifndef _WIN32
    std::filesystem::permissions(
        staged_bin,
        std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
        std::filesystem::perm_options::add,
        ec
    );
#endif
    if (std::filesystem::exists(dest, ec)) {
        std::filesystem::remove_all(dest, ec);
        ec.clear();
    }
    std::filesystem::rename(staging, dest, ec);
    if (ec) {
        std::filesystem::remove_all(staging, ec);
        return {ModelManagerError::Io, "failed to finalize runtime cache dir: " + ec.message(), {}};
    }
    return {ModelManagerError::Ok, "", final_bin};
#endif
}

}  // namespace assistlexflow
