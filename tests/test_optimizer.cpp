#include "test_harness.hpp"

#include "assistlexflow/optimizer.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <string>

using assistlexflow::OptimizationConfig;
using assistlexflow::RequestOptimizer;

namespace {

std::string make_tool_request(
    const std::string & content,
    const std::string & name = "lookup",
    const std::string & extra_json = ""
) {
    nlohmann::json req = {
        {"messages", {
            {
                {"role", "assistant"},
                {"tool_calls", {{
                    {"id", "call1"},
                    {"type", "function"},
                    {"function", {{"name", name}, {"arguments", "{}"}}},
                }}},
            },
            {
                {"role", "tool"},
                {"tool_call_id", "call1"},
                {"content", content},
            },
        }},
    };
    if (!extra_json.empty()) {
        req["messages"].push_back(nlohmann::json::parse(extra_json));
    }
    return req.dump();
}

}  // namespace

ALF_TEST(optimizer_preserves_other_literals_and_tool_values) {
    const std::string content = R"({ "text": " spaced \"quote\" ", "n": 1e-009, "keep": null })";
    std::string body = make_tool_request(content);
    body.pop_back();
    body += R"(, "temperature": 0.12345678901234567890})";

    OptimizationConfig cfg;
    cfg.compact_tools.insert("lookup");
    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(body);

    const std::string expected_inner = R"({"text":" spaced \"quote\" ","n":1e-009,"keep":null})";
    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.tool_outputs_compacted, 1u);
    ALF_CHECK(res.body.find("0.12345678901234567890") != std::string::npos);
    auto parsed = nlohmann::json::parse(res.body);
    ALF_CHECK_EQ(parsed["messages"][1]["content"].get<std::string>(), expected_inner);
    ALF_CHECK_EQ(nlohmann::json::parse(expected_inner), nlohmann::json::parse(content));
}

ALF_TEST(optimizer_default_and_unconfigured_tools_stay_unchanged) {
    const std::string content = R"({ "x": 1 })";
    const std::string body = make_tool_request(content);

    RequestOptimizer default_opt;
    ALF_CHECK(!default_opt.optimize(body).modified);
    ALF_CHECK_EQ(default_opt.optimize(body).body, body);

    OptimizationConfig other_cfg;
    other_cfg.compact_tools.insert("other");
    RequestOptimizer other_opt(other_cfg);
    ALF_CHECK(!other_opt.optimize(body).modified);
    ALF_CHECK_EQ(other_opt.optimize(body).body, body);
}

ALF_TEST(optimizer_preserves_user_message_with_identical_text) {
    const std::string content = R"({ "x": 1 })";
    const std::string body = make_tool_request(
        content, "lookup", nlohmann::json({{"role", "user"}, {"content", content}}).dump());

    OptimizationConfig cfg;
    cfg.compact_tools.insert("lookup");
    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(body);

    auto parsed = nlohmann::json::parse(res.body);
    ALF_CHECK_EQ(parsed["messages"][1]["content"].get<std::string>(), R"({"x":1})");
    ALF_CHECK_EQ(parsed["messages"][2]["content"].get<std::string>(), content);
}

ALF_TEST(optimizer_rejects_malformed_and_unmatched_inputs_safely) {
    OptimizationConfig cfg;
    cfg.compact_tools.insert("lookup");
    RequestOptimizer opt(cfg);

    const std::string bad_nan = make_tool_request(R"({ "x": NaN })");
    const std::string bad_dup = make_tool_request(R"({ "x": 1, "x": 2 })");
    std::string bad_id = make_tool_request(R"({ "x": 1 })");
    const auto pos = bad_id.find("call1", bad_id.find("\"tool\""));
    bad_id.replace(pos, 5, "other");
    const std::string bad_outer = R"({"messages": [})";
    const std::string outer_dup = R"({"messages": [], "messages": []})";

    for (const auto & sample : {bad_nan, bad_dup, bad_id, bad_outer, outer_dup}) {
        const auto res = opt.optimize(sample);
        ALF_CHECK(!res.modified);
        ALF_CHECK_EQ(res.body, sample);
    }
}

