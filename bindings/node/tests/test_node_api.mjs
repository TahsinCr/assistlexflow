import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';

import {
  version,
  abiVersion,
  capabilities,
  hardwareProfile,
  CancelToken,
  DEFAULT_CATALOG,
  ModelManager,
  ModelRegistry,
  recommendModel,
  RequestOptimizer,
  RelayServer,
  LocalServer,
} from '../src/index.mjs';

test('runtime version and hardware profile', () => {
  assert.equal(version(), '2.0.0');
  assert.equal(abiVersion(), 0x020000);
  const hw = hardwareProfile();
  assert.ok(hw.cpuCores >= 1);
  assert.ok(hw.ramTotalMb > 0);
  assert.ok(['cuda', 'metal', 'vulkan', 'cpu'].includes(hw.bestBackend));

  const caps = capabilities();
  assert.equal(caps.version, '2.0.0');
  assert.equal(caps.abiVersion, '2.0.0');
  assert.equal(caps.abiVersionCode, 0x020000);

  assert.ok(DEFAULT_CATALOG.length >= 100);
  const reg = new ModelRegistry();
  for (const fam of [
    'qwen3.5-2b',
    'qwen3.5-2b-mtp',
    'qwen3.5-4b',
    'qwen3.5-4b-mtp',
    'gemma-4-e2b',
    'gemma-4-e2b-qat',
    'gemma-4-e4b',
    'gemma-4-e4b-qat',
    'nemotron-3.5-bolt-e2b',
    'nemotron-3.5-bolt-e4b',
  ]) {
    assert.ok(reg.get(fam), `Missing family ${fam}`);
  }
  const qwenExact = reg.get('qwen3.5-2b-mtp', 'q4_k_s');
  assert.ok(qwenExact && qwenExact.mtp);
  assert.ok(qwenExact.url.startsWith('https://huggingface.co/unsloth/'));
  assert.ok(reg.listModels(null, { kind: 'draft' }).length > 0);
  assert.ok(reg.listModels(null, { kind: 'mmproj' }).length > 0);
  const specSmall = reg.recommend(null, 4096);
  assert.equal(specSmall.kind, 'llm');
  assert.ok(specSmall.minVramMb <= 4096);
  assert.equal(recommendModel().kind, 'llm');
  assert.ok(recommendModel().family);
});

test('optimizer compaction and sampling profile', () => {
  const opt = new RequestOptimizer({
    compactAllToolJson: true,
    compactToolSchemas: true,
    sortToolsCanonically: true,
    ensureCachePrompt: true,
    samplingProfile: 'balanced',
  });
  try {
    const req = {
      model: 'local',
      messages: [
        {
          role: 'assistant',
          tool_calls: [{ id: 'c1', type: 'function', function: { name: 'lookup', arguments: '{}' } }],
        },
        { role: 'tool', tool_call_id: 'c1', content: '{  "x": 10 ,  "y": 20 }' },
      ],
      tools: [
        { type: 'function', function: { name: 'zeta', parameters: { type: 'object' } } },
        { type: 'function', function: { name: 'alpha', parameters: { type: 'object' } } },
      ],
    };
    const res = opt.optimize(req, { reasoningOverride: 'off' });
    const parsed = JSON.parse(res.body);
    assert.equal(res.stats.toolOutputsCompacted, 1);
    assert.equal(res.stats.toolsSorted, 2);
    assert.equal(parsed.cache_prompt, true);
    assert.equal(parsed.temperature, 0.1);
    assert.equal(parsed.chat_template_kwargs.enable_thinking, false);
    assert.equal(parsed.tools[0].function.name, 'alpha');

    const explicit = { model: 'local', messages: [{ role: 'user', content: 'hi' }], temperature: 0.72 };
    const kept = JSON.parse(opt.optimize(explicit).body);
    assert.ok(Math.abs(kept.temperature - 0.72) < 1e-6);
  } finally {
    opt.close();
  }
});

test('relay roundtrip and stats', async () => {
  const upstream = http.createServer((req, res) => {
    let raw = '';
    req.on('data', (c) => { raw += c; });
    req.on('end', () => {
      const parsed = JSON.parse(raw);
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({
        id: 'mock-1',
        object: 'chat.completion',
        choices: [{ index: 0, message: { role: 'assistant', content: 'ok' }, finish_reason: 'stop' }],
        echoTemperature: parsed.temperature,
        echoCachePrompt: parsed.cache_prompt,
      }));
    });
  });

  await new Promise((resolve) => upstream.listen(0, '127.0.0.1', resolve));
  const upPort = upstream.address().port;

  const relay = new RelayServer({
    upstream: `http://127.0.0.1:${upPort}`,
    port: 0,
    enableRepetitionGuard: true,
    optimization: {
      compactAllToolJson: true,
      ensureCachePrompt: true,
      samplingProfile: 'balanced',
    },
  });

  try {
    await relay.start();
    assert.ok(relay.port > 0);
    const resp = await fetch(`${relay.baseUrl}/chat/completions`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ model: 'local', messages: [{ role: 'user', content: 'merhaba' }] }),
    });
    assert.equal(resp.status, 200);
    const body = await resp.json();
    assert.equal(body.echoCachePrompt, true);
    assert.ok(Math.abs(body.echoTemperature - 0.6) < 1e-6);

    const stats = relay.stats();
    assert.equal(stats.requestsTotal, 1);
    assert.equal(stats.streamsAbortedRepetition, 0);
  } finally {
    await relay.close();
    await new Promise((resolve) => upstream.close(resolve));
  }
});

test('async cancel token, model manager, and local server metadata', async () => {
  const tok = new CancelToken();
  assert.equal(tok.isCancelled, false);
  tok.cancel();
  assert.equal(tok.isCancelled, true);

  const mgr = new ModelManager();
  assert.ok(mgr.cacheDir.length > 0);
  await assert.rejects(mgr.resolveCached('llm', 'qwen3.5-2b-mtp', 'q4_k_s'), /ALF_|not found|cache/i);
  await assert.rejects(
    mgr.download('llm', 'qwen3.5-2b-mtp', 'q4_k_s', { cancelToken: tok }),
    /cancel/i,
  );
  tok.close();

  const srv = new LocalServer({ model: 'dummy.gguf', device: 'none', autoProvisionServer: false });
  assert.equal(srv.activeBackend, 'cpu');
  assert.equal(srv.state, 'stopped');
  assert.equal(srv.resourceUsage().state, 'stopped');
  await srv.close();
});

test('native handles reject cross-type use and release once', async () => {
  const { native } = await import('../src/_addon.mjs');
  const opt = new RequestOptimizer();
  const handle = opt._h;
  assert.throws(() => native.serverPort(handle), /Invalid server handle/);
  opt.close();
  opt.close();
  assert.throws(() => native.optimizerOptimize(handle, '{}'), /Invalid optimizer handle/);
});
