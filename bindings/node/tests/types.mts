import {
  DEFAULT_CATALOG,
  RequestOptimizer,
  version,
  type OptimizationConfig,
  type SamplingProfile,
} from 'assistlexflow';
import {
  abiVersion,
  capabilities,
  hardwareProfile,
  recommendModel,
  type Capabilities,
  type HardwareProfile,
} from 'assistlexflow/runtime';
import { ModelRegistry, type ModelSpec } from 'assistlexflow/models';
import { RelayServer, type RelayConfig, type RelayStats } from 'assistlexflow/relay';
import { LocalServer, type ServerConfig } from 'assistlexflow/server';

const profile: SamplingProfile = 'balanced';
const releaseVersion: string = version();
const code: number = abiVersion();
const hw: HardwareProfile = hardwareProfile();
const caps: Capabilities = capabilities();
const spec: ModelSpec = DEFAULT_CATALOG[0];
const rec: ModelSpec = recommendModel('general_local_agent', 4096);
const reg = new ModelRegistry([spec]);
const exact: ModelSpec | null = reg.get('qwen3.5-2b-mtp', 'q4_k_s');

const optCfg: OptimizationConfig = {
  compactAllToolJson: true,
  samplingProfile: profile,
  defaultReasoning: 'off',
};
const opt = new RequestOptimizer(optCfg);
const optimized = opt.optimize({ model: 'local', messages: [] }, { profileOverride: profile });
opt.close();

const relayCfg: RelayConfig = { upstream: 'http://127.0.0.1:8080', port: 0, optimization: optCfg };
const relay = new RelayServer(relayCfg);
const relayStartP: Promise<void> = relay.start();
const stats: RelayStats = relay.stats();
const relayCloseP: Promise<void> = relay.close();

const srvCfg: ServerConfig = { model: 'model.gguf', context: 65536, autoScale: true, autoProvisionServer: true };
const srv = new LocalServer(srvCfg);
const running: boolean = srv.isRunning();
const backend: string = srv.activeBackend;
const srvStartP: Promise<void> = srv.start();
const srvReadyP: Promise<boolean> = srv.waitReady();
const srvCloseP: Promise<void> = srv.close();

void [releaseVersion, code, hw, caps, rec, exact, optimized, stats, running, backend, relayStartP, relayCloseP, srvStartP, srvReadyP, srvCloseP];

// @ts-expect-error SamplingProfile rejects unknown values at compile time.
const badProfile: SamplingProfile = 'turbo';
// @ts-expect-error ServerConfig requires a model path.
new LocalServer({ port: 8080 });
// @ts-expect-error OptimizationConfig options must match typed properties.
new RequestOptimizer({ samplingProfile: 'unknown' });
void badProfile;