ALF_TEST(optimizer_handles_unicode_escapes_and_arrays) {
    const std::string content = R"([ "\u0130stanbul", { "text": "satır\nsonu" } ])";
    const std::string body = make_tool_request(content);

    OptimizationConfig cfg;
    cfg.compact_tools.insert("lookup");
    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(body);

    auto parsed = nlohmann::json::parse(res.body);
    ALF_CHECK_EQ(
        parsed["messages"][1]["content"].get<std::string>(),
        R"(["\u0130stanbul",{"text":"satır\nsonu"}])");
}

ALF_TEST(optimizer_deduplicates_older_identical_tool_outputs) {
    std::string items;
    for (int i = 0; i < 40; ++i) {
        if (i > 0) items += ", ";
        items += std::to_string(i);
    }
    const std::string big_json = R"({ "items": [ )" + items + R"( ], "status": "ok" })";
    nlohmann::json req = {
        {"messages", {
            {
                {"role", "assistant"},
                {"tool_calls", {{{"id", "c1"}, {"type", "function"}, {"function", {{"name", "read"}, {"arguments", "{}"}}}}}},
            },
            {{"role", "tool"}, {"tool_call_id", "c1"}, {"content", big_json}},
            {
                {"role", "assistant"},
                {"tool_calls", {{{"id", "c2"}, {"type", "function"}, {"function", {{"name", "read"}, {"arguments", "{}"}}}}}},
            },
            {{"role", "tool"}, {"tool_call_id", "c2"}, {"content", big_json}},
        }},
    };

    OptimizationConfig cfg;
    cfg.compact_all_tool_json = true;
    cfg.deduplicate_tool_outputs = true;
    cfg.dedup_min_bytes = 64;
    RequestOptimizer opt(cfg);

    const auto res = opt.optimize(req.dump());
    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.tool_outputs_deduplicated, 1u);
    ALF_CHECK_EQ(res.stats.tool_outputs_compacted, 1u);

    auto parsed = nlohmann::json::parse(res.body);
    auto first_ref = nlohmann::json::parse(parsed["messages"][1]["content"].get<std::string>());
    ALF_CHECK_EQ(first_ref["_dedup_ref"].get<std::string>(), "c2");
    ALF_CHECK(parsed["messages"][3]["content"].get<std::string>().find(R"("status":"ok")") != std::string::npos);
}

ALF_TEST(optimizer_sorts_tools_compacts_schemas_and_pins_kv_controls) {
    const std::string body = R"({
        "model": "local",
        "messages": [ { "role": "user", "content": "hi" } ],
        "tools": [
            { "type": "function", "function": { "name": "zeta", "parameters": { "type": "object" } } },
            { "type": "function", "function": { "name": "alpha", "parameters": { "type": "object" } } }
        ]
    })";

    OptimizationConfig cfg;
    cfg.compact_tool_schemas = true;
    cfg.sort_tools_canonically = true;
    cfg.ensure_cache_prompt = true;
    cfg.default_slot_id = 0;

    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(body, 2);
    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.schemas_compacted, 2u);
    ALF_CHECK_EQ(res.stats.tools_sorted, 2u);
    ALF_CHECK(res.stats.cache_prompt_injected);
    ALF_CHECK(res.stats.slot_assigned);

    auto parsed = nlohmann::json::parse(res.body);
    ALF_CHECK_EQ(parsed["tools"][0]["function"]["name"].get<std::string>(), "alpha");
    ALF_CHECK_EQ(parsed["tools"][1]["function"]["name"].get<std::string>(), "zeta");
    ALF_CHECK_EQ(parsed["cache_prompt"].get<bool>(), true);
    ALF_CHECK_EQ(parsed["id_slot"].get<int>(), 2);
}

