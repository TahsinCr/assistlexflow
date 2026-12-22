#include "assistlexflow/model_manager.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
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

std::filesystem::path safe_model_dest(
    const std::filesystem::path & cache_root,
    const CatalogEntry & entry
) {
    const std::filesystem::path fname = std::filesystem::path(entry.filename).filename();
    return cache_root / entry.kind / fname;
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

ModelManagerResult http_download_to_file(
    const std::string & url,
    const std::filesystem::path & part_path,
    std::uint64_t resume_from,
    const std::atomic<bool> * cancel_flag,
    const DownloadProgressFn & on_progress
) {
    ParsedUrl pu;
    if (!parse_url_win(url, pu)) {
        return {ModelManagerError::InvalidArg, "invalid download URL", {}};
    }
    HINTERNET hSession = WinHttpOpen(L"AssistLexFlow/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return {ModelManagerError::Network, "WinHttpOpen failed", {}};
    auto cleanup_session = [&]() { WinHttpCloseHandle(hSession); };

    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

    HINTERNET hConnect = WinHttpConnect(hSession, pu.host.c_str(), pu.port, 0);
    if (!hConnect) { cleanup_session(); return {ModelManagerError::Network, "WinHttpConnect failed", {}}; }
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pu.path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            pu.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        cleanup_session();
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
        return {ModelManagerError::Network, "WinHTTP request failed", {}};
    }

    DWORD status_code = 0;
    DWORD sc_size = sizeof(status_code);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_size, WINHTTP_NO_HEADER_INDEX);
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
        return {ModelManagerError::Network, "HTTP status " + std::to_string(status_code), {}};
    }

    const bool appending = (resume_from > 0 && status_code == 206);
    std::uint64_t content_len = 0;
    DWORD cl_buf_size = 64;
    wchar_t cl_buf[64]{};
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_buf_size, WINHTTP_NO_HEADER_INDEX)) {
        content_len = std::wcstoull(cl_buf, nullptr, 10);
    }
    const std::uint64_t total = appending ? (resume_from + content_len) : content_len;
    std::uint64_t downloaded = appending ? resume_from : 0;

    std::ofstream ofs(part_path, std::ios::binary | (appending ? std::ios::app : std::ios::trunc));
    if (!ofs) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        cleanup_session();
        return {ModelManagerError::Io, "failed to open temp file for writing", {}};
    }

    std::vector<char> buf(64 * 1024);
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
        if (on_progress && !on_progress(downloaded, total)) {
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            cleanup_session();
            return {ModelManagerError::Cancelled, "download cancelled by progress callback", {}};
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    cleanup_session();
    return {ModelManagerError::Ok, "", part_path};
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
constexpr int ALF_CURLOPT_WRITEFUNCTION = 20011;
constexpr int ALF_CURLOPT_USERAGENT = 10018;
constexpr int ALF_CURLOPT_FOLLOWLOCATION = 52;
constexpr int ALF_CURLOPT_FAILONERROR = 45;
constexpr int ALF_CURLOPT_NOPROGRESS = 43;
constexpr int ALF_CURLOPT_XFERINFOFUNCTION = 20219;
constexpr int ALF_CURLOPT_XFERINFODATA = 10057;
constexpr int ALF_CURLOPT_RESUME_FROM_LARGE = 30116;
constexpr int ALF_CURLOPT_CONNECTTIMEOUT = 78;
constexpr int ALF_CURLINFO_RESPONSE_CODE = 0x200002;
constexpr int ALF_CURLE_ABORTED_BY_CALLBACK = 42;
constexpr int ALF_CURLE_RANGE_ERROR = 33;

struct CurlTransferState {
    std::ofstream * ofs = nullptr;
    std::uint64_t resume_offset = 0;
    const std::atomic<bool> * cancel_flag = nullptr;
    const DownloadProgressFn * on_progress = nullptr;
    bool cancelled = false;
    bool io_error = false;
    std::uint64_t last_reported = 0;
};

size_t curl_write_cb(char * ptr, size_t size, size_t nmemb, void * userdata) {
    auto * st = static_cast<CurlTransferState *>(userdata);
    if (st->cancel_flag && st->cancel_flag->load(std::memory_order_relaxed)) {
        st->cancelled = true;
        return 0;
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
    if (st->on_progress && *st->on_progress) {
        const std::uint64_t cur = st->resume_offset + (dlnow > 0 ? static_cast<std::uint64_t>(dlnow) : 0);
        const std::uint64_t tot = (dltotal > 0) ? (st->resume_offset + static_cast<std::uint64_t>(dltotal)) : 0;
        if (cur != st->last_reported || (tot > 0 && cur == tot)) {
            st->last_reported = cur;
            if (!(*st->on_progress)(cur, tot)) {
                st->cancelled = true;
                return 1;
            }
        }
    }
    return 0;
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

    std::ofstream ofs(part_path, std::ios::binary | (resume_from > 0 ? std::ios::app : std::ios::trunc));
    if (!ofs) {
        return {ModelManagerError::Io, "failed to open temporary download file", {}};
    }

    CurlHandle * h = curl.easy_init();
    if (!h) {
        return {ModelManagerError::Network, "curl_easy_init failed", {}};
    }

    CurlTransferState st;
    st.ofs = &ofs;
    st.resume_offset = resume_from;
    st.cancel_flag = cancel_flag;
    st.on_progress = on_progress ? &on_progress : nullptr;

    curl.easy_setopt(h, ALF_CURLOPT_URL, url.c_str());
    curl.easy_setopt(h, ALF_CURLOPT_USERAGENT, "AssistLexFlow/1.1");
    curl.easy_setopt(h, ALF_CURLOPT_FOLLOWLOCATION, 1L);
    curl.easy_setopt(h, ALF_CURLOPT_FAILONERROR, 1L);
    curl.easy_setopt(h, ALF_CURLOPT_CONNECTTIMEOUT, 30L);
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
    curl.easy_cleanup(h);
    ofs.close();

    if (st.cancelled || rc == ALF_CURLE_ABORTED_BY_CALLBACK) {
        return {ModelManagerError::Cancelled, "download cancelled", {}};
    }
    if (st.io_error) {
        return {ModelManagerError::Io, "failed while writing downloaded bytes", {}};
    }
    if (rc == ALF_CURLE_RANGE_ERROR && resume_from > 0) {
        return {ModelManagerError::Ok, "", part_path};
    }
    if (rc != 0) {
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

std::filesystem::path default_model_cache_dir() {
    if (const char * env = std::getenv("ASSISTLEXFLOW_CACHE_DIR"); env && env[0]) {
        return std::filesystem::path(env);
    }
#if defined(_WIN32)
    if (const char * local = std::getenv("LOCALAPPDATA"); local && local[0]) {
        return std::filesystem::path(local) / "assistlexflow" / "models";
    }
    if (const char * home = std::getenv("USERPROFILE"); home && home[0]) {
        return std::filesystem::path(home) / ".cache" / "assistlexflow" / "models";
    }
#elif defined(__APPLE__)
    if (const char * home = std::getenv("HOME"); home && home[0]) {
        return std::filesystem::path(home) / "Library" / "Caches" / "assistlexflow" / "models";
    }
#else
    if (const char * xdg = std::getenv("XDG_CACHE_HOME"); xdg && xdg[0]) {
        return std::filesystem::path(xdg) / "assistlexflow" / "models";
    }
    if (const char * home = std::getenv("HOME"); home && home[0]) {
        return std::filesystem::path(home) / ".cache" / "assistlexflow" / "models";
    }
#endif
    return std::filesystem::temp_directory_path() / "assistlexflow" / "models";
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
    const std::filesystem::path & cache_dir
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
    for (const auto & cand : {root / std::filesystem::path(entry->filename).filename(), dest}) {
        if (std::filesystem::is_regular_file(cand, ec)) {
            if (!entry->sha256.empty() && !verify_file_sha256(cand, entry->sha256)) {
                return {ModelManagerError::Checksum, "cached model SHA-256 mismatch: " + cand.string(), {}};
            }
            return {ModelManagerError::Ok, "", cand};
        }
    }
    return {ModelManagerError::NotFound, "model not present in local cache", {}};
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

    // Re-check cache after acquiring lock
    if (std::filesystem::is_regular_file(dest, ec)) {
        if (entry->sha256.empty() || verify_file_sha256(dest, entry->sha256)) {
            return {ModelManagerError::Ok, "", dest};
        }
        std::filesystem::remove(dest, ec);
    }

    const auto part_path = std::filesystem::path(dest.string() + ".part");
    std::uint64_t resume_from = 0;
    if (std::filesystem::is_regular_file(part_path, ec)) {
        resume_from = std::filesystem::file_size(part_path, ec);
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
    for (const auto & cand : {dest, root / std::filesystem::path(entry->filename).filename()}) {
        if (std::filesystem::exists(cand, ec)) {
            removed |= std::filesystem::remove(cand, ec);
        }
    }
    const auto part_path = std::filesystem::path(dest.string() + ".part");
    if (std::filesystem::exists(part_path, ec)) {
        removed |= std::filesystem::remove(part_path, ec);
    }
    if (!removed) {
        return {ModelManagerError::NotFound, "cached model not found", {}};
    }
    return {ModelManagerError::Ok, "", dest};
}

}  // namespace assistlexflow
