use crate::cancel::CancelToken;
use crate::error::{Error, Result};
use crate::optimizer::SamplingProfile;
use crate::relay::RelayServer;
use crate::server::LocalServer;
use serde::de::{self, Deserializer, SeqAccess, Visitor};
use serde::{Deserialize, Serialize};
use std::borrow::Cow;
use std::fmt::{self, Write as _};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{IpAddr, SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct ChatMessage {
    pub role: String,
    pub content: String,
}

impl ChatMessage {
    pub fn system(content: impl Into<String>) -> Self {
        Self { role: "system".into(), content: content.into() }
    }
    pub fn user(content: impl Into<String>) -> Self {
        Self { role: "user".into(), content: content.into() }
    }
    pub fn assistant(content: impl Into<String>) -> Self {
        Self { role: "assistant".into(), content: content.into() }
    }
}

#[derive(Debug, Clone, Default)]
pub struct GenerateOptions {
    pub model: Option<String>,
    pub temperature: Option<f32>,
    pub top_p: Option<f32>,
    pub top_k: Option<u32>,
    pub max_tokens: Option<u32>,
    pub seed: Option<u64>,
    pub stop: Vec<String>,
    pub reasoning: Option<bool>,
    pub sampling_profile: Option<SamplingProfile>,
    pub slot_id: Option<i32>,
    pub cache_prompt: Option<bool>,
    pub timeout: Option<Duration>,
    pub cancel: Option<CancelToken>,
}

#[derive(Debug, Clone, Default)]
pub struct GenerationTelemetry {
    pub ttft_ms: Option<f64>,
    pub prefill_ms: Option<f64>,
    pub decode_ms: Option<f64>,
    pub total_ms: f64,
    pub tokens_per_sec: Option<f64>,
    pub prompt_tokens: Option<u64>,
    pub completion_tokens: Option<u64>,
    pub cached_tokens: Option<u64>,
    pub finish_reason: Option<String>,
}

#[derive(Debug, Clone)]
pub struct GenerateResponse {
    pub content: String,
    pub reasoning_content: String,
    pub telemetry: GenerationTelemetry,
}

#[derive(Debug, Clone)]
pub struct StreamChunk {
    pub delta: String,
    pub reasoning_delta: String,
    pub done: bool,
    pub telemetry: Option<GenerationTelemetry>,
}

const POOL_MAX_CONNS: usize = 4;
const POOL_MAX_IDLE: Duration = Duration::from_secs(25);
const READER_CAPACITY: usize = 16 * 1024;

struct PooledConn {
    reader: BufReader<TcpStream>,
    last_used: Instant,
}

#[derive(Clone, Default)]
struct ConnPool {
    inner: Arc<Mutex<Vec<PooledConn>>>,
}

impl fmt::Debug for ConnPool {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let len = self.inner.lock().map(|g| g.len()).unwrap_or(0);
        f.debug_struct("ConnPool").field("idle", &len).finish()
    }
}

impl ConnPool {
    fn take(&self) -> Option<BufReader<TcpStream>> {
        let mut guard = self.inner.lock().ok()?;
        let now = Instant::now();
        while let Some(conn) = guard.pop() {
            if now.duration_since(conn.last_used) <= POOL_MAX_IDLE {
                return Some(conn.reader);
            }
        }
        None
    }

    fn put(&self, reader: BufReader<TcpStream>) {
        if let Ok(mut guard) = self.inner.lock() {
            if guard.len() < POOL_MAX_CONNS {
                guard.push(PooledConn {
                    reader,
                    last_used: Instant::now(),
                });
            }
        }
    }
}

#[derive(Debug, Clone)]
pub struct Client {
    host: String,
    port: u16,
    cached_addr: Option<SocketAddr>,
    prefix: String,
    api_key: Option<String>,
    default_timeout: Duration,
    pool: ConnPool,
}

struct HttpResponse {
    status: u16,
    is_chunked: bool,
    content_length: Option<usize>,
    server_close: bool,
    reader: BufReader<TcpStream>,
    deadline: Instant,
}

// Borrowed request serializer: avoids intermediate serde_json::Value tree allocations.
#[derive(Serialize)]
struct ChatTemplateKwargs {
    enable_thinking: bool,
}

#[derive(Serialize)]
struct ChatRequestPayload<'a> {
    messages: &'a [ChatMessage],
    stream: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    model: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    temperature: Option<f32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    top_p: Option<f32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    top_k: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    max_tokens: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    seed: Option<u64>,
    #[serde(skip_serializing_if = "slice_is_empty")]
    stop: &'a [String],
    #[serde(skip_serializing_if = "Option::is_none")]
    cache_prompt: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    id_slot: Option<i32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    chat_template_kwargs: Option<ChatTemplateKwargs>,
}

fn slice_is_empty<T>(s: &[T]) -> bool {
    s.is_empty()
}

