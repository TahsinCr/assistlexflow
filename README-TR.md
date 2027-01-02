# AssistLexFlow

[![CI][ci-shield]][ci-url]
[![Python 3.10+][python-shield]][python-url]
[![Node.js 18+][node-shield]][node-url]
[![PyPI][pypi-shield]][pypi-url]
[![npm][npm-shield]][npm-url]
[![C99 / C++20][native-shield]][api-url]
[![TypeScript tanımları][typescript-shield]][api-url]
[![GPL-3.0-only][license-shield]][license-url]

[English](README.md) | **Türkçe**

[API rehberi](docs/API.md) · [Derleme rehberi](docs/BUILDING.md) · [Değişiklik günlüğü](CHANGELOG.md) · [Katkı rehberi](CONTRIBUTING.md) · [Güvenlik](SECURITY.md) · [Fork][fork-url] · [Sorunlar][issues-url]

AssistLexFlow (`local-lm-runtime`), [AssistVoxFlow](https://github.com/TahsinCr/assistvoxflow) ile kardeş mimaride geliştirilmiş **saf C++20** yerel dil modeli çalıştırma, KV-cache kararlılığı ve token optimizasyon katmanıdır. Agent uygulamaları ile upstream `llama.cpp` (`llama-server`) arasında çalışarak girdi token sayısını, ilk kelime gecikmesini (TTFT) ve aktarım gecikmesini düşürür; donanıma göre otomatik ölçekleme ve süreç izolasyonu sağlar.

```text
Agent Uygulaması  ──▶  AssistLexFlow (C++20 / C99 ABI)  ──▶  llama-server (GGUF)
                       RequestOptimizer + RelayServer        CUDA / Metal / Vulkan / CPU
```

| Yetenek | Bileşenler |
| --- | --- |
| Kayıpsız token optimizasyonu | Strict RFC 8259 araç JSON sıkıştırma, argüman sıkıştırma, kanonik araç sıralama, gereksiz şema alanı budama ve kod bloklarını koruyan boşluk sadeleştirme. |
| Bellek ve uzun context koruma | Tekrarlayan araç çıktısı tekilleştirme (`--dedup-tools`), önemli orta-bölüm `facts` özetlerini koruyan eski çıktı budama (`--prune-old-tools`) ve `65536` varsayılan context tabanı. |
| KV-cache ve canlı kararlılık | Prefix `cache_prompt` sabitleme, çoklu slot yönlendirme (`X-AssistLexFlow-Slot`, `id_slot`), `SamplingProfile` (`tool_strict`, `balanced`, `voice_fast`), `GET /props` geçişi ve `SseRepetitionGuard`. |
| Otomatik ölçekleme ve izolasyon | Çapraz platform donanım taraması (`hardware_profile()`), `ModelRegistry` önerisi, `plan_server_config()` (`--auto`), açık override koruması ve Linux OOM alt süreç izolasyonu (`setsid()`, `oom_score_adj = 900`). |
| Çoklu dil SDK ve CLI | C99 ABI (`alf_*`), C++20 başlığı (`assistlexflow.hpp`), tipli Python 3.10+ SDK (`assistlexflow`), Node.js 18+ N-API/ESM SDK (`.d.mts`) ve `assistlexflow` CLI. |

## AssistLexFlow 2.0.0 Kurulumu

Python ve Node.js paketleri sıfır-ayar çalışacak şekilde kurulur — platform wheel'leri ve `@tahsincr/assistlexflow-*` paketleri `libassistlexflow`, `assistlexflow_node.node`, `assistlexflow` CLI, `llama-server` ve dinamik CPU + Vulkan (macOS'ta Metal) backend'lerini birlikte getirir:

```sh
# Python (Linux/Windows'ta CPU + Vulkan, macOS'ta CPU + Metal)
python -m pip install assistlexflow==2.0.0

# Opsiyonel NVIDIA CUDA eklentisi ile (CPU + Vulkan yanında CUDA backend'i ekler)
python -m pip install "assistlexflow[cuda]==2.0.0"

# Node.js 18+ (uygun @tahsincr/assistlexflow-* platform paketini otomatik kurar)
npm install assistlexflow@2.0.0
```

[GitHub Releases][version-url] arşivinden elle kurulum veya kaynak derlemesinde sistem yolunda değilse aşağıdaki ortam değişkenlerini tanımlayın:

| Platform | `ASSISTLEXFLOW_LIB` (Paylaşımlı Kütüphane) | `ASSISTLEXFLOW_NODE_ADDON` (Node Addon) |
| --- | --- | --- |
| Linux x86-64 | `lib/libassistlexflow.so` | `lib/assistlexflow/assistlexflow_node.node` |
| macOS arm64 | `lib/libassistlexflow.dylib` | `lib/assistlexflow/assistlexflow_node.node` |
| Windows x86-64 | `bin/assistlexflow-2.dll` | `bin/assistlexflow_node.node` |

```sh
export ASSISTLEXFLOW_LIB=/path/to/assistlexflow/lib/libassistlexflow.so
export ASSISTLEXFLOW_NODE_ADDON=/path/to/assistlexflow/lib/assistlexflow/assistlexflow_node.node
```

## SDK Hızlı Başlangıç

**Python 3.10+:**

