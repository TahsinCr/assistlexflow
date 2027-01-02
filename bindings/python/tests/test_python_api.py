from __future__ import annotations

import asyncio
import importlib.util
import json
import sys
import threading
import unittest
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[3]
_PKG_SRC = ROOT / "bindings" / "python" / "src"
_SPEC = importlib.util.spec_from_file_location(
    "assistlexflow", _PKG_SRC / "__init__.py", submodule_search_locations=[str(_PKG_SRC)]
)
assert _SPEC and _SPEC.loader
alf = importlib.util.module_from_spec(_SPEC)
sys.modules["assistlexflow"] = alf
_SPEC.loader.exec_module(alf)


class _MockUpstreamHandler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        parsed = json.loads(body.decode("utf-8"))
        reply = {
            "id": "mock-1",
            "object": "chat.completion",
            "choices": [
                {
                    "index": 0,
                    "message": {"role": "assistant", "content": "ok"},
                    "finish_reason": "stop",
                }
            ],
            "echo_temperature": parsed.get("temperature"),
            "echo_cache_prompt": parsed.get("cache_prompt"),
        }
        raw = json.dumps(reply).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002
        return


class PythonSdkTest(unittest.TestCase):
    def test_incompatible_library_rejected_before_record_access(self) -> None:
        from assistlexflow import _native

        old = Mock(spec=["alf_abi_version"])
        old.alf_abi_version.return_value = 0x010101
        with patch.object(_native, "_LIB", None), patch.object(_native, "_find_library", return_value="old"), \
                patch.object(_native.ctypes, "CDLL", return_value=old):
            with self.assertRaisesRegex(RuntimeError, "ABI mismatch"):
                _native.lib()
            self.assertIsNone(_native._LIB)

    def test_closed_optimizer(self) -> None:
        opt = alf.RequestOptimizer()
        opt.close()
        opt.close()
        with self.assertRaisesRegex(RuntimeError, "closed"):
            opt.optimize("{}")

    def test_runtime_and_hardware_profile(self) -> None:
        self.assertEqual(alf.__version__, "2.0.0")
        self.assertEqual(alf.version(), "2.0.0")
        self.assertEqual(alf.abi_version(), 0x020000)
        hw = alf.hardware_profile()
        self.assertGreaterEqual(hw.cpu_cores, 1)
        self.assertGreater(hw.ram_total_mb, 0)
        self.assertIn(hw.best_backend, ("cuda", "metal", "vulkan", "cpu"))

        caps = alf.capabilities()
        self.assertEqual(caps.version, "2.0.0")
        self.assertEqual(caps.abi_version, "2.0.0")
        self.assertEqual(caps.abi_version_code, 0x020000)

    def test_model_registry_and_recommendation(self) -> None:
        self.assertGreaterEqual(len(alf.DEFAULT_CATALOG), 100)
        reg = alf.ModelRegistry()
        for fam in (
            "qwen3.5-2b",
            "qwen3.5-2b-mtp",
            "qwen3.5-4b",
            "qwen3.5-4b-mtp",
            "gemma-4-e2b",
            "gemma-4-e2b-qat",
            "gemma-4-e4b",
            "gemma-4-e4b-qat",
            "nemotron-3.5-bolt-e2b",
            "nemotron-3.5-bolt-e4b",
        ):
            self.assertIsNotNone(reg.get(fam), f"Missing family {fam}")
        qwen_exact = reg.get("qwen3.5-2b-mtp", "q4_k_s")
        self.assertIsNotNone(qwen_exact)
        assert qwen_exact is not None
        self.assertTrue(qwen_exact.mtp)
        self.assertTrue(qwen_exact.url.startswith("https://huggingface.co/unsloth/"))
        self.assertGreater(len(reg.list_models(kind="draft")), 0)
        self.assertGreater(len(reg.list_models(kind="mmproj")), 0)
        spec_small = reg.recommend(max_vram_mb=4096)
        self.assertEqual(spec_small.kind, "llm")
        self.assertLessEqual(spec_small.min_vram_mb, 4096)
        spec_default = alf.recommend_model()
        self.assertEqual(spec_default.kind, "llm")
        self.assertTrue(spec_default.family)

    def test_optimizer_compaction_and_sampling_profile(self) -> None:
        cfg = alf.OptimizationConfig(
            compact_all_tool_json=True,
            compact_tool_schemas=True,
            sort_tools_canonically=True,
            ensure_cache_prompt=True,
            sampling_profile=alf.SamplingProfile.BALANCED,
        )
        req = {
            "model": "local",
            "messages": [
                {
                    "role": "assistant",
                    "tool_calls": [
                        {
                            "id": "c1",
                            "type": "function",
                            "function": {"name": "lookup", "arguments": "{}"},
                        }
                    ],
                },
                {"role": "tool", "tool_call_id": "c1", "content": '{  "a" : 1 ,  "b" : 2 }'},
            ],
            "tools": [
                {"type": "function", "function": {"name": "zeta", "parameters": {"type": "object"}}},
                {"type": "function", "function": {"name": "alpha", "parameters": {"type": "object"}}},
            ],
        }
        with alf.RequestOptimizer(cfg) as opt:
            out_str, stats = opt.optimize(req, reasoning_override="off")
            out_json = json.loads(out_str)
            self.assertEqual(stats.tool_outputs_compacted, 1)
            self.assertEqual(stats.tools_sorted, 2)
            self.assertEqual(out_json["cache_prompt"], True)
            self.assertEqual(out_json["temperature"], 0.1)
            self.assertEqual(out_json["chat_template_kwargs"]["enable_thinking"], False)
            self.assertEqual(out_json["tools"][0]["function"]["name"], "alpha")

            explicit = {"model": "local", "messages": [{"role": "user", "content": "hi"}], "temperature": 0.72}
            kept_str, _ = opt.optimize(explicit)
            self.assertAlmostEqual(json.loads(kept_str)["temperature"], 0.72, places=6)

    def test_relay_roundtrip_and_stats(self) -> None:
        upstream = ThreadingHTTPServer(("127.0.0.1", 0), _MockUpstreamHandler)
        t = threading.Thread(target=upstream.serve_forever, daemon=True)
        t.start()
        try:
            port = upstream.server_address[1]
            rcfg = alf.RelayConfig(
                upstream=f"http://127.0.0.1:{port}",
                port=0,
                enable_repetition_guard=True,
                optimization=alf.OptimizationConfig(
                    compact_all_tool_json=True,
                    ensure_cache_prompt=True,
                    sampling_profile=alf.SamplingProfile.BALANCED,
                ),
            )
            with alf.RelayServer(rcfg) as relay:
                self.assertGreater(relay.port, 0)
                payload = json.dumps({"model": "local", "messages": [{"role": "user", "content": "selam"}]}).encode()
                r = urllib.request.Request(
                    f"{relay.base_url}/chat/completions",
                    data=payload,
                    headers={"Content-Type": "application/json"},
                    method="POST",
                )
                with urllib.request.urlopen(r, timeout=5) as resp:
                    body = json.loads(resp.read().decode("utf-8"))
                    self.assertEqual(body["echo_cache_prompt"], True)
                    self.assertAlmostEqual(body["echo_temperature"], 0.6, places=6)
                stats = relay.stats()
                self.assertEqual(stats.requests_total, 1)
                self.assertEqual(stats.streams_aborted_repetition, 0)
        finally:
            upstream.shutdown()
            upstream.server_close()

    def test_async_relay_server_and_model_manager(self) -> None:
        async def _run() -> None:
            upstream = ThreadingHTTPServer(("127.0.0.1", 0), _MockUpstreamHandler)
            t = threading.Thread(target=upstream.serve_forever, daemon=True)
            t.start()
            try:
                port = upstream.server_address[1]
                rcfg = alf.RelayConfig(upstream=f"http://127.0.0.1:{port}", port=0)
                async with alf.RelayServer(rcfg) as relay:
                    self.assertGreater(relay.port, 0)
                with alf.CancelToken() as tok:
                    self.assertFalse(tok.is_cancelled)
                    tok.cancel()
                    self.assertTrue(tok.is_cancelled)
                    mgr = alf.ModelManager()
                    self.assertTrue(str(mgr.cache_dir))
                    with self.assertRaises(alf.AssistLexFlowError):
                        await mgr.adownload("llm", "qwen3.5-2b-mtp", "q4_k_s", cancel_token=tok)
                srv = alf.LocalServer(alf.ServerConfig(model="dummy.gguf", device="none"))
                self.assertEqual(srv.active_backend, "cpu")
                self.assertEqual(srv.state, alf.ServerState.STOPPED)
                self.assertEqual(srv.resource_usage().state, alf.ServerState.STOPPED)
                await srv.aclose()
            finally:
                upstream.shutdown()
                upstream.server_close()

        asyncio.run(_run())


if __name__ == "__main__":
    unittest.main()