// Zero-copy-capable Option<Cow<'de, str>> deserializer that borrows unescaped JSON strings
// and falls back to Cow::Owned for escaped strings without failing on any serde_json version.
fn deserialize_opt_cow<'de, D>(deserializer: D) -> std::result::Result<Option<Cow<'de, str>>, D::Error>
where
    D: Deserializer<'de>,
{
    struct OptCowVisitor;
    impl<'de> Visitor<'de> for OptCowVisitor {
        type Value = Option<Cow<'de, str>>;
        fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
            f.write_str("an optional string")
        }
        fn visit_none<E: de::Error>(self) -> std::result::Result<Self::Value, E> {
            Ok(None)
        }
        fn visit_unit<E: de::Error>(self) -> std::result::Result<Self::Value, E> {
            Ok(None)
        }
        fn visit_some<D2: Deserializer<'de>>(
            self,
            deserializer: D2,
        ) -> std::result::Result<Self::Value, D2::Error> {
            struct Inner;
            impl<'de> Visitor<'de> for Inner {
                type Value = Cow<'de, str>;
                fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                    f.write_str("a string")
                }
                fn visit_borrowed_str<E: de::Error>(self, v: &'de str) -> std::result::Result<Self::Value, E> {
                    Ok(Cow::Borrowed(v))
                }
                fn visit_str<E: de::Error>(self, v: &str) -> std::result::Result<Self::Value, E> {
                    Ok(Cow::Owned(v.to_owned()))
                }
                fn visit_string<E: de::Error>(self, v: String) -> std::result::Result<Self::Value, E> {
                    Ok(Cow::Owned(v))
                }
            }
            deserializer.deserialize_str(Inner).map(Some)
        }
    }
    deserializer.deserialize_option(OptCowVisitor)
}

// Reads only the first element of a JSON array without allocating a Vec.
struct FirstElement<T>(Option<T>);

impl<T> Default for FirstElement<T> {
    fn default() -> Self {
        Self(None)
    }
}

impl<'de, T: Deserialize<'de>> Deserialize<'de> for FirstElement<T> {
    fn deserialize<D: Deserializer<'de>>(deserializer: D) -> std::result::Result<Self, D::Error> {
        struct FirstVisitor<T>(std::marker::PhantomData<T>);
        impl<'de, T: Deserialize<'de>> Visitor<'de> for FirstVisitor<T> {
            type Value = FirstElement<T>;
            fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str("a JSON array")
            }
            fn visit_seq<A: SeqAccess<'de>>(self, mut seq: A) -> std::result::Result<Self::Value, A::Error> {
                let first = seq.next_element::<T>()?;
                while seq.next_element::<de::IgnoredAny>()?.is_some() {}
                Ok(FirstElement(first))
            }
        }
        deserializer.deserialize_seq(FirstVisitor(std::marker::PhantomData))
    }
}

#[derive(Deserialize)]
struct RawPromptTokensDetails {
    cached_tokens: Option<u64>,
}

#[derive(Deserialize)]
struct RawUsage {
    prompt_tokens: Option<u64>,
    completion_tokens: Option<u64>,
    prompt_tokens_details: Option<RawPromptTokensDetails>,
}

#[derive(Deserialize)]
struct RawTimings {
    cache_n: Option<u64>,
    prompt_ms: Option<f64>,
    predicted_ms: Option<f64>,
    predicted_per_second: Option<f64>,
}

#[derive(Deserialize)]
struct RawMessage<'a> {
    #[serde(default, borrow, deserialize_with = "deserialize_opt_cow")]
    content: Option<Cow<'a, str>>,
    #[serde(default, borrow, deserialize_with = "deserialize_opt_cow")]
    reasoning_content: Option<Cow<'a, str>>,
}

#[derive(Deserialize)]
struct RawCompletionChoice<'a> {
    #[serde(borrow)]
    message: Option<RawMessage<'a>>,
    #[serde(default, borrow, deserialize_with = "deserialize_opt_cow")]
    finish_reason: Option<Cow<'a, str>>,
}

#[derive(Deserialize)]
struct RawCompletionResponse<'a> {
    #[serde(default, borrow)]
    choices: Option<FirstElement<RawCompletionChoice<'a>>>,
    usage: Option<RawUsage>,
    timings: Option<RawTimings>,
}

#[derive(Deserialize)]
struct RawStreamChoice<'a> {
    #[serde(borrow)]
    delta: Option<RawMessage<'a>>,
    #[serde(default, borrow, deserialize_with = "deserialize_opt_cow")]
    finish_reason: Option<Cow<'a, str>>,
}

#[derive(Deserialize)]
struct RawStreamFrame<'a> {
    #[serde(default, borrow)]
    choices: Option<FirstElement<RawStreamChoice<'a>>>,
    usage: Option<RawUsage>,
    timings: Option<RawTimings>,
}

