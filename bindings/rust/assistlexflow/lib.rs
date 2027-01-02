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
pub use models::{
    catalog_json, default_cache_dir, default_cache_root, default_runtime_dir, ensure_llama_server,
    verify_sha256, ModelCapabilities, ModelManager, ModelSpec,
};
#[cfg(feature = "async")]
pub use models::ensure_llama_server_async;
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
        assert_eq!(version(), "2.0.0");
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

    #[cfg(feature = "client")]
    fn read_mock_http_req(stream: &mut std::net::TcpStream) -> String {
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
    }

    #[cfg(feature = "client")]
    fn encode_chunked(parts: &[&str]) -> String {
        let mut out = String::new();
        for p in parts {
            out.push_str(&format!("{:x}\r\n{}\r\n", p.len(), p));
        }
        out.push_str("0\r\n\r\n");
        out
    }

    #[cfg(feature = "client")]
    #[test]
    fn stream_eof_before_done_returns_network_error() {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let addr = listener.local_addr().expect("addr");
        let handle = thread::spawn(move || {
            let (mut s, _) = listener.accept().expect("accept");
            let _ = read_mock_http_req(&mut s);
            let sse = "data: {\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\n\n";
            write!(
                s,
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n{sse}"
            )
            .unwrap();
            let _ = s.flush();
            let _ = s.shutdown(std::net::Shutdown::Write);
        });

        let client = Client::new(format!("http://{addr}/v1")).expect("client");
        let mut saw_done = false;
        let res = client.generate_stream(
            &[ChatMessage::user("hi")],
            &GenerateOptions::default(),
            |c| {
                if c.done {
                    saw_done = true;
                }
                true
            },
        );
        assert!(matches!(res, Err(Error::Network(_))), "expected Network error, got {res:?}");
        assert!(!saw_done, "must not emit done=true when [DONE] was never received");
        handle.join().unwrap();
    }

    #[cfg(feature = "client")]
    #[test]
    fn typed_client_handles_chunked_json_and_sse() {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let addr = listener.local_addr().expect("addr");
        let handle = thread::spawn(move || {
            // 1) Chunked JSON response
            let (mut s1, _) = listener.accept().expect("accept1");
            let _ = read_mock_http_req(&mut s1);
            let body = encode_chunked(&[
                r#"{"choices":[{"message":{"role":"assistant","#,
                r#""content":"Chunked OK"},"finish_reason":"stop"}]}"#,
            ]);
            write!(
                s1,
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n{body}"
            )
            .unwrap();
            let _ = s1.flush();
            let _ = s1.shutdown(std::net::Shutdown::Write);

            // 2) Chunked SSE response
            let (mut s2, _) = listener.accept().expect("accept2");
            let _ = read_mock_http_req(&mut s2);
            let sse = encode_chunked(&[
                "data: {\"choices\":[{\"delta\":{\"content\":\"He\"}}]}\n\n",
                "data: {\"choices\":[{\"delta\":{\"content\":\"llo\"},\"finish_reason\":\"stop\"}]}\n\n",
                "data: [DONE]\n\n",
            ]);
            write!(
                s2,
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n{sse}"
            )
            .unwrap();
            let _ = s2.flush();
            let _ = s2.shutdown(std::net::Shutdown::Write);
        });

        let client = Client::new(format!("http://{addr}/v1")).expect("client");
        let resp = client
            .generate(&[ChatMessage::user("hi")], &GenerateOptions::default())
            .expect("chunked json");
        assert_eq!(resp.content, "Chunked OK");

        let mut done_seen = false;
        let mut text = String::new();
        let sresp = client
            .generate_stream(&[ChatMessage::user("hi")], &GenerateOptions::default(), |c| {
                text.push_str(&c.delta);
                if c.done {
                    done_seen = true;
                }
                true
            })
            .expect("chunked sse");
        assert_eq!(text, "Hello");
        assert_eq!(sresp.content, "Hello");
        assert!(done_seen, "expected done=true after [DONE]");
        handle.join().unwrap();
    }

    #[cfg(feature = "client")]
    #[test]
    fn cancel_token_aborts_stalled_socket_read_promptly() {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let addr = listener.local_addr().expect("addr");
        let (tx, rx) = std::sync::mpsc::channel::<()>();
        let handle = thread::spawn(move || {
            let (mut s, _) = listener.accept().expect("accept");
            let _ = read_mock_http_req(&mut s);
            let _ = rx.recv_timeout(std::time::Duration::from_secs(5));
        });

        let token = CancelToken::new();
        let cancel_clone = token.clone();
        let canceller = thread::spawn(move || {
            thread::sleep(std::time::Duration::from_millis(80));
            cancel_clone.cancel();
        });

        let client = Client::new(format!("http://{addr}/v1")).expect("client");
        let opts = GenerateOptions {
            timeout: Some(std::time::Duration::from_secs(10)),
            cancel: Some(token),
            ..Default::default()
        };
        let started = std::time::Instant::now();
        let res = client.generate(&[ChatMessage::user("stall")], &opts);
        let elapsed = started.elapsed();

        let _ = tx.send(());
        canceller.join().unwrap();
        handle.join().unwrap();

        assert!(matches!(res, Err(Error::Cancelled(_))), "expected Cancelled, got {res:?}");
        assert!(
            elapsed < std::time::Duration::from_millis(1500),
            "cancellation took too long: {elapsed:?}"
        );
    }

    #[cfg(feature = "client")]
    #[test]
    fn typed_client_reuses_keepalive_and_retries_stale_socket() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        use std::sync::Arc;

        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let addr = listener.local_addr().expect("addr");
        let accepts = Arc::new(AtomicUsize::new(0));
        let accepts_srv = accepts.clone();

        let handle = thread::spawn(move || {
            // Connection 1: serves 2 requests on ONE keep-alive socket (JSON + chunked SSE), then drops.
            let (mut s1, _) = listener.accept().expect("accept1");
            accepts_srv.fetch_add(1, Ordering::Relaxed);

            let _ = read_mock_http_req(&mut s1);
            let body1 = r#"{"choices":[{"message":{"role":"assistant","content":"First \"ok\"\nline"},"finish_reason":"stop"}]}"#;
            write!(
                s1,
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: keep-alive\r\n\r\n{body1}",
                body1.len()
            )
            .unwrap();
            let _ = s1.flush();

            let _ = read_mock_http_req(&mut s1);
            let sse = encode_chunked(&[
                "data: {\"choices\":[{\"delta\":{\"content\":\"Esc \\\"tok\\\"\\n\"}}]}\n\n",
                "data: {\"choices\":null,\"usage\":{\"prompt_tokens\":5,\"completion_tokens\":2}}\n\n",
                "data: [DONE]\n\n",
            ]);
            write!(
                s1,
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\nConnection: keep-alive\r\n\r\n{sse}"
            )
            .unwrap();
            let _ = s1.flush();
            // Now close socket abruptly while client holds it in the pool to test stale retry.
            let _ = s1.shutdown(std::net::Shutdown::Both);
            drop(s1);

            // Connection 2: serves request 3 after transparent stale-socket retry.
            let (mut s2, _) = listener.accept().expect("accept2");
            accepts_srv.fetch_add(1, Ordering::Relaxed);
            let _ = read_mock_http_req(&mut s2);
            let body3 = r#"{"choices":[{"message":{"role":"assistant","content":"Recovered"},"finish_reason":"stop"}]}"#;
            write!(
                s2,
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body3}",
                body3.len()
            )
            .unwrap();
            let _ = s2.flush();
        });

        let client = Client::new(format!("http://{addr}/v1")).expect("client");
        let r1 = client
            .generate(&[ChatMessage::user("one")], &GenerateOptions::default())
            .expect("req1");
        assert_eq!(r1.content, "First \"ok\"\nline");

        let mut streamed = String::new();
        let r2 = client
            .generate_stream(&[ChatMessage::user("two")], &GenerateOptions::default(), |c| {
                streamed.push_str(&c.delta);
                true
            })
            .expect("req2");
        assert_eq!(streamed, "Esc \"tok\"\n");
        assert_eq!(r2.content, "Esc \"tok\"\n");
        assert_eq!(r2.telemetry.prompt_tokens, Some(5));
        assert_eq!(accepts.load(Ordering::Relaxed), 1, "req1 and req2 must share 1 keep-alive TCP connection");

        // Wait briefly for server shutdown FIN to arrive on pooled socket, then issue req3.
        thread::sleep(std::time::Duration::from_millis(30));
        let r3 = client
            .generate(&[ChatMessage::user("three")], &GenerateOptions::default())
            .expect("req3 stale retry");
        assert_eq!(r3.content, "Recovered");
        assert_eq!(accepts.load(Ordering::Relaxed), 2);

        handle.join().unwrap();
    }

    #[cfg(all(feature = "client", feature = "async"))]
    #[tokio::test]
    async fn async_client_stream_and_relay_lifecycle() {
        let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
        let addr = listener.local_addr().expect("addr");
        let server_task = thread::spawn(move || {
            let (mut s, _) = listener.accept().expect("accept");
            let _ = read_mock_http_req(&mut s);
            let body = "data: {\"choices\":[{\"delta\":{\"content\":\"Async \"}}]}\n\ndata: {\"choices\":[{\"delta\":{\"content\":\"OK\"}}]}\n\ndata: [DONE]\n\n";
            write!(
                s,
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                body.len()
            )
            .unwrap();
            let _ = s.flush();
        });

        let relay = RelayServer::new(&RelayConfig::new(format!("http://{addr}"))).expect("relay");
        relay.start_async().await.expect("relay start_async");
        assert!(relay.port() > 0);

        let client = Client::from_relay(&relay).expect("client");
        let mut rx = client.generate_stream_async(
            vec![ChatMessage::user("hello async")],
            GenerateOptions::default(),
        );
        let mut text = String::new();
        let mut saw_done = false;
        while let Some(item) = rx.recv().await {
            let chunk = item.expect("stream chunk");
            text.push_str(&chunk.delta);
            if chunk.done {
                saw_done = true;
            }
        }
        assert_eq!(text, "Async OK");
        assert!(saw_done);

        relay.stop_async().await.expect("relay stop_async");
        server_task.join().unwrap();
    }
}
