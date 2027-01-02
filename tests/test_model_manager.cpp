#include "assistlexflow/assistlexflow.h"
#include "assistlexflow/model_manager.hpp"
#include "assistlexflow/system.hpp"
#include "http_downloader.hpp"
#include "test_harness.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

namespace {

void set_env_var(const char * key, const char * val) {
#ifdef _WIN32
    _putenv_s(key, val ? val : "");
#else
    if (val) setenv(key, val, 1);
    else unsetenv(key);
#endif
}

void check(bool cond, const char * msg) {
    if (!cond) {
        std::cerr << "FAIL [model_manager]: " << msg << "\n";
        std::exit(1);
    }
}

std::filesystem::path make_temp_dir(const char * tag) {
    auto p = std::filesystem::temp_directory_path() /
             (std::string("alf_mm_test_") + tag + "_" + std::to_string(std::rand()));
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);
    return p;
}

}  // namespace

ALF_TEST(model_manager_catalog_sha256_download_and_budgets) {
    // 1. Embedded catalog v2 check
    char * json_ptr = nullptr;
    size_t json_len = 0;
    check(alf_catalog_get_json(&json_ptr, &json_len) == ALF_OK, "alf_catalog_get_json failed");
    check(json_ptr != nullptr && json_len > 100, "catalog JSON empty");
    auto cat = nlohmann::json::parse(std::string_view(json_ptr, json_len), nullptr, false);
    alf_string_free(json_ptr);
    check(!cat.is_discarded(), "catalog JSON invalid");
    check(cat.value("schema_version", 0) == 2, "expected schema_version == 2");
    check(cat["models"].is_array() && cat["models"].size() >= 100, "catalog models count too low");

    bool found_qwen = false, found_gemma = false, found_nemotron = false;
    for (const auto & m : cat["models"]) {
        check(m.contains("languages") && m.contains("capabilities") &&
              m.contains("estimated_vram_mb") && m.contains("max_context"),
              "catalog v2 fields missing");
        const std::string kind = m.value("kind", "llm");
        const std::string fam = m.value("family", "");
        if (kind == "llm" && fam == "qwen3.5-2b-mtp") {
            check(m["max_context"] == 262144, "qwen3.5-2b-mtp max_context mismatch");
            check(m["capabilities"]["mtp"] == true, "qwen3.5-2b-mtp mtp flag mismatch");
            found_qwen = true;
        } else if (kind == "llm" && fam == "gemma-4-e4b") {
            check(m["max_context"] == 131072, "gemma-4-e4b max_context mismatch");
            found_gemma = true;
        } else if (kind == "llm" && fam == "nemotron-3.5-bolt-e4b") {
            check(m["max_context"] == 65536, "nemotron-3.5-bolt-e4b max_context mismatch");
            found_nemotron = true;
        }
    }
    check(found_qwen && found_gemma && found_nemotron, "missing expected model families");

    // 2. NIST SHA-256 test vector ("abc")
    auto tmp = make_temp_dir("sha");
    auto abc_file = tmp / "abc.bin";
    {
        std::ofstream ofs(abc_file, std::ios::binary);
        ofs << "abc";
    }
    const char * nist_abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    check(alf_model_verify_sha256(abc_file.string().c_str(), nist_abc) == ALF_OK, "NIST SHA-256 failed");
    check(alf_model_verify_sha256(abc_file.string().c_str(),
          "0000000000000000000000000000000000000000000000000000000000000000") == ALF_ERR_CHECKSUM,
          "bad SHA-256 should return ALF_ERR_CHECKSUM");

    // 3. Default cache root / models dir / runtime dir check
    char root_buf[512]{};
    char cache_buf[512]{};
    char rt_buf[512]{};
    check(alf_model_default_cache_root(root_buf, sizeof(root_buf)) == ALF_OK && root_buf[0] != '\0',
          "alf_model_default_cache_root failed");
    check(alf_model_default_cache_dir(cache_buf, sizeof(cache_buf)) == ALF_OK && cache_buf[0] != '\0',
          "alf_model_default_cache_dir failed");
    check(alf_runtime_default_dir("2.0.0", rt_buf, sizeof(rt_buf)) == ALF_OK &&
          std::string(rt_buf).find("runtime") != std::string::npos,
          "alf_runtime_default_dir failed");
    check(std::filesystem::path(cache_buf).filename() == "models",
          "default_model_cache_dir should end in models");

    // 4. Local mock HTTP download + progress + SHA-256 + delete
    const std::string payload = "assistlexflow-mock-model-payload-1234567890";
    auto expected_path = tmp / "payload.bin";
    {
        std::ofstream ofs(expected_path, std::ios::binary);
        ofs << payload;
    }
    const std::string expected_sha = assistlexflow::compute_file_sha256(expected_path);

    httplib::Server svr;
    svr.Get("/model.gguf", [&payload](const httplib::Request & req, httplib::Response & res) {
        if (req.has_header("Range")) {
            res.status = 206;
            res.set_header("Content-Range", "bytes 0-" + std::to_string(payload.size() - 1) + "/" + std::to_string(payload.size()));
        } else {
            res.status = 200;
        }
        res.set_content(payload, "application/octet-stream");
    });
    const int port = svr.bind_to_any_port("127.0.0.1");
    ALF_CHECK(port > 0);
    std::thread th([&svr]() { svr.listen_after_bind(); });

    auto custom_cat = tmp / "catalog.json";
    {
        nlohmann::json j = {
            {"schema_version", 2},
            {"models", nlohmann::json::array({{
                {"kind", "llm"},
                {"name", "mock-llm"},
                {"family", "mock-llm"},
                {"quant", "q4_k_m"},
                {"filename", "mock-llm.gguf"},
                {"url", "http://127.0.0.1:" + std::to_string(port) + "/model.gguf"},
                {"sha256", expected_sha},
                {"min_vram_mb", 1024},
                {"min_ram_mb", 2048},
            }})}
        };
        std::ofstream ofs(custom_cat);
        ofs << j.dump();
    }
    set_env_var("ASSISTLEXFLOW_CATALOG_PATH", custom_cat.string().c_str());

    auto cache_dir = tmp / "cache";
    std::atomic<uint64_t> max_seen{0};
    auto prog_cb = [](uint64_t dl, uint64_t, void * ud) -> int {
        auto * m = static_cast<std::atomic<uint64_t> *>(ud);
        if (dl > m->load()) m->store(dl);
        return 0;
    };
    char out_path[512]{};
    const auto dl_rc = alf_model_download(
        "llm", "mock-llm", "q4_k_m", cache_dir.string().c_str(),
        nullptr, prog_cb, &max_seen, out_path, sizeof(out_path));
    check(dl_rc == ALF_OK, alf_last_error());
    check(std::filesystem::is_regular_file(out_path), "downloaded file missing");
    check(alf_model_resolve_cached("llm", "mock-llm", "q4_k_m", cache_dir.string().c_str(),
          0, out_path, sizeof(out_path)) == ALF_OK, "resolve_cached (sidecar) failed");
    // Ensure .verified sidecar was written and verify=1 catches tampering.
    const std::string sidecar = std::string(out_path) + ".verified";
    check(std::filesystem::is_regular_file(sidecar),
          ".verified sidecar missing after download");
    {
        std::ofstream tamper(out_path, std::ios::binary | std::ios::trunc);
        tamper << "corrupted-payload-0000000000000000000000";
    }
    check(alf_model_resolve_cached("llm", "mock-llm", "q4_k_m", cache_dir.string().c_str(),
          1, out_path, sizeof(out_path)) == ALF_ERR_CHECKSUM,
          "verify=1 should detect tampered cached model");
    check(!std::filesystem::is_regular_file(sidecar),
          "stale .verified sidecar should be removed on checksum mismatch");

    // 4b. Collision-free bucket paths for models sharing identical filename.
    {
        auto c2 = tmp / "collision_cat.json";
        nlohmann::json j = {
            {"schema_version", 2},
            {"models", nlohmann::json::array({
                {{"kind", "llm"}, {"name", "model-a"}, {"family", "model-a"}, {"quant", "q4"}, {"filename", "shared.gguf"}, {"url", "http://127.0.0.1:" + std::to_string(port) + "/model.gguf"}, {"sha256", expected_sha}},
                {{"kind", "llm"}, {"name", "model-b"}, {"family", "model-b"}, {"quant", "q4"}, {"filename", "shared.gguf"}, {"url", "http://127.0.0.1:" + std::to_string(port) + "/model.gguf"}, {"sha256", expected_sha}}
            })}
        };
        {
            std::ofstream ofs(c2);
            ofs << j.dump();
        }
        set_env_var("ASSISTLEXFLOW_CATALOG_PATH", c2.string().c_str());
        char pa[512]{}, pb[512]{};
        check(alf_model_download("llm", "model-a", "q4", (tmp / "col").string().c_str(), nullptr, nullptr, nullptr, pa, sizeof(pa)) == ALF_OK, alf_last_error());
        check(alf_model_download("llm", "model-b", "q4", (tmp / "col").string().c_str(), nullptr, nullptr, nullptr, pb, sizeof(pb)) == ALF_OK, alf_last_error());
        check(std::string(pa) != std::string(pb), "duplicate filenames must resolve to distinct cache paths");
        set_env_var("ASSISTLEXFLOW_CATALOG_PATH", custom_cat.string().c_str());
    }

    // 5. Cancel token test
    alf_cancel_token_t * tok = alf_cancel_token_create();
    alf_cancel_token_cancel(tok);
    check(alf_cancel_token_is_cancelled(tok) == 1, "cancel token flag not set");
    check(alf_model_download("llm", "mock-llm", "q4_k_m", (tmp / "cache2").string().c_str(),
          tok, nullptr, nullptr, out_path, sizeof(out_path)) == ALF_ERR_CANCELLED,
          "expected ALF_ERR_CANCELLED");
    alf_cancel_token_free(tok);

    // 6. Delete cached model
    check(alf_model_delete("llm", "mock-llm", "q4_k_m", cache_dir.string().c_str()) == ALF_OK,
          "alf_model_delete failed");
    check(alf_model_resolve_cached("llm", "mock-llm", "q4_k_m", cache_dir.string().c_str(),
          0, out_path, sizeof(out_path)) == ALF_ERR_NOT_FOUND, "deleted model should not resolve");

    set_env_var("ASSISTLEXFLOW_CATALOG_PATH", nullptr);
    svr.stop();
    if (th.joinable()) th.join();

    // 7. Resource planning caps (max_vram_mb, max_threads, backend, device_index)
    assistlexflow::HardwareProfile hw;
    hw.cuda_available = true;
    hw.vram_total_mb = 12288;
    hw.vram_free_mb = 12288;
    hw.cpu_cores = 16;
    assistlexflow::LocalServerConfig cfg;
    cfg.max_threads = 3;
    cfg.max_vram_mb = 4096;
    cfg.backend = assistlexflow::ServerBackendMode::Vulkan;
    cfg.device_index = 2;
    auto planned = assistlexflow::plan_server_config(hw, cfg, 3ULL * 1024ULL * 1024ULL * 1024ULL);
    check(planned.threads.has_value() && *planned.threads <= 3u, "max_threads cap not honored");
    check(planned.device.has_value() && *planned.device == "Vulkan2", "backend/device_index not honored");
    check(planned.n_gpu_layers.has_value() && *planned.n_gpu_layers == "auto", "max_vram_mb should trigger auto offload");

    // 8. Bundled GGML plugin inspection handles multi-ISA & ../lib layouts and avoids absent CUDA plugin.
    {
        auto bin_dir = tmp / "fake_rt" / "bin";
        auto lib_dir = tmp / "fake_rt" / "lib";
        std::filesystem::create_directories(bin_dir);
        std::filesystem::create_directories(lib_dir);
        auto srv = bin_dir / "llama-server";
        { std::ofstream(srv) << ""; }
        { std::ofstream(bin_dir / "libggml-cpu-haswell.so") << ""; }
        { std::ofstream(lib_dir / "libggml-vulkan.so.0") << ""; }
        assistlexflow::HardwareProfile h;
        h.cuda_available = true;
        h.vulkan_available = true;
        h.vram_total_mb = 8192;
        h.vram_free_mb = 8192;
        h.cpu_cores = 8;
        assistlexflow::LocalServerConfig sc;
        sc.server = srv;
        sc.backend = assistlexflow::ServerBackendMode::Auto;
        auto pl = assistlexflow::plan_server_config(h, sc, 1024ULL * 1024ULL * 1024ULL);
        check(pl.device.has_value() && *pl.device == "Vulkan0",
              "plan_server_config must detect multi-ISA/lib plugins and prefer bundled Vulkan over absent CUDA");
    }

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
}