ALF_TEST(optimizer_handles_null_tool_calls_and_null_content) {
    const std::string body = R"({
        "model": "local",
        "messages": [
            {"role": "assistant", "content": null, "tool_calls": null},
            {"role": "assistant", "tool_calls": [{"id": "c1", "type": "function", "function": {"name": "lookup", "arguments": "{}"}}]},
            {"role": "tool", "tool_call_id": "c1", "content": "{ \"ok\": true }"}
        ]
    })";

    OptimizationConfig cfg;
    cfg.compact_tools.insert("lookup");
    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(body);

    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.tool_outputs_compacted, 1u);
    auto parsed = nlohmann::json::parse(res.body);
    ALF_CHECK(parsed["messages"][0]["tool_calls"].is_null());
    ALF_CHECK_EQ(parsed["messages"][2]["content"].get<std::string>(), R"({"ok":true})");
}

ALF_TEST(optimizer_dedup_without_compaction_does_not_mutate_non_duplicates) {
    const std::string body = make_tool_request(R"({ "x": 1 })");
    OptimizationConfig cfg;
    cfg.deduplicate_tool_outputs = true;
    cfg.dedup_min_bytes = 4;
    RequestOptimizer opt(cfg);

    const auto res = opt.optimize(body);
    ALF_CHECK(!res.modified);
    ALF_CHECK_EQ(res.stats.tool_outputs_compacted, 0u);
    ALF_CHECK_EQ(res.stats.tool_outputs_deduplicated, 0u);
    ALF_CHECK_EQ(res.body, body);
}

ALF_TEST(optimizer_validates_utf16_surrogates_and_rejects_lone_surrogates) {
    const auto valid = RequestOptimizer::minify_strict_json("{ \"emoji\": \"\\uD83D\\uDE00\" }");
    ALF_CHECK(valid.has_value());
    ALF_CHECK_EQ(*valid, "{\"emoji\":\"\\uD83D\\uDE00\"}");

    ALF_CHECK(!RequestOptimizer::minify_strict_json("{ \"bad\": \"\\uD83D\" }").has_value());
    ALF_CHECK(!RequestOptimizer::minify_strict_json("{ \"bad\": \"\\uDE00\" }").has_value());
    ALF_CHECK(!RequestOptimizer::minify_strict_json("{ \"bad\": \"\\uD83D\\u0041\" }").has_value());
}

ALF_TEST(optimizer_prunes_redundant_schema_fields_safely) {
    const std::string body = R"({
        "model": "local",
        "messages": [{"role": "user", "content": "hi"}],
        "tools": [
            {
                "type": "function",
                "function": {
                    "name": "search",
                    "description": "Search docs",
                    "parameters": {
                        "$schema": "http://json-schema.org/draft-07/schema#",
                        "title": "",
                        "description": "",
                        "type": "object",
                        "properties": {
                            "query": {"type": "string", "title": "", "description": "Query text"},
                            "$schema": {"type": "string"}
                        },
                        "required": ["query"],
                        "additionalProperties": true
                    }
                }
            },
            {
                "type": "function",
                "function": {
                    "name": "strict_fn",
                    "parameters": {
                        "type": "object",
                        "properties": {"id": {"type": "integer"}},
                        "additionalProperties": false
                    }
                }
            }
        ]
    })";

    OptimizationConfig cfg;
    cfg.prune_redundant_schema_fields = true;
    cfg.compact_tool_schemas = true;
    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(body);

    ALF_CHECK(res.modified);
    ALF_CHECK(res.stats.schema_fields_pruned >= 5u);
    auto parsed = nlohmann::json::parse(res.body);
    const auto & p0 = parsed["tools"][0]["function"]["parameters"];
    ALF_CHECK(!p0.contains("$schema"));
    ALF_CHECK(!p0.contains("title"));
    ALF_CHECK(!p0.contains("description"));
    ALF_CHECK(!p0.contains("additionalProperties"));
    ALF_CHECK(p0["properties"].contains("$schema"));
    ALF_CHECK_EQ(p0["properties"]["query"]["description"].get<std::string>(), "Query text");
    ALF_CHECK_EQ(parsed["tools"][0]["function"]["description"].get<std::string>(), "Search docs");
    ALF_CHECK_EQ(parsed["tools"][1]["function"]["parameters"]["additionalProperties"].get<bool>(), false);
}

