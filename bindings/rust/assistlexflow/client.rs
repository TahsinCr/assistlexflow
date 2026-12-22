use crate::cancel::CancelToken;
use crate::error::{Error, Result};
use crate::optimizer::SamplingProfile;
use crate::relay::RelayServer;
use crate::server::LocalServer;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{SocketAddr, TcpStream, ToSocketAddrs};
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

#[derive(Debug, Clone)]
pub struct Client {
    host: String,
    port: u16,
    prefix: String,
    api_key: Option<String>,
    default_timeout: Duration,
}

struct HttpResponse {
    status: u16,
    is_chunked: bool,
    content_length: Option<usize>,
    reader: BufReader<TcpStream>,
    deadline: Instant,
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
        let (host, port) = match hostport.rfind(':') {
            Some(idx) => {
                let h = hostport[..idx].to_string();
                let p: u16 = hostport[idx + 1..]
                    .parse()
                    .map_err(|_| Error::InvalidArg("invalid port in base_url".into()))?;
                (h, p)
            }
            None => (hostport.to_string(), 80),
        };
        let prefix = if path.is_empty() { "/v1".to_string() } else { path.to_string() };
        Ok(Self {
            host,
            port,
            prefix,
            api_key: None,
            default_timeout: Duration::from_secs(120),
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

    fn connect(&self, timeout: Duration) -> Result<TcpStream> {
        let addr: SocketAddr = (self.host.as_str(), self.port)
            .to_socket_addrs()
            .map_err(|e| Error::Network(e.to_string()))?
            .next()
            .ok_or_else(|| Error::Network("no resolved address".into()))?;
        let stream = TcpStream::connect_timeout(&addr, timeout).map_err(|e| Error::Network(e.to_string()))?;
        stream.set_read_timeout(Some(timeout)).map_err(|e| Error::Network(e.to_string()))?;
        stream.set_write_timeout(Some(timeout)).map_err(|e| Error::Network(e.to_string()))?;
        let _ = stream.set_nodelay(true);
        Ok(stream)
    }

    fn build_payload(&self, messages: &[ChatMessage], opts: &GenerateOptions, stream: bool) -> Value {
        let mut body = json!({
            "messages": messages,
            "stream": stream,
        });
        if let Some(m) = &opts.model {
            body["model"] = json!(m);
        }
        if let Some(t) = opts.temperature {
            body["temperature"] = json!(t);
        }
        if let Some(tp) = opts.top_p {
            body["top_p"] = json!(tp);
        }
        if let Some(tk) = opts.top_k {
            body["top_k"] = json!(tk);
        }
        if let Some(mt) = opts.max_tokens {
            body["max_tokens"] = json!(mt);
        }
        if let Some(seed) = opts.seed {
            body["seed"] = json!(seed);
        }
        if !opts.stop.is_empty() {
            body["stop"] = json!(opts.stop);
        }
        if let Some(cp) = opts.cache_prompt {
            body["cache_prompt"] = json!(cp);
        }
        if let Some(slot) = opts.slot_id {
            body["id_slot"] = json!(slot);
        }
        if let Some(r) = opts.reasoning {
            body["chat_template_kwargs"] = json!({ "enable_thinking": r });
        }
        body
    }

    fn send_post(&self, path: &str, body_str: &str, opts: &GenerateOptions) -> Result<HttpResponse> {
        let total_timeout = opts.timeout.unwrap_or(self.default_timeout);
        let deadline = Instant::now() + total_timeout;
        let mut stream = self.connect(total_timeout)?;
        // Short read timeout enables responsive CancelToken checks during stalled reads.
        let poll_timeout = Duration::from_millis(150).min(total_timeout);
        let _ = stream.set_read_timeout(Some(poll_timeout));

        let mut req = format!(
            "POST {path} HTTP/1.1\r\nHost: {}:{}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\nAccept-Encoding: identity\r\n",
            self.host,
            self.port,
            body_str.len()
        );
        if let Some(key) = &self.api_key {
            req.push_str(&format!("Authorization: Bearer {key}\r\n"));
        }
        if let Some(slot) = opts.slot_id {
            req.push_str(&format!("X-AssistLexFlow-Slot: {slot}\r\n"));
        }
        if let Some(r) = opts.reasoning {
            req.push_str(&format!("X-AssistLexFlow-Reasoning: {}\r\n", if r { "on" } else { "off" }));
        }
        if let Some(p) = opts.sampling_profile {
            let s = match p {
                SamplingProfile::ToolStrict => "tool_strict",
                SamplingProfile::Balanced => "balanced",
                SamplingProfile::VoiceFast => "voice_fast",
            };
            req.push_str(&format!("X-AssistLexFlow-Profile: {s}\r\n"));
        }
        req.push_str("\r\n");
        stream.write_all(req.as_bytes()).map_err(|e| Error::Network(e.to_string()))?;
        stream.write_all(body_str.as_bytes()).map_err(|e| Error::Network(e.to_string()))?;
        stream.flush().map_err(|e| Error::Network(e.to_string()))?;

        let mut reader = BufReader::new(stream);
        let mut status_line = String::new();
        read_line_cancelable(&mut reader, &mut status_line, opts.cancel.as_ref(), deadline)?;
        let status: u16 = status_line
            .split_whitespace()
            .nth(1)
            .and_then(|s| s.parse().ok())
            .ok_or_else(|| Error::Network(format!("invalid HTTP status line: {status_line:?}")))?;
        let mut is_chunked = false;
        let mut content_length: Option<usize> = None;
        loop {
            let mut line = String::new();
            let n = read_line_cancelable(&mut reader, &mut line, opts.cancel.as_ref(), deadline)?;
            if n == 0 || line == "\r\n" || line == "\n" {
                break;
            }
            let lower = line.to_ascii_lowercase();
            if let Some(val) = lower.strip_prefix("transfer-encoding:") {
                if val.contains("chunked") {
                    is_chunked = true;
                }
            } else if let Some(val) = lower.strip_prefix("content-length:") {
                content_length = val.trim().parse::<usize>().ok();
            }
        }
        Ok(HttpResponse { status, is_chunked, content_length, reader, deadline })
    }

    pub fn generate(&self, messages: &[ChatMessage], opts: &GenerateOptions) -> Result<GenerateResponse> {
        if opts.cancel.as_ref().is_some_and(CancelToken::is_cancelled) {
            return Err(Error::Cancelled("cancelled before request".into()));
        }
        let started = Instant::now();
        let payload = self.build_payload(messages, opts, false);
        let body_str = serde_json::to_string(&payload).map_err(|e| Error::Json(e.to_string()))?;
        let path = format!("{}/chat/completions", self.prefix);
        let mut res = self.send_post(&path, &body_str, opts)?;

        let raw_bytes = read_http_body(
            &mut res.reader,
            res.is_chunked,
            res.content_length,
            opts.cancel.as_ref(),
            res.deadline,
        )?;
        let raw = String::from_utf8_lossy(&raw_bytes).into_owned();
        if !(200..300).contains(&res.status) {
            return Err(classify_http_error(res.status, &raw));
        }

        let val: Value = serde_json::from_str(&raw).map_err(|e| Error::Json(e.to_string()))?;
        let choice = val
            .get("choices")
            .and_then(|c| c.as_array())
            .and_then(|a| a.first());
        let content = choice
            .and_then(|c| c.get("message"))
            .and_then(|m| m.get("content"))
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string();
        let reasoning_content = choice
            .and_then(|c| c.get("message"))
            .and_then(|m| m.get("reasoning_content"))
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string();
        let mut tel = extract_telemetry(&val, started.elapsed().as_secs_f64() * 1000.0);
        if tel.finish_reason.is_none() {
            tel.finish_reason = choice
                .and_then(|c| c.get("finish_reason"))
                .and_then(|v| v.as_str())
                .map(String::from);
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
        let payload = self.build_payload(messages, opts, true);
        let body_str = serde_json::to_string(&payload).map_err(|e| Error::Json(e.to_string()))?;
        let path = format!("{}/chat/completions", self.prefix);
        let mut res = self.send_post(&path, &body_str, opts)?;

        if !(200..300).contains(&res.status) {
            let raw_bytes = read_http_body(&mut res.reader, res.is_chunked, res.content_length, opts.cancel.as_ref(), res.deadline)
                .unwrap_or_default();
            let raw = String::from_utf8_lossy(&raw_bytes).into_owned();
            return Err(classify_http_error(res.status, &raw));
        }

        let mut content = String::new();
        let mut reasoning_content = String::new();
        let mut ttft_ms: Option<f64> = None;
        let mut last_tel = GenerationTelemetry::default();
        let mut saw_done = false;
        let mut body_reader = HttpBodyLineReader::new(&mut res.reader, res.is_chunked, opts.cancel.as_ref(), res.deadline);

        while let Some(line) = body_reader.next_line()? {
            let trimmed = line.trim();
            if !trimmed.starts_with("data:") {
                continue;
            }
            let data = trimmed[5..].trim();
            if data == "[DONE]" {
                saw_done = true;
                break;
            }
            let val: Value = match serde_json::from_str(data) {
                Ok(v) => v,
                Err(_) => continue,
            };
            let choice = val
                .get("choices")
                .and_then(|c| c.as_array())
                .and_then(|a| a.first());
            let delta = choice
                .and_then(|c| c.get("delta"))
                .and_then(|d| d.get("content"))
                .and_then(|v| v.as_str())
                .unwrap_or("");
            let rdelta = choice
                .and_then(|c| c.get("delta"))
                .and_then(|d| d.get("reasoning_content"))
                .and_then(|v| v.as_str())
                .unwrap_or("");
            if (!delta.is_empty() || !rdelta.is_empty()) && ttft_ms.is_none() {
                ttft_ms = Some(started.elapsed().as_secs_f64() * 1000.0);
            }
            content.push_str(delta);
            reasoning_content.push_str(rdelta);

            let extracted = extract_telemetry(&val, started.elapsed().as_secs_f64() * 1000.0);
            if extracted.prompt_tokens.is_some()
                || extracted.completion_tokens.is_some()
                || extracted.tokens_per_sec.is_some()
            {
                last_tel = extracted;
            }
            if let Some(fr) = choice
                .and_then(|c| c.get("finish_reason"))
                .and_then(|v| v.as_str())
            {
                last_tel.finish_reason = Some(fr.to_string());
            }

            if !delta.is_empty() || !rdelta.is_empty() {
                let chunk = StreamChunk {
                    delta: delta.to_string(),
                    reasoning_delta: rdelta.to_string(),
                    done: false,
                    telemetry: None,
                };
                if !on_chunk(&chunk) {
                    return Err(Error::Cancelled("stream stopped by callback".into()));
                }
            }
        }

        if !saw_done {
            return Err(Error::Network(
                "stream ended unexpectedly before [DONE]".into(),
            ));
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
        let mut out = Vec::new();
        let mut size_line = String::new();
        loop {
            let n = read_line_cancelable(reader, &mut size_line, cancel, deadline)?;
            if n == 0 {
                return Err(Error::Network("unexpected EOF in chunked HTTP body".into()));
            }
            let hex = size_line.split(';').next().unwrap_or("").trim();
            let chunk_len = usize::from_str_radix(hex, 16)
                .map_err(|_| Error::Network(format!("invalid chunk size: {hex:?}")))?;
            if chunk_len == 0 {
                let mut trailer = String::new();
                loop {
                    let tn = read_line_cancelable(reader, &mut trailer, cancel, deadline)?;
                    if tn == 0 || trailer == "\r\n" || trailer == "\n" {
                        break;
                    }
                }
                break;
            }
            let start = out.len();
            out.resize(start + chunk_len, 0);
            read_exact_cancelable(reader, &mut out[start..], cancel, deadline)?;
            let mut crlf = String::new();
            let _ = read_line_cancelable(reader, &mut crlf, cancel, deadline)?;
        }
        return Ok(out);
    }

    if let Some(len) = content_length {
        let mut out = vec![0u8; len];
        read_exact_cancelable(reader, &mut out, cancel, deadline)?;
        return Ok(out);
    }

    let mut out = Vec::new();
    let mut buf = [0u8; 4096];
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
            pending: Vec::new(),
            eof: false,
        }
    }

    fn next_line(&mut self) -> Result<Option<String>> {
        if !self.is_chunked {
            let mut line = String::new();
            let n = read_line_cancelable(self.reader, &mut line, self.cancel, self.deadline)?;
            return Ok(if n == 0 { None } else { Some(line) });
        }

        loop {
            if let Some(pos) = self.pending.iter().position(|&b| b == b'\n') {
                let line_bytes: Vec<u8> = self.pending.drain(..=pos).collect();
                return Ok(Some(String::from_utf8_lossy(&line_bytes).into_owned()));
            }
            if self.eof {
                if self.pending.is_empty() {
                    return Ok(None);
                }
                let rem: Vec<u8> = std::mem::take(&mut self.pending);
                return Ok(Some(String::from_utf8_lossy(&rem).into_owned()));
            }

            let mut size_line = String::new();
            let n = read_line_cancelable(self.reader, &mut size_line, self.cancel, self.deadline)?;
            if n == 0 {
                return Err(Error::Network("unexpected EOF in chunked SSE stream".into()));
            }
            let hex = size_line.split(';').next().unwrap_or("").trim();
            let chunk_len = usize::from_str_radix(hex, 16)
                .map_err(|_| Error::Network(format!("invalid SSE chunk size: {hex:?}")))?;
            if chunk_len == 0 {
                self.eof = true;
                continue;
            }
            let start = self.pending.len();
            self.pending.resize(start + chunk_len, 0);
            read_exact_cancelable(self.reader, &mut self.pending[start..], self.cancel, self.deadline)?;
            let mut crlf = String::new();
            let _ = read_line_cancelable(self.reader, &mut crlf, self.cancel, self.deadline)?;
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

fn extract_telemetry(val: &Value, total_ms: f64) -> GenerationTelemetry {
    let usage = val.get("usage");
    let timings = val.get("timings");
    let prompt_tokens = usage.and_then(|u| u.get("prompt_tokens")).and_then(|v| v.as_u64());
    let completion_tokens = usage.and_then(|u| u.get("completion_tokens")).and_then(|v| v.as_u64());
    let cached_tokens = timings
        .and_then(|t| t.get("cache_n"))
        .and_then(|v| v.as_u64())
        .or_else(|| {
            usage
                .and_then(|u| u.get("prompt_tokens_details"))
                .and_then(|d| d.get("cached_tokens"))
                .and_then(|v| v.as_u64())
        });
    let prefill_ms = timings.and_then(|t| t.get("prompt_ms")).and_then(|v| v.as_f64());
    let decode_ms = timings.and_then(|t| t.get("predicted_ms")).and_then(|v| v.as_f64());
    let tokens_per_sec = timings
        .and_then(|t| t.get("predicted_per_second"))
        .and_then(|v| v.as_f64());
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
