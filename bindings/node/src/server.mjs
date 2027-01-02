import { configureCudaBackendEnv, findBundledServer, NativeHandle, native } from './_addon.mjs';

const REASONING_MAP = { auto: 0, on: 1, off: 2 };
const ASYNC_DISPOSE = Symbol.asyncDispose ?? Symbol.for('Symbol.asyncDispose');

function encodeServerConfig(config) {
  if (!config || !config.model) {
    throw new TypeError('LocalServer requires { model }');
  }
  const r = config.reasoning ?? 'auto';
  if (!Object.hasOwn(REASONING_MAP, r)) {
    throw new Error(`Unsupported reasoning mode: ${r}`);
  }
  return {
    model: config.model,
    server: config.server ?? findBundledServer() ?? null,
    alias: config.alias ?? 'local',
    device: config.device ?? null,
    port: config.port ?? 8080,
    context: config.context ?? 65536,
    parallel: config.parallel ?? 1,
    threads: config.threads ?? 0,
    reasoning: REASONING_MAP[r],
    autoScale: Boolean(config.autoScale),
    nGpuLayers: config.nGpuLayers ?? null,
    cacheTypeK: config.cacheTypeK ?? null,
    cacheTypeV: config.cacheTypeV ?? null,
    fit: config.fit ?? null,
    flashAttn: config.flashAttn ?? null,
    specType: config.specType ?? null,
    draftModel: config.draftModel ?? null,
    draftNMax: config.draftNMax ?? 0,
    batchSize: config.batchSize ?? 0,
    ubatchSize: config.ubatchSize ?? 0,
    kvUnified: Boolean(config.kvUnified),
    noMmap: Boolean(config.noMmap),
    mlock: Boolean(config.mlock),
    noKvOffload: Boolean(config.noKvOffload),
    oomScoreAdj: config.oomScoreAdj === null ? -1001 : (config.oomScoreAdj ?? 900),
    autoProvisionServer: Boolean(config.autoProvisionServer),
  };
}

export class LocalServer extends NativeHandle {
  constructor(config) {
    super(native.serverCreate(encodeServerConfig(config)), native.close);
  }

  async start(logFile = null) {
    configureCudaBackendEnv();
    await native.serverStart(this._h, logFile);
  }

  async waitReady(timeoutMs = 300000) {
    return native.serverWaitReady(this._h, timeoutMs);
  }

  async stop(gracefulTimeoutMs = 10000) {
    if (this.closed) return;
    await native.serverStop(this._h, gracefulTimeoutMs);
  }

  async unload(gracefulTimeoutMs = 10000) {
    await native.serverUnload(this._h, gracefulTimeoutMs);
  }

  async ensureLoaded(timeoutMs = 300000) {
    configureCudaBackendEnv();
    await native.serverEnsureLoaded(this._h, timeoutMs);
  }

  async switchModel(newConfig, timeoutMs = 300000) {
    configureCudaBackendEnv();
    await native.serverSwitchModel(this._h, encodeServerConfig(newConfig), timeoutMs);
  }

  touchActivity() {
    if (!this.closed) native.serverTouchActivity(this._h);
  }

  isRunning() {
    if (this.closed) return false;
    return native.serverIsRunning(this._h);
  }

  get state() {
    if (this.closed) return 'stopped';
    return native.serverState(this._h);
  }

  get port() {
    if (this.closed) return 0;
    return native.serverPort(this._h);
  }

  get baseUrl() {
    if (this.closed) return '';
    return native.serverBaseUrl(this._h);
  }

  get activeBackend() {
    if (this.closed) return '';
    return native.serverActiveBackend(this._h);
  }

  resourceUsage() {
    return native.serverResourceUsage(this._h);
  }

  async close() {
    if (!this.closed) {
      await native.serverStop(this._h, 3000);
      super.close();
    }
  }

  async [ASYNC_DISPOSE]() {
    await this.close();
  }
}