ALF_TEST(optimizer_prunes_old_tool_outputs_preserving_recent_turns_and_utf8) {
    std::string turkish_blob;
    for (int i = 0; i < 80; ++i) {
        turkish_blob += "İstanbul ağaç şemsiye ğüşıöç ";
    }
    const std::string recent_blob = std::string(2600, 'R');

    nlohmann::json req = {
        {"messages", {
            {{"role", "assistant"}, {"tool_calls", {{{"id", "c1"}, {"type", "function"}, {"function", {{"name", "read"}, {"arguments", "{}"}}}}}}},
            {{"role", "tool"}, {"tool_call_id", "c1"}, {"content", turkish_blob}},
            {{"role", "assistant"}, {"tool_calls", {{{"id", "c2"}, {"type", "function"}, {"function", {{"name", "read"}, {"arguments", "{}"}}}}}}},
            {{"role", "tool"}, {"tool_call_id", "c2"}, {"content", recent_blob}},
        }},
    };

    OptimizationConfig cfg;
    cfg.prune_old_tool_outputs = true;
    cfg.keep_recent_tool_turns = 1;
    cfg.prune_min_bytes = 512;
    cfg.prune_preview_bytes = 63; // intentionally cuts near multi-byte UTF-8 boundaries
    RequestOptimizer opt(cfg);

    const auto res = opt.optimize(req.dump());
    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.tool_outputs_pruned, 1u);

    auto parsed = nlohmann::json::parse(res.body);
    auto pruned = nlohmann::json::parse(parsed["messages"][1]["content"].get<std::string>());
    ALF_CHECK_EQ(pruned["_pruned"].get<bool>(), true);
    ALF_CHECK_EQ(pruned["original_bytes"].get<std::size_t>(), turkish_blob.size());
    ALF_CHECK(!pruned["head"].get<std::string>().empty());
    ALF_CHECK(!pruned["tail"].get<std::string>().empty());
    ALF_CHECK_EQ(parsed["messages"][3]["content"].get<std::string>(), recent_blob);
}

ALF_TEST(optimizer_normalizes_whitespace_skipping_fenced_code_blocks) {
    const std::string sys_prompt =
        "Header line   \t\n\n\n\nSecond line  \n```python\ndef foo():   \n\n\n    return 1\n```\n\n\n\nFooter  ";
    nlohmann::json req = {
        {"messages", {
            {{"role", "system"}, {"content", sys_prompt}},
            {{"role", "user"}, {"content", "User   \n\n\n\ntext"}},
        }},
    };

    OptimizationConfig cfg;
    cfg.normalize_text_whitespace = true;
    RequestOptimizer opt(cfg);
    const auto res = opt.optimize(req.dump());

    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.whitespace_normalized, 1u);
    auto parsed = nlohmann::json::parse(res.body);
    const std::string got_sys = parsed["messages"][0]["content"].get<std::string>();
    ALF_CHECK(got_sys.find("def foo():   \n\n\n    return 1") != std::string::npos);
    ALF_CHECK(got_sys.find("\n\n\nSecond") == std::string::npos);
    ALF_CHECK_EQ(parsed["messages"][1]["content"].get<std::string>(), "User   \n\n\n\ntext");
}

ALF_TEST(optimizer_handles_large_objects_exceeding_small_key_set) {
    std::string obj = "{";
    for (int i = 0; i < 25; ++i) {
        if (i > 0) obj += ",";
        obj += "\"k" + std::to_string(i) + "\": " + std::to_string(i);
    }
    obj += "}";
    const auto mini = RequestOptimizer::minify_strict_json(obj);
    ALF_CHECK(mini.has_value());

    std::string dup_obj = obj;
    dup_obj.pop_back();
    dup_obj += ", \"k24\": 99 }";
    ALF_CHECK(!RequestOptimizer::minify_strict_json(dup_obj).has_value());
}