impl Client {
    /// Connects to a loopback or host HTTP base URL ending with `/v1` (or without).
    pub fn new(base_url: impl AsRef<str>) -> Result<Self> {
        let raw = base_url.as_ref().trim().trim_end_matches('/');
        let rest = raw
            .strip_prefix("http://")
            .ok_or_else(|| Error::InvalidArg("only http:// loopback/local URLs are supported by the built-in client".into()))?;
        let (hostport, path) = match rest.find('/') {
            Some(idx) => (&rest[..idx], &rest[idx..]),
            None => (rest, "/v1"),
        };
        let (host, port) = if let Some(after_open) = hostport.strip_prefix('[') {
            let close = after_open
                .find(']')
                .ok_or_else(|| Error::InvalidArg("malformed IPv6 host in base_url".into()))?;
            let h = after_open[..close].to_string();
            let tail = &after_open[close + 1..];
            let p = if let Some(port_s) = tail.strip_prefix(':') {
                port_s
                    .parse::<u16>()
                    .map_err(|_| Error::InvalidArg("invalid port in base_url".into()))?
            } else if tail.is_empty() {
                80
            } else {
                return Err(Error::InvalidArg("malformed authority in base_url".into()));
            };
            (h, p)
        } else {
            match hostport.rfind(':') {
                Some(idx) => {
                    let h = hostport[..idx].to_string();
                    let p: u16 = hostport[idx + 1..]
                        .parse()
                        .map_err(|_| Error::InvalidArg("invalid port in base_url".into()))?;
                    (h, p)
                }
                None => (hostport.to_string(), 80),
            }
        };
        let cached_addr = host.parse::<IpAddr>().ok().map(|ip| SocketAddr::new(ip, port));
        let prefix = if path.is_empty() { "/v1".to_string() } else { path.to_string() };
        Ok(Self {
            host,
            port,
            cached_addr,
            prefix,
            api_key: None,
            default_timeout: Duration::from_secs(120),
            pool: ConnPool::default(),
        })
    }

    pub fn from_relay(relay: &RelayServer) -> Result<Self> {
        Self::new(relay.base_url())
    }

    pub fn from_server(server: &LocalServer) -> Result<Self> {
        Self::new(server.base_url()?)
    }

    pub fn with_api_key(mut self, key: impl Into<String>) -> Self {
        self.api_key = Some(key.into());
        self
    }

    pub fn with_timeout(mut self, timeout: Duration) -> Self {
        self.default_timeout = timeout;
        self
    }