ALF_TEST(http_downloader_parallel_resume_fallback_and_scaling) {
    using namespace assistlexflow::detail;

    // 1. Dynamic hardware & multi-download concurrency scaling
    {
        const auto single_large = plan_download_profile(256ULL * 1024ULL * 1024ULL, 1);
        const auto quad_large = plan_download_profile(256ULL * 1024ULL * 1024ULL, 4);
        const auto small_file = plan_download_profile(1ULL * 1024ULL * 1024ULL, 1);
        check(single_large.connections >= 2, "large single download should use >= 2 connections");
        check(quad_large.connections <= single_large.connections,
              "multi-download concurrency must scale down per-file connections");
        check(quad_large.connections * 4 <= quad_large.total_connection_budget + 3,
              "multi-download total connections must respect process budget");
        check(small_file.connections == 1, "small file below threshold must use 1 connection");
    }

    auto tmp = make_temp_dir("parallel_dl");

    // Generate deterministic 512 KiB non-repeating binary payload
    constexpr std::size_t kPayloadSize = 512 * 1024;
    std::string big_payload(kPayloadSize, '\0');
    for (std::size_t i = 0; i < kPayloadSize; ++i) {
        big_payload[i] = static_cast<char>((i * 131u + (i >> 8) * 17u + 37u) & 0xffu);
    }
    const auto ref_path = tmp / "ref.bin";
    {
        std::ofstream ofs(ref_path, std::ios::binary);
        ofs.write(big_payload.data(), static_cast<std::streamsize>(big_payload.size()));
    }
    const std::string ref_sha = assistlexflow::compute_file_sha256(ref_path);

    auto serve_ranged = [&](const httplib::Request & req, httplib::Response & res, bool slow_chunks) {
        res.set_header("Accept-Ranges", "bytes");
        res.set_header("ETag", "\"alf-test-etag-v1\"");
        if (slow_chunks) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        res.status = req.has_header("Range") ? 206 : 200;
        // cpp-httplib automatically serves HEAD and slices Range requests out of full res.body.
        res.set_content(big_payload, "application/octet-stream");
    };

    httplib::Server svr;
    svr.Get("/big.gguf", [&](const httplib::Request & req, httplib::Response & res) {
        serve_ranged(req, res, false);
    });
    svr.Get("/slow.gguf", [&](const httplib::Request & req, httplib::Response & res) {
        serve_ranged(req, res, true);
    });
    // Server that refuses HEAD and streams chunked 200 OK ignoring Range
    svr.Get("/norange.gguf", [&](const httplib::Request & req, httplib::Response & res) {
        if (req.method == "HEAD") {
            res.status = 405;
            return;
        }
        res.status = 200;
        res.set_chunked_content_provider("application/octet-stream",
            [&big_payload](std::size_t offset, httplib::DataSink & sink) {
                if (offset >= big_payload.size()) {
                    sink.done();
                    return true;
                }
                const std::size_t n = std::min<std::size_t>(16384, big_payload.size() - offset);
                sink.write(big_payload.data() + offset, n);
                return true;
            });
    });
    // Redirect with HTML body + transient 503 retry recovery
    std::atomic<int> flaky_hits{0};
    svr.Get("/redir.gguf", [](const httplib::Request &, httplib::Response & res) {
        res.status = 302;
        res.set_header("Location", "/flaky.gguf");
        res.set_content("<html><body>Moved to /flaky.gguf</body></html>", "text/html");
    });
    svr.Get("/flaky.gguf", [&](const httplib::Request & req, httplib::Response & res) {
        if (req.method == "GET" && req.has_header("Range") &&
            req.get_header_value("Range") != "bytes=0-0") {
            if (flaky_hits.fetch_add(1) == 0) {
                res.status = 503;
                return;
            }
        }
        serve_ranged(req, res, false);
    });

    const int port = svr.bind_to_any_port("127.0.0.1");
    ALF_CHECK(port > 0);
    std::thread th([&svr]() { svr.listen_after_bind(); });
    const std::string base = "http://127.0.0.1:" + std::to_string(port);

    HttpDownloadOptions opts;
    opts.min_parallel_bytes = 64 * 1024;
    opts.min_chunk_bytes = 16 * 1024;
    opts.max_connections = 4;

    // 2. Parallel multi-chunk download + monotonic progress + SHA-256 verification
    {
        const auto part = tmp / "parallel.part";
        std::uint64_t prev_dl = 0;
        std::uint64_t final_dl = 0;
        bool monotonic = true;
        auto res = http_download_file(base + "/big.gguf", part, opts, nullptr,
            [&](std::uint64_t dl, std::uint64_t) -> bool {
                if (dl < prev_dl) monotonic = false;
                prev_dl = dl;
                final_dl = dl;
                return true;
            });
        check(res.ok(), res.message.c_str());
        check(res.used_parallel, "expected parallel download for 512 KiB payload");
        check(res.connections_used >= 2, "expected >= 2 parallel connections");
        check(monotonic && final_dl == kPayloadSize, "progress must be monotonic and reach total_bytes");
        check(assistlexflow::compute_file_sha256(part) == ref_sha, "parallel downloaded SHA-256 mismatch");
        check(!std::filesystem::exists(part.string() + ".meta"), ".part.meta must be removed on completion");
    }

    // 3. Mid-download cancellation + resumable .part.meta continuation
    {
        const auto part = tmp / "resumable.part";
        std::atomic<bool> cancel{false};
        auto c_res = http_download_file(base + "/slow.gguf", part, opts, &cancel,
            [&](std::uint64_t dl, std::uint64_t) -> bool {
                if (dl >= 64 * 1024) {
                    cancel.store(true);
                    return false;
                }
                return true;
            });
        check(c_res.status == HttpDownloadStatus::Cancelled, "expected Cancelled mid-download");
        check(std::filesystem::is_regular_file(part.string() + ".meta"),
              ".part.meta must be persisted on mid-download cancel");

        auto r_res = http_download_file(base + "/slow.gguf", part, opts, nullptr, {});
        check(r_res.ok(), r_res.message.c_str());
        check(r_res.resumed, "expected second download to resume from .part.meta");
        check(assistlexflow::compute_file_sha256(part) == ref_sha, "resumed parallel SHA-256 mismatch");
        check(!std::filesystem::exists(part.string() + ".meta"), ".part.meta must be removed after resume");
    }

    // 4. Fallback to single-stream when server ignores Range (200 OK)
    {
        const auto part = tmp / "norange.part";
        auto res = http_download_file(base + "/norange.gguf", part, opts, nullptr, {});
        check(res.ok(), res.message.c_str());
        check(!res.used_parallel, "server returning 200 OK must fall back to single-stream");
        check(assistlexflow::compute_file_sha256(part) == ref_sha, "fallback single-stream SHA-256 mismatch");
    }

    // 5. 302 Redirect resolution + transient 503 retry recovery
    {
        const auto part = tmp / "redir.part";
        auto res = http_download_file(base + "/redir.gguf", part, opts, nullptr, {});
        check(res.ok(), res.message.c_str());
        check(assistlexflow::compute_file_sha256(part) == ref_sha, "redirect+retry SHA-256 mismatch");
    }

    // 6. Concurrent multi-file downloads (2 simultaneous transfers)
    {
        const auto p1 = tmp / "conc1.part";
        const auto p2 = tmp / "conc2.part";
        HttpDownloadResult r1, r2;
        std::thread t1([&]() { r1 = http_download_file(base + "/slow.gguf", p1, opts, nullptr, {}); });
        std::thread t2([&]() { r2 = http_download_file(base + "/slow.gguf", p2, opts, nullptr, {}); });
        t1.join();
        t2.join();
        check(r1.ok() && r2.ok(), "concurrent downloads both must succeed");
        check(assistlexflow::compute_file_sha256(p1) == ref_sha, "concurrent #1 SHA-256 mismatch");
        check(assistlexflow::compute_file_sha256(p2) == ref_sha, "concurrent #2 SHA-256 mismatch");
        check(active_download_count() == 0, "active_download_count must return to 0");
    }

    svr.stop();
    if (th.joinable()) th.join();

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
}