ALF_TEST(optimizer_controls_per_request_reasoning_without_overriding_explicit_kwargs) {
    const std::string req = R"({"model":"local","messages":[{"role":"user","content":"hi"}]})";
    assistlexflow::OptimizationConfig cfg;
    cfg.default_reasoning = assistlexflow::ReasoningControl::Off;
    RequestOptimizer opt(cfg);

    const auto off_res = opt.optimize(req);
    ALF_CHECK(off_res.modified);
    ALF_CHECK(off_res.stats.reasoning_overridden);
    auto off_json = nlohmann::json::parse(off_res.body);
    ALF_CHECK_EQ(off_json["chat_template_kwargs"]["enable_thinking"].get<bool>(), false);

    const auto on_res = opt.optimize(req, std::nullopt, assistlexflow::ReasoningControl::On);
    ALF_CHECK(on_res.modified);
    auto on_json = nlohmann::json::parse(on_res.body);
    ALF_CHECK_EQ(on_json["chat_template_kwargs"]["enable_thinking"].get<bool>(), true);

    const std::string explicit_req =
        R"({"model":"local","messages":[{"role":"user","content":"hi"}],"chat_template_kwargs":{"enable_thinking":true}})";
    const auto keep_res = opt.optimize(explicit_req);
    ALF_CHECK(!keep_res.modified);
    ALF_CHECK(!keep_res.stats.reasoning_overridden);
}

ALF_TEST(optimizer_injects_non_overriding_sampling_profile_defaults) {
    assistlexflow::OptimizationConfig cfg;
    cfg.sampling_profile = assistlexflow::SamplingProfile::Balanced;
    RequestOptimizer opt(cfg);

    const std::string tool_req =
        R"({"model":"local","messages":[{"role":"user","content":"hi"}],"tools":[{"type":"function","function":{"name":"f","parameters":{"type":"object"}}}]})";
    const auto tool_res = opt.optimize(tool_req);
    ALF_CHECK(tool_res.modified);
    ALF_CHECK(tool_res.stats.sampling_defaults_injected);
    auto tj = nlohmann::json::parse(tool_res.body);
    ALF_CHECK(std::abs(tj["temperature"].get<double>() - 0.1) < 1e-6);
    ALF_CHECK(std::abs(tj["top_p"].get<double>() - 0.9) < 1e-6);
    ALF_CHECK(std::abs(tj["min_p"].get<double>() - 0.05) < 1e-6);
    ALF_CHECK(!tj.contains("repeat_penalty"));

    const std::string chat_req =
        R"({"model":"local","messages":[{"role":"user","content":"merhaba"}]})";
    const auto chat_res = opt.optimize(chat_req);
    ALF_CHECK(chat_res.modified);
    ALF_CHECK(chat_res.stats.sampling_defaults_injected);
    auto cj = nlohmann::json::parse(chat_res.body);
    ALF_CHECK(std::abs(cj["temperature"].get<double>() - 0.6) < 1e-6);
    ALF_CHECK(std::abs(cj["top_p"].get<double>() - 0.95) < 1e-6);

    const std::string explicit_temp_req =
        R"({"model":"local","messages":[{"role":"user","content":"hi"}],"temperature":0.75})";
    const auto keep_res = opt.optimize(explicit_temp_req);
    ALF_CHECK(keep_res.modified);
    ALF_CHECK(keep_res.stats.sampling_defaults_injected);
    auto kj = nlohmann::json::parse(keep_res.body);
    ALF_CHECK(std::abs(kj["temperature"].get<double>() - 0.75) < 1e-6);
    ALF_CHECK(std::abs(kj["repeat_penalty"].get<double>() - 1.05) < 1e-6);

    const auto override_res =
        opt.optimize(chat_req, std::nullopt, std::nullopt, assistlexflow::SamplingProfile::VoiceFast);
    ALF_CHECK(override_res.modified);
    auto vj = nlohmann::json::parse(override_res.body);
    ALF_CHECK(std::abs(vj["temperature"].get<double>() - 0.4) < 1e-6);
    ALF_CHECK(std::abs(vj["repeat_penalty"].get<double>() - 1.08) < 1e-6);

    const std::string text_rf_req =
        R"({"model":"local","messages":[{"role":"user","content":"hi"}],"response_format":{"type":"text"}})";
    const auto text_rf_res = opt.optimize(text_rf_req);
    ALF_CHECK(text_rf_res.modified);
    auto trj = nlohmann::json::parse(text_rf_res.body);
    ALF_CHECK(std::abs(trj["temperature"].get<double>() - 0.6) < 1e-6);
    ALF_CHECK(std::abs(trj["repeat_penalty"].get<double>() - 1.05) < 1e-6);

    const std::string schema_rf_req =
        R"({"model":"local","messages":[{"role":"user","content":"hi"}],"response_format":{"type":"json_schema","json_schema":{"name":"x","schema":{"type":"object"}}}})";
    const auto schema_rf_res = opt.optimize(schema_rf_req);
    ALF_CHECK(schema_rf_res.modified);
    auto srj = nlohmann::json::parse(schema_rf_res.body);
    ALF_CHECK(srj.contains("temperature"));
    ALF_CHECK(std::abs(srj["temperature"].get<double>() - 0.1) < 1e-6);
    ALF_CHECK(!srj.contains("repeat_penalty"));
}