    pub fn session(&self, system_prompt: impl Into<String>) -> ChatSession<'_> {
        ChatSession::new(self, system_prompt)
    }

    fn resolve_addr(&self) -> Result<SocketAddr> {
        if let Some(addr) = self.cached_addr {
            return Ok(addr);
        }
        (self.host.as_str(), self.port)
            .to_socket_addrs()
            .map_err(|e| Error::Network(e.to_string()))?
            .next()
            .ok_or_else(|| Error::Network("no resolved address".into()))
    }

    fn connect(&self, timeout: Duration) -> Result<BufReader<TcpStream>> {
        let addr = self.resolve_addr()?;
        let stream = TcpStream::connect_timeout(&addr, timeout).map_err(|e| Error::Network(e.to_string()))?;
        stream.set_read_timeout(Some(timeout)).map_err(|e| Error::Network(e.to_string()))?;
        stream.set_write_timeout(Some(timeout)).map_err(|e| Error::Network(e.to_string()))?;
        let _ = stream.set_nodelay(true);
        Ok(BufReader::with_capacity(READER_CAPACITY, stream))
    }

    fn serialize_payload(&self, messages: &[ChatMessage], opts: &GenerateOptions, stream: bool) -> Result<String> {
        let payload = ChatRequestPayload {
            messages,
            stream,
            model: opts.model.as_deref(),
            temperature: opts.temperature,
            top_p: opts.top_p,
            top_k: opts.top_k,
            max_tokens: opts.max_tokens,
            seed: opts.seed,
            stop: &opts.stop,
            cache_prompt: opts.cache_prompt,
            id_slot: opts.slot_id,
            chat_template_kwargs: opts.reasoning.map(|r| ChatTemplateKwargs { enable_thinking: r }),
        };
        serde_json::to_string(&payload).map_err(|e| Error::Json(e.to_string()))
    }

    fn build_http_request(&self, path: &str, body_str: &str, opts: &GenerateOptions) -> String {
        let mut req = String::with_capacity(256 + body_str.len());
        if self.host.contains(':') {
            let _ = write!(
                req,
                "POST {path} HTTP/1.1\r\nHost: [{}]:{}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: keep-alive\r\nAccept-Encoding: identity\r\n",
                self.host,
                self.port,
                body_str.len()
            );
        } else {
            let _ = write!(
                req,
                "POST {path} HTTP/1.1\r\nHost: {}:{}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: keep-alive\r\nAccept-Encoding: identity\r\n",
                self.host,
                self.port,
                body_str.len()
            );
        }
        if let Some(key) = &self.api_key {
            let _ = write!(req, "Authorization: Bearer {key}\r\n");
        }
        if let Some(slot) = opts.slot_id {
            let _ = write!(req, "X-AssistLexFlow-Slot: {slot}\r\n");
        }
        if let Some(r) = opts.reasoning {
            let _ = write!(req, "X-AssistLexFlow-Reasoning: {}\r\n", if r { "on" } else { "off" });
        }
        if let Some(p) = opts.sampling_profile {
            let s = match p {
                SamplingProfile::ToolStrict => "tool_strict",
                SamplingProfile::Balanced => "balanced",
                SamplingProfile::VoiceFast => "voice_fast",
            };
            let _ = write!(req, "X-AssistLexFlow-Profile: {s}\r\n");
        }
        req.push_str("\r\n");
        req.push_str(body_str);
        req
    }

    fn send_post(&self, path: &str, body_str: &str, opts: &GenerateOptions) -> Result<HttpResponse> {
        let total_timeout = opts.timeout.unwrap_or(self.default_timeout);
        let deadline = Instant::now() + total_timeout;
        let raw_req = self.build_http_request(path, body_str, opts);
        let read_timeout = if opts.cancel.is_some() {
            Duration::from_millis(25).min(total_timeout)
        } else {
            total_timeout
        };

        let mut pooled = self.pool.take();
        let mut status_line = String::with_capacity(64);
        let mut header_line = String::with_capacity(128);

        loop {
            let from_pool = pooled.is_some();
            let mut reader = match pooled.take() {
                Some(r) => r,
                None => self.connect(total_timeout)?,
            };
            let _ = reader.get_ref().set_read_timeout(Some(read_timeout));
            let _ = reader.get_ref().set_write_timeout(Some(total_timeout));

            if let Err(e) = reader.get_mut().write_all(raw_req.as_bytes()) {
                if from_pool && !opts.cancel.as_ref().is_some_and(CancelToken::is_cancelled) {
                    continue;
                }
                return Err(Error::Network(e.to_string()));
            }

            let status_read = read_line_cancelable(&mut reader, &mut status_line, opts.cancel.as_ref(), deadline);
            match status_read {
                Ok(0) if from_pool => {
                    // Server closed idle keep-alive socket before replying; retry once on fresh connection.
                    continue;
                }
                Err(Error::Network(_)) if from_pool => {
                    continue;
                }
                Err(e) => return Err(e),
                Ok(_) => {}
            }

            let mut parts = status_line.split_whitespace();
            let version = parts.next().unwrap_or("");
            let status: u16 = parts
                .next()
                .and_then(|s| s.parse().ok())
                .ok_or_else(|| Error::Network(format!("invalid HTTP status line: {status_line:?}")))?;

            let mut is_chunked = false;
            let mut content_length: Option<usize> = None;
            let mut server_close = version.eq_ignore_ascii_case("HTTP/1.0");
            loop {
                let n = read_line_cancelable(&mut reader, &mut header_line, opts.cancel.as_ref(), deadline)?;
                if n == 0 || header_line == "\r\n" || header_line == "\n" {
                    break;
                }
                let trimmed = header_line.trim_end_matches(['\r', '\n']);
                if let Some((name, val)) = trimmed.split_once(':') {
                    let name = name.trim();
                    let val = val.trim();
                    if name.eq_ignore_ascii_case("transfer-encoding") {
                        if contains_ascii_icase(val, "chunked") {
                            is_chunked = true;
                        }
                    } else if name.eq_ignore_ascii_case("content-length") {
                        content_length = val.parse::<usize>().ok();
                    } else if name.eq_ignore_ascii_case("connection") {
                        if contains_ascii_icase(val, "close") {
                            server_close = true;
                        } else if contains_ascii_icase(val, "keep-alive") {
                            server_close = false;
                        }
                    }
                }
            }
            return Ok(HttpResponse {
                status,
                is_chunked,
                content_length,
                server_close,
                reader,
                deadline,
            });
        }
    }

    pub fn generate(&self, messages: &[ChatMessage], opts: &GenerateOptions) -> Result<GenerateResponse> {
        if opts.cancel.as_ref().is_some_and(CancelToken::is_cancelled) {
            return Err(Error::Cancelled("cancelled before request".into()));
        }
        let started = Instant::now();
        let body_str = self.serialize_payload(messages, opts, false)?;
        let path = format!("{}/chat/completions", self.prefix);
        let mut res = self.send_post(&path, &body_str, opts)?;

        let raw_bytes = read_http_body(
            &mut res.reader,
            res.is_chunked,
            res.content_length,
            opts.cancel.as_ref(),
            res.deadline,
        )?;
        if !res.server_close && (res.is_chunked || res.content_length.is_some()) {
            self.pool.put(res.reader);
        }

        let raw = String::from_utf8_lossy(&raw_bytes);
        if !(200..300).contains(&res.status) {
            return Err(classify_http_error(res.status, &raw));
        }

        let parsed: RawCompletionResponse<'_> =
            serde_json::from_str(&raw).map_err(|e| Error::Json(e.to_string()))?;
        let choice = parsed.choices.and_then(|c| c.0);
        let (content, reasoning_content, finish_reason) = match choice {
            Some(c) => {
                let (content, reasoning) = match c.message {
                    Some(m) => (
                        m.content.map(Cow::into_owned).unwrap_or_default(),
                        m.reasoning_content.map(Cow::into_owned).unwrap_or_default(),
                    ),
                    None => (String::new(), String::new()),
                };
                (content, reasoning, c.finish_reason.map(Cow::into_owned))
            }
            None => (String::new(), String::new(), None),
        };
        let mut tel = extract_telemetry(
            parsed.usage.as_ref(),
            parsed.timings.as_ref(),
            started.elapsed().as_secs_f64() * 1000.0,
        );
        if tel.finish_reason.is_none() {
            tel.finish_reason = finish_reason;
        }
        Ok(GenerateResponse { content, reasoning_content, telemetry: tel })
    }

    pub fn generate_stream<F>(
        &self,
        messages: &[ChatMessage],
        opts: &GenerateOptions,
        mut on_chunk: F,
    ) -> Result<GenerateResponse>
    where
        F: FnMut(&StreamChunk) -> bool,
    {
        if opts.cancel.as_ref().is_some_and(CancelToken::is_cancelled) {
            return Err(Error::Cancelled("cancelled before request".into()));
        }
        let started = Instant::now();
        let body_str = self.serialize_payload(messages, opts, true)?;
        let path = format!("{}/chat/completions", self.prefix);
        let mut res = self.send_post(&path, &body_str, opts)?;

        if !(200..300).contains(&res.status) {
            let raw_bytes = read_http_body(&mut res.reader, res.is_chunked, res.content_length, opts.cancel.as_ref(), res.deadline)
                .unwrap_or_default();
            let raw = String::from_utf8_lossy(&raw_bytes);
            return Err(classify_http_error(res.status, &raw));
        }

        let mut content = String::new();
        let mut reasoning_content = String::new();
        let mut ttft_ms: Option<f64> = None;
        let mut last_tel = GenerationTelemetry::default();
        let mut saw_done = false;
        let can_pool;
        {
            let mut body_reader = HttpBodyLineReader::new(
                &mut res.reader,
                res.is_chunked,
                opts.cancel.as_ref(),
                res.deadline,
            );

            while let Some(line) = body_reader.next_line()? {
                let trimmed = line.trim();
                let Some(rest) = trimmed.strip_prefix("data:") else {
                    continue;
                };
                let data = rest.trim();
                if data == "[DONE]" {
                    saw_done = true;
                    break;
                }
                let frame: RawStreamFrame<'_> = match serde_json::from_str(data) {
                    Ok(v) => v,
                    Err(_) => continue,
                };
                let choice = frame.choices.and_then(|c| c.0);
                let (delta_cow, rdelta_cow, finish_reason) = match choice {
                    Some(c) => {
                        let (d, rd) = match c.delta {
                            Some(m) => (m.content, m.reasoning_content),
                            None => (None, None),
                        };
                        (d, rd, c.finish_reason)
                    }
                    None => (None, None, None),
                };
                let has_delta = delta_cow.as_deref().is_some_and(|s| !s.is_empty())
                    || rdelta_cow.as_deref().is_some_and(|s| !s.is_empty());

                if has_delta && ttft_ms.is_none() {
                    ttft_ms = Some(started.elapsed().as_secs_f64() * 1000.0);
                }
                if let Some(ref d) = delta_cow {
                    content.push_str(d);
                }
                if let Some(ref rd) = rdelta_cow {
                    reasoning_content.push_str(rd);
                }

                if frame.usage.is_some() || frame.timings.is_some() {
                    let extracted = extract_telemetry(
                        frame.usage.as_ref(),
                        frame.timings.as_ref(),
                        started.elapsed().as_secs_f64() * 1000.0,
                    );
                    if extracted.prompt_tokens.is_some()
                        || extracted.completion_tokens.is_some()
                        || extracted.tokens_per_sec.is_some()
                    {
                        last_tel = extracted;
                    }
                }
                if let Some(fr) = finish_reason {
                    last_tel.finish_reason = Some(fr.into_owned());
                }

                if has_delta {
                    let chunk = StreamChunk {
                        delta: delta_cow.map(Cow::into_owned).unwrap_or_default(),
                        reasoning_delta: rdelta_cow.map(Cow::into_owned).unwrap_or_default(),
                        done: false,
                        telemetry: None,
                    };
                    if !on_chunk(&chunk) {
                        return Err(Error::Cancelled("stream stopped by callback".into()));
                    }
                }
            }

            can_pool = saw_done
                && !res.server_close
                && res.is_chunked
                && body_reader.try_drain_chunked_eof();
        }

        if !saw_done {
            return Err(Error::Network(
                "stream ended unexpectedly before [DONE]".into(),
            ));
        }
        if can_pool {
            self.pool.put(res.reader);
        }

        last_tel.ttft_ms = last_tel.ttft_ms.or(ttft_ms);
        last_tel.total_ms = started.elapsed().as_secs_f64() * 1000.0;
        let done_chunk = StreamChunk {
            delta: String::new(),
            reasoning_delta: String::new(),
            done: true,
            telemetry: Some(last_tel.clone()),
        };
        let _ = on_chunk(&done_chunk);
        Ok(GenerateResponse { content, reasoning_content, telemetry: last_tel })
    }

    #[cfg(feature = "async")]
    pub async fn generate_async(
        &self,
        messages: Vec<ChatMessage>,
        opts: GenerateOptions,
    ) -> Result<GenerateResponse> {
        let cli = self.clone();
        tokio::task::spawn_blocking(move || cli.generate(&messages, &opts))
            .await
            .map_err(|e| Error::Runtime(format!("generate task join error: {e}")))?
    }

    /// Streams SSE chunks over a bounded Tokio channel without blocking the async runtime.
    /// Dropping the returned receiver automatically aborts the background stream.
    #[cfg(feature = "async")]
    pub fn generate_stream_async(
        &self,
        messages: Vec<ChatMessage>,
        opts: GenerateOptions,
    ) -> tokio::sync::mpsc::Receiver<Result<StreamChunk>> {
        let (tx, rx) = tokio::sync::mpsc::channel(64);
        let cli = self.clone();
        tokio::task::spawn_blocking(move || {
            let res = cli.generate_stream(&messages, &opts, |chunk| {
                tx.blocking_send(Ok(chunk.clone())).is_ok()
            });
            if let Err(err) = res {
                let _ = tx.blocking_send(Err(err));
            }
        });
        rx
    }
}

