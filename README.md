# Mixxx Keylock & Loop Quality Lab (WebAssembly)

Static, client-side WebAssembly demo comparing Mixxx keylock scalers and loop-joining methods directly in the browser on built-in CC0 test signals or any local audio file you drop in.

## Included DSP Engines (`dsp.wasm`, 127 KB)
- **Mixxx Linear** — old variable-length `ReadAheadManager` crossfade vs. PR #108 fixed 256-frame (5.8 ms) crossfade
- **Signalsmith Stretch v1.3.2** (MIT, Mixxx PR #15902 revision `ca2d43712e`, Default preset) — old variable vs. fixed 5.8 ms crossfade
- **Bungee Basic v2.4.15** (MPL-2.0, unpatched Mixxx PR #105 / #16435 + fixed 5.8 ms crossfade)
- **Bungee Basic v2.4.15 + `spliceGrain()` + `LoopJumpSearch`** (MPL-2.0, Mixxx fork PR #117)

## MPL-2.0 Source Notice
The WebAssembly binary (`dsp.wasm`) includes Bungee Basic v2.4.15 (`https://github.com/kupix/bungee`, commit `7354c0c6`) modified with [`bungee-splice-grain.patch`](bungee-splice-grain.patch) and wrapped by [`dsp.cpp`](dsp.cpp), licensed under MPL-2.0 ([`LICENSE-MPL-2.0.txt`](LICENSE-MPL-2.0.txt)).