ALF_TEST(optimizer_prunes_old_tool_outputs_retaining_salient_middle_facts) {
    using namespace assistlexflow;

    OptimizationConfig cfg;
    cfg.prune_old_tool_outputs = true;
    cfg.keep_recent_tool_turns = 1;
    cfg.prune_min_bytes = 512;
    cfg.prune_preview_bytes = 96;
    RequestOptimizer opt(cfg);

    const std::string pad_head(400, 'a');
    const std::string middle =
        R"( {"error":"ERR_CONN_RESET","status":503,"path":"/etc/assistflow.conf"} notice TX_9821_FAIL )";
    const std::string pad_tail(400, 'z');
    const std::string big_payload = pad_head + middle + pad_tail;

    nlohmann::json req = {
        {"model", "local"},
        {"messages", {
            {{"role", "user"}, {"content", "turn 1"}},
            {{"role", "assistant"}, {"content", nullptr}, {"tool_calls", {{{"id", "c1"}, {"type", "function"}, {"function", {{"name", "read_logs"}, {"arguments", "{}"}}}}}}},
            {{"role", "tool"}, {"tool_call_id", "c1"}, {"name", "read_logs"}, {"content", big_payload}},
            {{"role", "user"}, {"content", "turn 2"}},
            {{"role", "assistant"}, {"content", nullptr}, {"tool_calls", {{{"id", "c2"}, {"type", "function"}, {"function", {{"name", "ping"}, {"arguments", "{}"}}}}}}},
            {{"role", "tool"}, {"tool_call_id", "c2"}, {"name", "ping"}, {"content", "ok"}},
        }}
    };

    const auto res = opt.optimize(req.dump());
    ALF_CHECK(res.modified);
    ALF_CHECK_EQ(res.stats.tool_outputs_pruned, 1u);

    const auto out = nlohmann::json::parse(res.body);
    const std::string pruned_str = out["messages"][2]["content"].get<std::string>();
    const auto pruned = nlohmann::json::parse(pruned_str);
    ALF_CHECK(pruned["_pruned"].get<bool>());
    ALF_CHECK(pruned.contains("facts"));
    const std::string facts_joined = pruned["facts"].dump();
    ALF_CHECK(facts_joined.find("ERR_CONN_RESET") != std::string::npos);
    ALF_CHECK(facts_joined.find("status=503") != std::string::npos);
    ALF_CHECK(facts_joined.find("TX_9821_FAIL") != std::string::npos);
}

ALF_TEST(optimizer_does_not_retain_removed_whitespace) {
    OptimizationConfig cfg;
    cfg.normalize_text_whitespace = true;
    const RequestOptimizer optimizer(cfg);
    const std::string request = R"({"messages":[{"role":"system","content":"hello)" +
        std::string(262144, ' ') + R"("}]})";
    const auto result = optimizer.optimize(request);
    ALF_CHECK_EQ(result.body, R"({"messages":[{"role":"system","content":"hello"}]})");
    ALF_CHECK(result.body.capacity() < 1024);
}