```python
import assistlexflow as alf

print(alf.capabilities())
spec = alf.recommend_model()

with alf.LocalServer(alf.ServerConfig(model="data/models/Qwen3.5-2B-Q4_K_S.gguf", auto_scale=True)) as srv:
    srv.wait_ready()
    opt_cfg = alf.OptimizationConfig(
        compact_all_tool_json=True,
        compact_tool_schemas=True,
        sort_tools_canonically=True,
        ensure_cache_prompt=True,
        sampling_profile=alf.SamplingProfile.BALANCED,
    )
    with alf.RelayServer(alf.RelayConfig(upstream=srv.base_url, port=8081, optimization=opt_cfg)) as relay:
        print("Relay hazır:", relay.base_url)
```

**Node.js 18+ / TypeScript (async-first N-API):**

```js
import { capabilities, recommendModel, RequestOptimizer, RelayServer, LocalServer } from 'assistlexflow';

console.log(capabilities(), recommendModel());

const opt = new RequestOptimizer({ compactAllToolJson: true, ensureCachePrompt: true, samplingProfile: 'balanced' });
const { body, stats } = opt.optimize({ model: 'local', messages: [{ role: 'user', content: 'Merhaba' }] });
opt.close();

await using srv = new LocalServer({ model: 'data/models/Qwen3.5-2B-Q4_K_S.gguf', autoScale: true, autoProvisionServer: true });
await srv.start();
await srv.waitReady();
console.log('Aktif arka uç:', srv.activeBackend);
```

**C++20:**

```cpp
#include <assistlexflow/assistlexflow.hpp>
#include <iostream>

int main() {
    std::cout << assistlexflow::version() << '\n';
    auto hw = assistlexflow::probe_hardware();
    std::cout << hw.best_backend << " VRAM=" << hw.vram_total_mb << " MB\n";
}
```

## Yerel Derleme ve Çalıştırma

CMake 3.24+, Ninja ve C++20 destekli bir derleyici gerekir. Upstream `llama.cpp` yapılandırma sırasında [cmake/LlamaSource.cmake](cmake/LlamaSource.cmake) üzerinden indirilir (çevrimdışı için `-DASSISTLEXFLOW_LLAMA_ARCHIVE=/yol/llama.tar.gz`).

```sh
# 1. Tek başına SDK, CLI ve Node.js eklentisini derle ve test et
make sdk
make test

# 2. Gömülü llama-server ile birlikte derle (dinamik Vulkan veya CUDA)
cmake --preset package-vulkan && cmake --build --preset package-vulkan
./build/package-vulkan/bin/assistlexflow info
```

Hızlı CLI kullanımı:

```sh
assistlexflow serve --model data/models/Qwen3.5-2B-Q4_K_S.gguf --auto --context 65536 --port 8080
assistlexflow relay --upstream http://127.0.0.1:8080 --port 8081 \
  --compact-all-tools --compact-schemas --sort-tools --dedup-tools \
  --cache-prompt --profile balanced --repetition-guard
assistlexflow chat "Merhaba" --base-url http://127.0.0.1:8081/v1
```

Ayrıntılar için [docs/BUILDING.md](docs/BUILDING.md), [docs/API.md](docs/API.md) ve [benchmarks/README.md](benchmarks/README.md) dosyalarına bakın.

## Lisans

AssistLexFlow **GPL-3.0-only** lisansı altındadır ([LICENSE](LICENSE), [COPYRIGHT](COPYRIGHT)). Üçüncü parti bileşen bildirimleri [NOTICE](NOTICE) ve [manifests/licenses/](manifests/licenses) altında yer alır.

[ci-shield]: https://img.shields.io/github/actions/workflow/status/TahsinCr/assistlexflow/ci.yml?branch=main&style=for-the-badge&label=CI&logo=github&logoColor=white
[ci-url]: https://github.com/TahsinCr/assistlexflow/actions/workflows/ci.yml?query=branch%3Amain
[version-url]: https://github.com/TahsinCr/assistlexflow/releases/tag/v2.0.0
[python-shield]: https://img.shields.io/badge/Python-3.10%2B-3776AB.svg?style=for-the-badge&logo=python&logoColor=white
[python-url]: https://www.python.org/downloads/
[node-shield]: https://img.shields.io/badge/Node.js-18%2B-339933.svg?style=for-the-badge&logo=node.js&logoColor=white
[node-url]: https://nodejs.org/en/download
[pypi-shield]: https://img.shields.io/pypi/v/assistlexflow?style=for-the-badge&label=PyPI&logo=pypi&logoColor=white&color=3775A9
[pypi-url]: https://pypi.org/project/assistlexflow/2.0.0/
[npm-shield]: https://img.shields.io/npm/v/assistlexflow?style=for-the-badge&label=npm&logo=npm&logoColor=white&color=CB3837
[npm-url]: https://www.npmjs.com/package/assistlexflow/v/2.0.0
[native-shield]: https://img.shields.io/badge/Native-C99%20%2F%20C%2B%2B20-00599C.svg?style=for-the-badge&logo=cplusplus&logoColor=white
[typescript-shield]: https://img.shields.io/badge/Types-TypeScript-3178C6.svg?style=for-the-badge&logo=typescript&logoColor=white
[license-shield]: https://img.shields.io/badge/license-GPL--3.0--only-blue.svg?style=for-the-badge
[license-url]: https://github.com/TahsinCr/assistlexflow/blob/main/LICENSE
[api-url]: https://github.com/TahsinCr/assistlexflow/blob/main/docs/API.md
[fork-url]: https://github.com/TahsinCr/assistlexflow/fork
[issues-url]: https://github.com/TahsinCr/assistlexflow/issues