pub struct ChatSession<'a> {
    client: &'a Client,
    system_prompt: String,
    messages: Vec<ChatMessage>,
    pub slot_id: Option<i32>,
    pub cache_prompt: bool,
    closed: bool,
}

impl<'a> ChatSession<'a> {
    pub fn new(client: &'a Client, system_prompt: impl Into<String>) -> Self {
        let sp = system_prompt.into();
        let mut messages = Vec::new();
        if !sp.is_empty() {
            messages.push(ChatMessage::system(sp.clone()));
        }
        Self {
            client,
            system_prompt: sp,
            messages,
            slot_id: None,
            cache_prompt: true,
            closed: false,
        }
    }

    pub fn with_slot_id(mut self, slot_id: i32) -> Self {
        self.slot_id = Some(slot_id);
        self
    }

    pub fn messages(&self) -> &[ChatMessage] {
        &self.messages
    }

    pub fn reset(&mut self) {
        self.messages.clear();
        if !self.system_prompt.is_empty() {
            self.messages.push(ChatMessage::system(self.system_prompt.clone()));
        }
        self.closed = false;
    }

    pub fn close(&mut self) {
        self.closed = true;
    }

    pub fn send(&mut self, user_text: impl Into<String>, opts: &GenerateOptions) -> Result<GenerateResponse> {
        if self.closed {
            return Err(Error::InvalidArg("chat session is closed".into()));
        }
        self.messages.push(ChatMessage::user(user_text));
        let mut eff = opts.clone();
        if eff.slot_id.is_none() {
            eff.slot_id = self.slot_id;
        }
        if eff.cache_prompt.is_none() {
            eff.cache_prompt = Some(self.cache_prompt);
        }
        match self.client.generate(&self.messages, &eff) {
            Ok(resp) => {
                self.messages.push(ChatMessage::assistant(resp.content.clone()));
                Ok(resp)
            }
            Err(err) => {
                self.messages.pop();
                Err(err)
            }
        }
    }

