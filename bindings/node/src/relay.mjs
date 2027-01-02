import { NativeHandle, native } from './_addon.mjs';
import { encodeOptConfig } from './optimizer.mjs';

const ASYNC_DISPOSE = Symbol.asyncDispose ?? Symbol.for('Symbol.asyncDispose');

export class RelayServer extends NativeHandle {
  constructor(config = {}) {
    const encoded = {
      upstream: config.upstream ?? 'http://127.0.0.1:8080',
      port: config.port ?? 8081,
      maxConnections: config.maxConnections ?? 8,
      maxBodyBytes: config.maxBodyBytes ?? 8 * 1024 * 1024,
      timeoutMs: config.timeoutMs ?? 120000,
      emitStatsHeaders: Boolean(config.emitStatsHeaders),
      enableRepetitionGuard: Boolean(config.enableRepetitionGuard),
      optimization: encodeOptConfig(config.optimization ?? {}),
    };
    super(native.relayCreate(encoded), native.close);
  }

  attachServer(server) {
    native.relayAttachServer(this._h, server ? server._h : null);
  }

  async start() {
    await native.relayStart(this._h);
  }

  async stop() {
    if (this.closed) return;
    await native.relayStop(this._h);
  }

  get port() {
    if (this.closed) return 0;
    return native.relayPort(this._h);
  }

  get baseUrl() {
    return `http://127.0.0.1:${this.port}/v1`;
  }

  stats() {
    return native.relayStats(this._h);
  }

  async close() {
    if (!this.closed) {
      await native.relayStop(this._h);
      super.close();
    }
  }

  async [ASYNC_DISPOSE]() {
    await this.close();
  }
}
