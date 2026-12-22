pub mod cancel;
#[cfg(feature = "client")]
pub mod client;
pub mod error;
pub mod hardware;
pub mod models;
pub mod optimizer;
pub mod relay;
pub mod server;
pub mod sys;

pub use cancel::CancelToken;
#[cfg(feature = "client")]
pub use client::{ChatMessage, ChatSession, Client, GenerateOptions, GenerateResponse, GenerationTelemetry, StreamChunk};
pub use error::{Error, Result};
pub use hardware::{abi_version, hardware_profile, version, BackendMode, DeviceType, HardwareProfile, ResourceUsage, ServerState};
pub use models::{catalog_json, default_cache_dir, verify_sha256, ModelCapabilities, ModelManager, ModelSpec};
#[cfg(feature = "serde")]
pub use models::parse_catalog;
pub use optimizer::{OptimizationConfig, OptimizationStats, RequestOptimizer, SamplingProfile};
pub use relay::{RelayConfig, RelayServer, RelayStats};
pub use server::{LocalServer, ReasoningMode, ServerConfig};

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(feature = "client")]
    use std::io::{Read, Write};
    #[cfg(feature = "client")]
    use std::net::TcpListener;
    #[cfg(feature = "client")]
    use std::thread;

    #[test]
    fn runtime_version_hardware_and_catalog() {
        assert_eq!(version(), "1.1.0-beta");
        let hw = hardware_profile().expect("hardware_profile");
        assert!(hw.cpu_cores >= 1);
        let raw = catalog_json().expect("catalog_json");
        assert!(raw.contains("\"schema_version\": 2"));
        #[cfg(feature = "serde")]
        {
            let specs = parse_catalog().expect("parse_catalog");
            assert!(specs.len() >= 100);
            let qwen = specs
                .iter()
                .find(|s| s.kind == "llm" && s.family == "qwen3.5-2b-mtp")
                .expect("qwen3.5-2b-mtp");
            assert_eq!(qwen.max_context, 262144);
            assert!(qwen.capabilities.mtp);
        }
    }

    #[test]
    fn optimizer_and_cancel_token() {
        let cfg = OptimizationConfig {
            sort_tools_canonically: true,
            ensure_cache_prompt: true,
            default_reasoning: Some(false),
            sampling_profile: Some(SamplingProfile::VoiceFast),
            ..Default::default()
        };
        let opt = RequestOptimizer::new(&cfg).expect("optimizer");
        let (out, stats) = opt
            .optimize_request(r#"{"messages":[{"role":"user","content":"hi"}]}"#, Some(0), None, None)
            .expect("optimize");
        assert!(out.contains("cache_prompt"));
        assert!(stats.bytes_out > 0);

        let tok = CancelToken::new();
        assert!(!tok.is_cancelled());
        tok.cancel();
        assert!(tok.is_cancelled());
    }

    #[cfg(feature = "client")]
    #[test]
    fn typed_client_oneshot_session_and_stream_against_mock() {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let addr = listener.local_addr().expect("addr");

        let handle = thread::spawn(move || {
            let read_http_req = |stream: &mut std::net::TcpStream| -> String {
                let mut data = Vec::new();
                let mut chunk = [0u8; 4096];
                let mut header_end = None;
                let mut content_len = 0usize;
                loop {
                    let n = stream.read(&mut chunk).expect("read");
                    if n == 0 {
                        break;
                    }
                    data.extend_from_slice(&chunk[..n]);
                    if header_end.is_none() {
                        if let Some(pos) = data.windows(4).position(|w| w == b"\r\n\r\n") {
                            header_end = Some(pos + 4);
                            let hdrs = String::from_utf8_lossy(&data[..pos]);
                            for line in hdrs.lines() {
                                if let Some(v) = line.to_ascii_lowercase().strip_prefix("content-length:") {
                                    content_len = v.trim().parse().unwrap_or(0);
                                }
                            }
                        }
                    }
                    if let Some(end) = header_end {
                        if data.len() >= end + content_len {
                            break;
                        }
                    }
                }
                String::from_utf8_lossy(&data).into_owned()
            };

            // 1) Non-streaming chat completion
            let (mut s1, _) = listener.accept().expect("accept1");
            let req = read_http_req(&mut s1);
            assert!(req.contains("X-AssistLexFlow-Slot: 2"));
            assert!(req.contains("X-AssistLexFlow-Reasoning: off"));
            let body = r#"{"choices":[{"message":{"role":"assistant","content":"Duzeltildi."},"finish_reason":"stop"}],"usage":{"prompt_tokens":12,"completion_tokens":4},"timings":{"prompt_ms":14.5,"predicted_ms":20.0,"predicted_per_second":200.0,"cache_n":8}}"#;
            write!(
                s1,
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                body.len()
            )
            .unwrap();
            let _ = s1.flush();
            let _ = s1.shutdown(std::net::Shutdown::Write);
            drop(s1);

            // 2) Streaming SSE chat completion
            let (mut s2, _) = listener.accept().expect("accept2");
            let _ = read_http_req(&mut s2);
            let sse = "data: {\"choices\":[{\"delta\":{\"content\":\"Mer\"}}]}\n\n\
                       data: {\"choices\":[{\"delta\":{\"content\":\"haba\"},\"finish_reason\":\"stop\"}],\"timings\":{\"prompt_ms\":10.0,\"predicted_per_second\":180.0,\"cache_n\":10}}\n\n\
                       data: [DONE]\n\n";
            write!(
                s2,
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n{sse}"
            )
            .unwrap();
            let _ = s2.flush();
            let _ = s2.shutdown(std::net::Shutdown::Write);
            drop(s2);
        });

        let client = Client::new(format!("http://{addr}/v1")).expect("client");
        let mut session = client.session("Kisa duzeltme yap.").with_slot_id(2);
        let opts = GenerateOptions {
            temperature: Some(0.2),
            top_p: Some(0.9),
            top_k: Some(20),
            max_tokens: Some(64),
            seed: Some(42),
            stop: vec!["END".into()],
            reasoning: Some(false),
            sampling_profile: Some(SamplingProfile::ToolStrict),
            ..Default::default()
        };

        let resp = session.send("selam dunya", &opts).expect("send");
        assert_eq!(resp.content, "Duzeltildi.");
        assert_eq!(resp.telemetry.cached_tokens, Some(8));
        assert_eq!(resp.telemetry.tokens_per_sec, Some(200.0));
        assert_eq!(session.messages().len(), 3);

        let mut chunks = Vec::new();
        let sresp = session
            .send_stream("tekrar", &opts, |c| {
                if !c.delta.is_empty() {
                    chunks.push(c.delta.clone());
                }
                true
            })
            .expect("send_stream");
        assert_eq!(sresp.content, "Merhaba");
        assert_eq!(chunks.join(""), "Merhaba");
        assert_eq!(sresp.telemetry.cached_tokens, Some(10));
        assert!(sresp.telemetry.ttft_ms.is_some());

        session.reset();
        assert_eq!(session.messages().len(), 1);
        session.close();
        assert!(session.send("closed", &opts).is_err());

        handle.join().unwrap();
    }
}