    pub fn send_stream<F>(
        &mut self,
        user_text: impl Into<String>,
        opts: &GenerateOptions,
        on_chunk: F,
    ) -> Result<GenerateResponse>
    where
        F: FnMut(&StreamChunk) -> bool,
    {
        if self.closed {
            return Err(Error::InvalidArg("chat session is closed".into()));
        }
        self.messages.push(ChatMessage::user(user_text));
        let mut eff = opts.clone();
        if eff.slot_id.is_none() {
            eff.slot_id = self.slot_id;
        }
        if eff.cache_prompt.is_none() {
            eff.cache_prompt = Some(self.cache_prompt);
        }
        match self.client.generate_stream(&self.messages, &eff, on_chunk) {
            Ok(resp) => {
                self.messages.push(ChatMessage::assistant(resp.content.clone()));
                Ok(resp)
            }
            Err(err) => {
                self.messages.pop();
                Err(err)
            }
        }
    }
}

fn contains_ascii_icase(haystack: &str, needle: &str) -> bool {
    let h = haystack.as_bytes();
    let n = needle.as_bytes();
    if n.is_empty() {
        return true;
    }
    if h.len() < n.len() {
        return false;
    }
    h.windows(n.len()).any(|w| w.eq_ignore_ascii_case(n))
}

fn is_timeout_err(e: &std::io::Error) -> bool {
    e.kind() == std::io::ErrorKind::TimedOut || e.kind() == std::io::ErrorKind::WouldBlock
}

fn check_cancel_deadline(cancel: Option<&CancelToken>, deadline: Instant) -> Result<()> {
    if cancel.is_some_and(CancelToken::is_cancelled) {
        return Err(Error::Cancelled("request cancelled".into()));
    }
    if Instant::now() >= deadline {
        return Err(Error::Timeout("request timed out".into()));
    }
    Ok(())
}