ALF_TEST(model_manager_offline_cache_and_checksum) {
    const auto root = make_temp_dir("offline");
    const auto model = root / "llm" / "fixture" / "fixture.gguf";
    std::filesystem::create_directories(model.parent_path());
    std::ofstream(model) << "cached fixture";
    const auto catalog = root / "catalog.json";
    const auto sha = assistlexflow::compute_file_sha256(model);
    std::ofstream(catalog) << nlohmann::json{
        {"schema_version", 2},
        {"models", {{{"name", "fixture"}, {"family", "fixture"}, {"kind", "llm"},
                     {"quant", "q4"}, {"filename", "fixture.gguf"}, {"sha256", sha}}}}
    };
    const auto * old = std::getenv("ASSISTLEXFLOW_CATALOG_PATH");
    const std::string saved = old ? old : "";
    set_env_var("ASSISTLEXFLOW_CATALOG_PATH", catalog.string().c_str());
    char path[2048]{};
    const auto resolve = [&](int verify) {
        return alf_model_resolve_cached("llm", "fixture", "q4", root.string().c_str(), verify, path, sizeof(path));
    };
    const auto first = resolve(1);
    const auto cached = resolve(0);
    std::ofstream(model) << "modified";
    const auto corrupted = resolve(1);
    set_env_var("ASSISTLEXFLOW_CATALOG_PATH", saved.empty() ? nullptr : saved.c_str());
    std::filesystem::remove_all(root);
    ALF_CHECK_EQ(first, ALF_OK);
    ALF_CHECK_EQ(cached, ALF_OK);
    ALF_CHECK_EQ(corrupted, ALF_ERR_CHECKSUM);
    ALF_CHECK_EQ(path[0], '\0');
}

ALF_TEST(model_manager_cached_catalog_lookup_and_multiblock_sha256) {
    // Repeated lookups on embedded catalog use indexed cache consistently
    const auto e1 = assistlexflow::find_catalog_entry("llm", "qwen3.5-2b-mtp", "");
    const auto e2 = assistlexflow::find_catalog_entry("LLM", "QWEN3.5-2B-MTP", "");
    ALF_CHECK(e1.has_value());
    ALF_CHECK(e2.has_value());
    ALF_CHECK_EQ(e1->filename, e2->filename);
    ALF_CHECK_EQ(e1->max_context, 262144u);

    // Multi-block (>64B) SHA-256 vector: 1000000 repetitions of 'a'
    // FIPS 180-4 known digest: cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0
    const auto tmp = make_temp_dir("sha_1m");
    const auto million_a = tmp / "million_a.bin";
    {
        std::ofstream ofs(million_a, std::ios::binary);
        const std::string chunk(10000, 'a');
        for (int i = 0; i < 100; ++i) {
            ofs.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        }
    }
    const std::string digest = assistlexflow::compute_file_sha256(million_a);
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    ALF_CHECK_EQ(
        digest,
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}
