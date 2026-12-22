#include "assistlexflow/assistlexflow.h"
#include "assistlexflow/model_manager.hpp"
#include "assistlexflow/system.hpp"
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

    // 3. Default cache dir check
    char cache_buf[512]{};
    check(alf_model_default_cache_dir(cache_buf, sizeof(cache_buf)) == ALF_OK && cache_buf[0] != '\0',
          "alf_model_default_cache_dir failed");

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
          out_path, sizeof(out_path)) == ALF_OK, "resolve_cached failed");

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
          out_path, sizeof(out_path)) == ALF_ERR_NOT_FOUND, "deleted model should not resolve");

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

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
}
