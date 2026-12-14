import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';

import {
  version,
  abiVersion,
  capabilities,
  hardwareProfile,
  DEFAULT_CATALOG,
  ModelRegistry,
  recommendModel,
  RequestOptimizer,
  RelayServer,
} from '../src/index.mjs';

test('runtime version and hardware profile', () => {
  assert.equal(version(), '1.0.0-beta');
  assert.equal(abiVersion(), 0x010000);
  const hw = hardwareProfile();
  assert.ok(hw.cpuCores >= 1);
  assert.ok(hw.ramTotalMb > 0);
  assert.ok(['cuda', 'metal', 'vulkan', 'cpu'].includes(hw.bestBackend));

  const caps = capabilities();
  assert.equal(caps.version, '1.0.0-beta');
  assert.equal(caps.abiVersion, '1.0.0');
  assert.equal(caps.abiVersionCode, 0x010000);

  assert.ok(DEFAULT_CATALOG.length > 0);
  const reg = new ModelRegistry();
  assert.ok(reg.get('qwen3.5-2b-mtp'));
  assert.ok(reg.recommend(null, 4096).minVramMb <= 4096);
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
    relay.start();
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
    relay.close();
    await new Promise((resolve) => upstream.close(resolve));
  }
});