fn read_line_cancelable(
    reader: &mut BufReader<TcpStream>,
    out: &mut String,
    cancel: Option<&CancelToken>,
    deadline: Instant,
) -> Result<usize> {
    out.clear();
    loop {
        check_cancel_deadline(cancel, deadline)?;
        match reader.read_line(out) {
            Ok(n) => return Ok(n),
            Err(e) if is_timeout_err(&e) => continue,
            Err(e) => return Err(Error::Network(e.to_string())),
        }
    }
}

fn read_exact_cancelable(
    reader: &mut BufReader<TcpStream>,
    out: &mut [u8],
    cancel: Option<&CancelToken>,
    deadline: Instant,
) -> Result<()> {
    let mut off = 0;
    while off < out.len() {
        check_cancel_deadline(cancel, deadline)?;
        match reader.read(&mut out[off..]) {
            Ok(0) => return Err(Error::Network("unexpected EOF reading HTTP body".into())),
            Ok(n) => off += n,
            Err(e) if is_timeout_err(&e) => continue,
            Err(e) => return Err(Error::Network(e.to_string())),
        }
    }
    Ok(())
}

fn read_http_body(
    reader: &mut BufReader<TcpStream>,
    is_chunked: bool,
    content_length: Option<usize>,
    cancel: Option<&CancelToken>,
    deadline: Instant,
) -> Result<Vec<u8>> {
    if is_chunked {
        let mut out = Vec::with_capacity(4096);
        let mut size_line = String::with_capacity(32);
        let mut crlf = String::with_capacity(8);
        loop {
            let n = read_line_cancelable(reader, &mut size_line, cancel, deadline)?;
            if n == 0 {
                return Err(Error::Network("unexpected EOF in chunked HTTP body".into()));
            }
            let hex = size_line.split(';').next().unwrap_or("").trim();
            let chunk_len = usize::from_str_radix(hex, 16)
                .map_err(|_| Error::Network(format!("invalid chunk size: {hex:?}")))?;
            if chunk_len == 0 {
                loop {
                    let tn = read_line_cancelable(reader, &mut crlf, cancel, deadline)?;
                    if tn == 0 || crlf == "\r\n" || crlf == "\n" {
                        break;
                    }
                }
                break;
            }
            let start = out.len();
            out.resize(start + chunk_len, 0);
            read_exact_cancelable(reader, &mut out[start..], cancel, deadline)?;
            let _ = read_line_cancelable(reader, &mut crlf, cancel, deadline)?;
        }
        return Ok(out);
    }

    if let Some(len) = content_length {
        let mut out = vec![0u8; len];
        read_exact_cancelable(reader, &mut out, cancel, deadline)?;
        return Ok(out);
    }

    let mut out = Vec::with_capacity(4096);
    let mut buf = [0u8; 8192];
    loop {
        check_cancel_deadline(cancel, deadline)?;
        match reader.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => out.extend_from_slice(&buf[..n]),
            Err(e) if is_timeout_err(&e) => continue,
            Err(e) => return Err(Error::Network(e.to_string())),
        }
    }
    Ok(out)
}

struct HttpBodyLineReader<'a> {
    reader: &'a mut BufReader<TcpStream>,
    is_chunked: bool,
    cancel: Option<&'a CancelToken>,
    deadline: Instant,
    pending: Vec<u8>,
    pending_pos: usize,
    line_buf: String,
    scratch: String,
    eof: bool,
}

impl<'a> HttpBodyLineReader<'a> {
    fn new(
        reader: &'a mut BufReader<TcpStream>,
        is_chunked: bool,
        cancel: Option<&'a CancelToken>,
        deadline: Instant,
    ) -> Self {
        Self {
            reader,
            is_chunked,
            cancel,
            deadline,
            pending: if is_chunked { Vec::with_capacity(4096) } else { Vec::new() },
            pending_pos: 0,
            line_buf: String::with_capacity(512),
            scratch: String::with_capacity(32),
            eof: false,
        }
    }

    fn compact_pending(&mut self) {
        if self.pending_pos == 0 {
            return;
        }
        if self.pending_pos >= self.pending.len() {
            self.pending.clear();
            self.pending_pos = 0;
        } else if self.pending_pos >= 4096 {
            let rem = self.pending.len() - self.pending_pos;
            self.pending.copy_within(self.pending_pos.., 0);
            self.pending.truncate(rem);
            self.pending_pos = 0;
        }
    }

    fn copy_slice_to_line_buf(&mut self, start: usize, end: usize) {
        self.line_buf.clear();
        let slice = &self.pending[start..end];
        match std::str::from_utf8(slice) {
            Ok(s) => self.line_buf.push_str(s),
            Err(_) => self.line_buf.push_str(&String::from_utf8_lossy(slice)),
        }
    }

