# AssistLexFlow Benchmarks

Kalıcı C++20 performans, token optimizasyonu ve kalite doğrulama benchmark paketi.

## Kapsam

| Paket | Amaç |
|---|---|
| `micro` | `RequestOptimizer` (`1 KB`–`1 MB`, passthrough / compact / full), `RelayServer` loopback ek yükü ve 8 eşzamanlı SSE akış hızı |
| `tool-compact` | Gerçek TR/EN araç çağrılarında biçimlendirilmiş JSON çıktı sıkıştırmasının doğruluk (`ok`) ve prefill kazancı |
| `dedup` | Çok turlu oturumda tekrarlanan büyük araç çıktılarının tekilleştirilmesiyle kazanılan token ve korunan doğruluk |
| `kv-prefix` | 12 araç şemalı 4 turlu sohbetlerde kanonik araç sıralama + şema budamanın `cache_n` (KV önbellek isabeti) ve prefill süresi etkisi |
| `prune` | Uzun oturumda eski araç çıktılarının baş/son önizlemeli budanması (`keep_recent_tool_turns=1`) ve bağlam hatırlama doğruluğu |
| `multi-slot` | `--parallel 2 --kv-unified` altında canlı ses (`X-AssistLexFlow-Slot: 0`) ile arka plan agent (`Slot: 1`) KV-cache izolasyonu |

## Çalıştırma

Tek model (varsayılan `data/models/Qwen3.5-2B-Q4_K_S.gguf`):

```sh
./build/cuda/bin/assistlexflow_bench --suite all --device CUDA0 --out-dir benchmarks/reports/qwen2b
```

Çoklu model ailesi karşılaştırması (`Qwen3.5 MTP`, `Gemma 4 E2B/E4B`, `Nemotron 3.5 Bolt + DFlash`):

```sh
./build/cuda/bin/assistlexflow_bench \
  --suite tool-compact,dedup,kv-prefix,prune,multi-slot \
  --device CUDA0 --rounds 2 --context 65536 --reasoning off \
  --model qwen-2b=data/models/Qwen3.5-2B-Q4_K_S.gguf,spec=draft-mtp,draft_n=3 \
  --model qwen-4b=/path/to/Qwen3.5-4B-Q4_K_S.gguf,spec=draft-mtp,draft_n=3,kv=q8_0,fit=off \
  --model gemma-e2b=/path/to/gemma-4-E2B-it-Q4_K_S.gguf \
  --model gemma-e4b=/path/to/gemma-4-E4B-it-Q4_K_S.gguf,kv=q8_0,fit=off \
  --model nemotron-bolt=/path/to/Nemotron-3.5-Bolt-E4B-Artemis-Q3_K_XL.gguf,spec=draft-dflash,draft=/path/to/dflash-NVIDIA-Nemotron-3.5-Bolt-E4B-Q8_0.gguf,kv=q8_0,fit=off \
  --out-dir benchmarks/reports/multi-family-cuda
```

Çıktılar seçilen dizine `report.json` ve `report.md` olarak yazılır.