ALF_TEST(optimizer_lazy_scan_handles_escapes_json_guard_and_metadata_fast_path) {
    // 1. Metadata-only fast path still rejects malformed messages JSON
    {
        OptimizationConfig meta_cfg;
        meta_cfg.ensure_cache_prompt = true;
        meta_cfg.default_slot_id = 1;
        RequestOptimizer meta_opt(meta_cfg);

        const std::string bad_msgs = R"({"messages":[{"role":"user","content":"unterminated}],"model":"local"})";
        const auto bad_res = meta_opt.optimize(bad_msgs);
        ALF_CHECK(!bad_res.modified);
        ALF_CHECK_EQ(bad_res.body, bad_msgs);

        const std::string ok_msgs = R"({"messages":[{"role":"user","content":"hello world"}],"model":"local"})";
        const auto ok_res = meta_opt.optimize(ok_msgs);
        ALF_CHECK(ok_res.modified);
        ALF_CHECK(ok_res.stats.cache_prompt_injected);
        ALF_CHECK(ok_res.stats.slot_assigned);
    }

    // 2. Escaped tool arguments + escaped tool output + non-compacted JSON whitespace guard
    {
        nlohmann::json req = {
            {"messages", {
                {
                    {"role", "assistant"},
                    {"tool_calls", {{
                        {"id", "c1"},
                        {"type", "function"},
                        {"function", {
                            {"name", "lookup"},
                            {"arguments", "{ \"q\": \"line1\\nline2 \\\"quoted\\\"\" }"},
                        }},
                    }}},
                },
                {
                    {"role", "tool"},
                    {"tool_call_id", "c1"},
                    {"content", "{ \"msg\": \"satir1\\nsatir2\",   \"n\": 42 }"},
                },
                {
                    {"role", "assistant"},
                    {"tool_calls", {{
                        {"id", "c2"},
                        {"type", "function"},
                        {"function", {{"name", "other"}, {"arguments", "{}"}}},
                    }}},
                },
                {
                    {"role", "tool"},
                    {"tool_call_id", "c2"},
                    {"content", "{\n  \"keep_json\":   true\n}"},
                },
            }},
        };

        OptimizationConfig cfg;
        cfg.compact_tools.insert("lookup");
        cfg.compact_tool_arguments = true;
        cfg.normalize_text_whitespace = true;
        RequestOptimizer opt(cfg);

        const auto res = opt.optimize(req.dump());
        ALF_CHECK(res.modified);
        ALF_CHECK_EQ(res.stats.tool_arguments_compacted, 1u);
        ALF_CHECK_EQ(res.stats.tool_outputs_compacted, 1u);
        ALF_CHECK_EQ(res.stats.whitespace_normalized, 0u);
        const auto parsed = nlohmann::json::parse(res.body);
        ALF_CHECK_EQ(
            parsed["messages"][0]["tool_calls"][0]["function"]["arguments"].get<std::string>(),
            "{\"q\":\"line1\\nline2 \\\"quoted\\\"\"}");
        ALF_CHECK_EQ(
            parsed["messages"][1]["content"].get<std::string>(),
            "{\"msg\":\"satir1\\nsatir2\",\"n\":42}");
        // Unconfigured tool containing valid JSON must NOT be mutated by whitespace normalization.
        ALF_CHECK_EQ(
            parsed["messages"][3]["content"].get<std::string>(),
            "{\n  \"keep_json\":   true\n}");
    }

    // 3. Large object (>16 keys) with escaped duplicate key rejected by SmallKeySet
    {
        std::string obj = "{";
        for (int i = 0; i < 20; ++i) {
            if (i > 0) obj += ",";
            obj += "\"k" + std::to_string(i) + "\":" + std::to_string(i);
        }
        // \u006b0 == "k0" (escaped duplicate of key 0)
        obj += R"(,"\u006b0":999})";
        ALF_CHECK(!RequestOptimizer::minify_strict_json(obj).has_value());
    }
}
