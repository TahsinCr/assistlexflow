import { configureCudaBackendEnv, findBundledServer, NativeHandle, native } from './_addon.mjs';

const REASONING_MAP = { auto: 0, on: 1, off: 2 };

export class LocalServer extends NativeHandle {
  constructor(config) {
    if (!config || !config.model) {
      throw new TypeError('LocalServer requires { model }');
    }
    const r = config.reasoning ?? 'auto';
    if (!Object.hasOwn(REASONING_MAP, r)) {
      throw new Error(`Unsupported reasoning mode: ${r}`);
    }
    const encoded = {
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
    super(native.serverCreate(encoded), native.close);
  }

  start(logFile = null) {
    configureCudaBackendEnv();
    native.serverStart(this._h, logFile);
  }

  waitReady(timeoutMs = 300000) {
    return native.serverWaitReady(this._h, timeoutMs);
  }

  stop(gracefulTimeoutMs = 10000) {
    native.serverStop(this._h, gracefulTimeoutMs);
  }

  isRunning() {
    if (this.closed) return false;
    return native.serverIsRunning(this._h);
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
}