    fn next_line(&mut self) -> Result<Option<&str>> {
        if !self.is_chunked {
            let n = read_line_cancelable(self.reader, &mut self.line_buf, self.cancel, self.deadline)?;
            return Ok(if n == 0 { None } else { Some(self.line_buf.as_str()) });
        }

        loop {
            if let Some(rel) = self.pending[self.pending_pos..].iter().position(|&b| b == b'\n') {
                let start = self.pending_pos;
                let end = start + rel + 1;
                self.pending_pos = end;
                self.copy_slice_to_line_buf(start, end);
                self.compact_pending();
                return Ok(Some(self.line_buf.as_str()));
            }
            if self.eof {
                if self.pending_pos >= self.pending.len() {
                    return Ok(None);
                }
                let start = self.pending_pos;
                let end = self.pending.len();
                self.pending_pos = end;
                self.copy_slice_to_line_buf(start, end);
                self.pending.clear();
                self.pending_pos = 0;
                return Ok(Some(self.line_buf.as_str()));
            }

            let n = read_line_cancelable(self.reader, &mut self.scratch, self.cancel, self.deadline)?;
            if n == 0 {
                return Err(Error::Network("unexpected EOF in chunked SSE stream".into()));
            }
            let hex = self.scratch.split(';').next().unwrap_or("").trim();
            let chunk_len = usize::from_str_radix(hex, 16)
                .map_err(|_| Error::Network(format!("invalid SSE chunk size: {hex:?}")))?;
            if chunk_len == 0 {
                self.eof = true;
                // Consume chunked trailers / final CRLF so keep-alive socket stays clean.
                loop {
                    let tn = read_line_cancelable(self.reader, &mut self.scratch, self.cancel, self.deadline)?;
                    if tn == 0 || self.scratch == "\r\n" || self.scratch == "\n" {
                        break;
                    }
                }
                continue;
            }
            self.compact_pending();
            let start = self.pending.len();
            self.pending.resize(start + chunk_len, 0);
            read_exact_cancelable(self.reader, &mut self.pending[start..], self.cancel, self.deadline)?;
            let _ = read_line_cancelable(self.reader, &mut self.scratch, self.cancel, self.deadline)?;
        }
    }

    /// Attempts to finish the HTTP chunked framing after `[DONE]` so the socket can be reused
    /// in the keep-alive pool. Only returns `true` if the `0\r\n\r\n` terminator is cleanly consumed.
    fn try_drain_chunked_eof(&mut self) -> bool {
        if !self.is_chunked {
            return false;
        }
        if self.eof {
            return true;
        }
        // Only drain if remaining pending bytes are whitespace/empty and zero-chunk arrives promptly.
        if self.pending_pos < self.pending.len()
            && self.pending[self.pending_pos..].iter().any(|&b| !b.is_ascii_whitespace())
        {
            return false;
        }
        self.pending.clear();
        self.pending_pos = 0;
        let short = Duration::from_millis(15);
        let _ = self.reader.get_ref().set_read_timeout(Some(short));
        let quick_deadline = Instant::now() + short;
        let Ok(n) = read_line_cancelable(self.reader, &mut self.scratch, self.cancel, quick_deadline) else {
            return false;
        };
        if n == 0 {
            return false;
        }
        let hex = self.scratch.split(';').next().unwrap_or("").trim();
        if usize::from_str_radix(hex, 16) != Ok(0) {
            return false;
        }
        loop {
            match read_line_cancelable(self.reader, &mut self.scratch, self.cancel, quick_deadline) {
                Ok(0) => return false,
                Ok(_) if self.scratch == "\r\n" || self.scratch == "\n" => {
                    self.eof = true;
                    return true;
                }
                Ok(_) => continue,
                Err(_) => return false,
            }
        }
    }
}

fn classify_http_error(status: u16, body: &str) -> Error {
    let lower = body.to_lowercase();
    if lower.contains("context") && (lower.contains("exceed") || lower.contains("overflow")) {
        return Error::ContextOverflow(body.to_string());
    }
    if lower.contains("out of memory") || lower.contains("oom") {
        return Error::OutOfMemory(body.to_string());
    }
    Error::UpstreamHttp {
        status,
        message: body.to_string(),
    }
}

fn extract_telemetry(
    usage: Option<&RawUsage>,
    timings: Option<&RawTimings>,
    total_ms: f64,
) -> GenerationTelemetry {
    let prompt_tokens = usage.and_then(|u| u.prompt_tokens);
    let completion_tokens = usage.and_then(|u| u.completion_tokens);
    let cached_tokens = timings
        .and_then(|t| t.cache_n)
        .or_else(|| usage.and_then(|u| u.prompt_tokens_details.as_ref()).and_then(|d| d.cached_tokens));
    let prefill_ms = timings.and_then(|t| t.prompt_ms);
    let decode_ms = timings.and_then(|t| t.predicted_ms);
    let tokens_per_sec = timings.and_then(|t| t.predicted_per_second);
    GenerationTelemetry {
        ttft_ms: prefill_ms,
        prefill_ms,
        decode_ms,
        total_ms,
        tokens_per_sec,
        prompt_tokens,
        completion_tokens,
        cached_tokens,
        finish_reason: None,
    }
}
