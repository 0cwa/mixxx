/* Mixxx Keylock & Loop Quality Lab — Client-side WebAssembly DSP + Blind Tester + Explorer */
(() => {
  'use strict';

  const SR = 44100;
  const ENGINES = {
    0: { id: 0, name: 'Linear (old Mixxx variable fade)', short: 'Linear (var fade)' },
    1: { id: 1, name: 'Linear (PR #108 5.8 ms fade)', short: 'Linear (5.8 ms fade)' },
    2: { id: 2, name: 'Signalsmith (old variable fade)', short: 'Signalsmith (var fade)' },
    3: { id: 3, name: 'Signalsmith (PR #108 5.8 ms fade)', short: 'Signalsmith (5.8 ms fade)' },
    4: { id: 4, name: 'Bungee v2.4.15 unpatched (PR #105 + 5.8 ms fade)', short: 'Bungee (5.8 ms fade)' },
    5: { id: 5, name: 'Bungee + spliceGrain exact end (PR #117)', short: 'Bungee splice (exact)' },
    6: { id: 6, name: 'Bungee + spliceGrain + JumpSearch (PR #117)', short: 'Bungee splice (search)' },
  };
  const ENGINE_SETS = {
    core: [0, 1, 3, 6],
    all: [0, 1, 2, 3, 4, 6],
    bungee: [1, 4, 6],
  };
  const BANDS = [
    [20, 80, 'Sub'], [80, 200, 'Bass'], [200, 600, 'Low-Mid'],
    [600, 2000, 'Mid'], [2000, 6000, 'Hi-Mid'], [6000, 16000, 'High']
  ];

  let M = null; // WASM module
  let actx = null;
  const $ = id => document.getElementById(id);

  // ---------------- Synthetic CC0 Built-In Audio Generators ----------------
  function genSine180() {
    const N = SR * 4;
    const L = new Float32Array(N), R = new Float32Array(N);
    for (let i = 0; i < N; i++) {
      const v = 0.45 * Math.sin(2 * Math.PI * 440 * i / SR);
      L[i] = R[i] = v;
    }
    return {
      id: 'sine180', title: '440 Hz Sine (180° opposite phase)',
      sub: '251.1 ms loop · exact reproduction of PR #15902 sine dip check',
      sr: SR, L, R, loopStart: SR, loopFrames: 11075, durSec: 2.6
    };
  }

  function genDrumGroove() {
    // Deterministic stereo 128 BPM kick + snare + hi-hat + warm bass pulse (CC0 synthetic)
    const bpm = 128, beatFrames = Math.round(SR * 60 / bpm); // 20672
    const N = SR * 5;
    const L = new Float32Array(N), R = new Float32Array(N);
    let seed = 1337;
    const rand = () => { seed = (seed * 1664525 + 1013904223) >>> 0; return (seed / 0xffffffff) * 2 - 1; };
    for (let i = 0; i < N; i++) {
      const b = Math.floor(i / beatFrames);
      const t = (i % beatFrames) / SR;
      const tHalf = (i % Math.round(beatFrames / 2)) / SR;
      // Kick on every beat (sharp click + pitch-swept 150->48 Hz body)
      const kickEnv = Math.exp(-t * 14);
      const kickClick = Math.exp(-t * 280) * Math.sin(2 * Math.PI * 1900 * t) * 0.35;
      const kickPhase = 2 * Math.PI * (48 * t + (110 / 26) * (1 - Math.exp(-t * 26)));
      const kick = 0.55 * kickEnv * Math.sin(kickPhase) + kickClick;
      // Snare on odd beats (body 185 Hz + crisp noise)
      let snare = 0;
      if (b % 2 === 1) {
        const sEnv = Math.exp(-t * 20);
        const sNoise = Math.exp(-t * 32) * rand() * 0.32;
        snare = 0.28 * sEnv * Math.sin(2 * Math.PI * 185 * t) + sNoise;
      }
      // Off-beat 8th hi-hat (slight stereo pan)
      const hatEnv = Math.exp(-tHalf * 95);
      const hat = hatEnv * (rand() - 0.5 * rand()) * 0.16;
      // Continuous bass drone underneath (tests tonal continuity across beat!)
      const bassNote = (b % 4 < 2) ? 65.41 : 73.42; // C2 / D2
      const bass = 0.18 * Math.sin(2 * Math.PI * bassNote * i / SR) + 0.08 * Math.sin(4 * Math.PI * bassNote * i / SR);

      const m = kick + snare + bass;
      L[i] = Math.tanh((m + hat * 1.15) * 0.85);
      R[i] = Math.tanh((m + hat * 0.85) * 0.85);
    }
    return {
      id: 'drums', title: 'Punchy Drum & Bass Groove (128 BPM)',
      sub: '1-beat loop · tests kick punch, snare/hat transients & continuous bass',
      sr: SR, L, R, loopStart: beatFrames * 2, loopFrames: beatFrames, durSec: 3.4
    };
  }

  function genWarmPad() {
    // Rich detuned harmonic chord pad (A minor 9) — stresses phase cancellation like Stasis
    const N = SR * 5;
    const L = new Float32Array(N), R = new Float32Array(N);
    const freqs = [110.0, 164.81, 220.0, 261.63, 329.63, 392.0, 493.88];
    for (let i = 0; i < N; i++) {
      const t = i / SR;
      let sl = 0, sr_ = 0;
      const lfo = 1.0 + 0.12 * Math.sin(2 * Math.PI * 0.45 * t);
      for (let f = 0; f < freqs.length; f++) {
        const base = freqs[f];
        const amp = (0.20 / Math.sqrt(f + 1)) * lfo;
        sl += amp * (Math.sin(2 * Math.PI * (base * 0.9985) * t + f) + 0.35 * Math.sin(4 * Math.PI * base * t));
        sr_ += amp * (Math.sin(2 * Math.PI * (base * 1.0015) * t + f * 1.3) + 0.35 * Math.sin(4 * Math.PI * base * t));
      }
      L[i] = sl * 0.55;
      R[i] = sr_ * 0.55;
    }
    return {
      id: 'pad', title: 'Sustained Chord Pad (Am9)',
      sub: '419.6 ms loop · sustained harmonics that cancel heavily on crossfades',
      sr: SR, L, R, loopStart: SR, loopFrames: 18503, durSec: 3.4
    };
  }

  function genVocalFormant() {
    // Synthetic vowel-formant phrase (sawtooth excitation -> 3 resonant formants) for −15% / ±40% clarity tests
    const N = SR * 5;
    const L = new Float32Array(N), R = new Float32Array(N);
    // Simple 2-pole resonators
    const bq = () => ({ y1: 0, y2: 0 });
    const f1 = bq(), f2 = bq(), f3 = bq();
    let ph = 0;
    const procRes = (st, x, freq, bw) => {
      const r = Math.exp(-Math.PI * bw / SR);
      const a1 = -2 * r * Math.cos(2 * Math.PI * freq / SR);
      const a2 = r * r;
      const g = (1 - r) * 0.8;
      const y = g * x - a1 * st.y1 - a2 * st.y2;
      st.y2 = st.y1; st.y1 = y;
      return y;
    };
    for (let i = 0; i < N; i++) {
      const t = i / SR;
      // Gentle vibrato around 196 Hz (G3)
      const f0 = 196.0 * (1 + 0.012 * Math.sin(2 * Math.PI * 5.2 * t));
      ph = (ph + f0 / SR) % 1.0;
      const glottal = (2 * ph - 1) * 0.6;
      // Vowel morph ("ah" <-> "oo")
      const m = 0.5 + 0.5 * Math.sin(2 * Math.PI * 0.8 * t);
      const y = procRes(f1, glottal, 520 + 220 * m, 80) * 1.0
              + procRes(f2, glottal, 950 + 550 * m, 110) * 0.7
              + procRes(f3, glottal, 2450 + 250 * m, 160) * 0.35;
      L[i] = Math.tanh(y * 1.4) * 0.45;
      R[i] = Math.tanh(y * 1.4) * 0.45;
    }
    return {
      id: 'vocal', title: 'Vocal-Formant Phrase (120 BPM)',
      sub: '500 ms loop · stresses −15% tremolo / ±40% formant smoothness',
      sr: SR, L, R, loopStart: SR, loopFrames: 22050, durSec: 3.4
    };
  }

  function genClickTrain() {
    const N = SR * 4, beat = 14700; // 333.3 ms
    const L = new Float32Array(N), R = new Float32Array(N);
    for (let pos = 0; pos < N; pos += beat) {
      for (let k = 0; k < 24 && pos + k < N; k++) {
        const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * k / 24);
        const v = 0.85 * w * Math.sin(2 * Math.PI * 2200 * k / SR);
        L[pos + k] = R[pos + k] = v;
      }
    }
    return {
      id: 'clicks', title: 'Impulse Click Train',
      sub: '333.3 ms loop · exposes transient smearing, pre-echo & timing offset',
      sr: SR, L, R, loopStart: beat * 2, loopFrames: beat, durSec: 2.8
    };
  }

  const PRESETS = [genSine180(), genDrumGroove(), genWarmPad(), genVocalFormant(), genClickTrain()];

  // ---------------- WASM Render Wrapper & Analysis ----------------
  function wasmRender(track, loopStart, loopFrames, tempo, cbFrames, mode, outFrames) {
    const t0 = performance.now();
    const inN = track.L.length;
    const pInL = M._malloc(inN * 4), pInR = M._malloc(inN * 4);
    const pOutL = M._malloc(outFrames * 4), pOutR = M._malloc(outFrames * 4);
    M.HEAPF32.set(track.L, pInL >> 2);
    M.HEAPF32.set(track.R, pInR >> 2);
    M._render_loop(pInL, pInR, inN, track.sr, loopStart, loopFrames, tempo, cbFrames, mode, pOutL, pOutR, outFrames);
    const outL = new Float32Array(M.HEAPF32.buffer, pOutL, outFrames).slice();
    const outR = new Float32Array(M.HEAPF32.buffer, pOutR, outFrames).slice();
    const jumpOff = M._get_last_jump_offset();
    M._free(pInL); M._free(pInR); M._free(pOutL); M._free(pOutR);
    return { L: outL, R: outR, jumpOff, renderMs: performance.now() - t0 };
  }

  function toMono(L, R) {
    const m = new Float32Array(L.length);
    for (let i = 0; i < L.length; i++) m[i] = 0.5 * (L[i] + R[i]);
    return m;
  }
  function calcRms(arr, start, len) {
    const s = Math.max(0, start), e = Math.min(arr.length, s + len);
    if (e <= s) return 1e-9;
    let acc = 0;
    for (let i = s; i < e; i++) acc += arr[i] * arr[i];
    return Math.sqrt(acc / (e - s));
  }

  // Radix-2 FFT in JS for live 6-band spectral diff
  function fftReal(sig, start, N) {
    const re = new Float64Array(N), im = new Float64Array(N);
    for (let i = 0; i < N; i++) {
      const idx = start + i;
      const w = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / N);
      re[i] = (idx >= 0 && idx < sig.length ? sig[idx] : 0) * w;
    }
    for (let i = 1, j = 0; i < N; i++) {
      let bit = N >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) { let t = re[i]; re[i] = re[j]; re[j] = t; }
    }
    for (let len = 2; len <= N; len <<= 1) {
      const ang = -2 * Math.PI / len, wRe = Math.cos(ang), wIm = Math.sin(ang);
      for (let i = 0; i < N; i += len) {
        let cRe = 1, cIm = 0;
        for (let j = 0; j < len / 2; j++) {
          const uRe = re[i + j], uIm = im[i + j];
          const vRe = re[i + j + len / 2] * cRe - im[i + j + len / 2] * cIm;
          const vIm = re[i + j + len / 2] * cIm + im[i + j + len / 2] * cRe;
          re[i + j] = uRe + vRe; im[i + j] = uIm + vIm;
          re[i + j + len / 2] = uRe - vRe; im[i + j + len / 2] = uIm - vIm;
          const nRe = cRe * wRe - cIm * wIm;
          cIm = cRe * wIm + cIm * wRe; cRe = nRe;
        }
      }
    }
    return { re, im };
  }

  function calcBandDb(mono, sr, start, length) {
    const N = 2048;
    const acc = new Float64Array(BANDS.length);
    let cnt = 0;
    const step = Math.max(256, Math.min(N >> 1, Math.floor(length / 5)));
    for (let c = start; c < start + length; c += step) {
      if (c - N / 2 < 0 || c + N / 2 > mono.length) continue;
      const { re, im } = fftReal(mono, c - N / 2, N);
      for (let bi = 0; bi < BANDS.length; bi++) {
        const k0 = Math.max(1, Math.floor(BANDS[bi][0] * N / sr));
        const k1 = Math.min(N / 2, Math.floor(BANDS[bi][1] * N / sr));
        let p = 0;
        for (let k = k0; k <= k1; k++) p += re[k] * re[k] + im[k] * im[k];
        acc[bi] += p;
      }
      cnt++;
    }
    return Array.from(acc, v => 10 * Math.log10(v / Math.max(1, cnt) + 1e-20));
  }

  function extractJoinViz(mono, sr, wrapIdx, scale) {
    const bins = 220;
    const start = Math.round(wrapIdx - 0.045 * sr);
    const total = Math.round(0.110 * sr);
    const step = total / bins;
    const min = new Float32Array(bins), max = new Float32Array(bins), env = new Float32Array(bins);
    for (let b = 0; b < bins; b++) {
      const p0 = Math.max(0, Math.floor(start + b * step));
      const p1 = Math.min(mono.length, Math.max(p0 + 1, Math.floor(start + (b + 1) * step)));
      let mn = 1e9, mx = -1e9, sq = 0;
      for (let i = p0; i < p1; i++) {
        const v = mono[i] * scale;
        if (v < mn) mn = v; if (v > mx) mx = v; sq += v * v;
      }
      min[b] = mn > 1e8 ? 0 : mn;
      max[b] = mx < -1e8 ? 0 : mx;
      env[b] = Math.sqrt(sq / Math.max(1, p1 - p0));
    }
    return { min, max, env };
  }

  function analyzeRendered(track, loopStart, loopFrames, tempo, rendered, refMono, refBands, refBodyRms, refVizScale) {
    const sr = track.sr;
    const Lout = Math.max(64, Math.round(loopFrames / tempo));
    const mono = toMono(rendered.L, rendered.R);
    const wrapK = (3 * Lout + Math.round(0.07 * sr) < mono.length) ? 3 : (2 * Lout + Math.round(0.07 * sr) < mono.length ? 2 : 1);
    const wrapIdx = wrapK * Lout;

    const bodyStart = Math.min(Lout, Math.max(0, mono.length - Lout));
    const bodyLen = Math.min(mono.length - bodyStart - 1024, 3 * Lout);
    const curRms = calcRms(mono, bodyStart, Math.max(512, bodyLen));
    const rmsDelta = 20 * Math.log10((curRms + 1e-12) / (refBodyRms + 1e-12));

    const bandsCur = calcBandDb(mono, sr, bodyStart, Math.max(2048, bodyLen));
    const bandDiff = bandsCur.map((v, i) => +(v - refBands[i] - rmsDelta).toFixed(2));

    const atkWin = Math.round(0.010 * sr), pkWin = Math.round(0.015 * sr);
    const atkCur = calcRms(mono, wrapIdx, atkWin);
    const atkRef = calcRms(refMono, wrapIdx, atkWin);
    const atkDb = +(20 * Math.log10((atkCur + 1e-12) / (atkRef + 1e-12)) - rmsDelta).toFixed(2);

    let pkC = 0, pkR = 0;
    for (let i = 0; i < pkWin && wrapIdx + i < mono.length && wrapIdx + i < refMono.length; i++) {
      pkC = Math.max(pkC, Math.abs(mono[wrapIdx + i]));
      pkR = Math.max(pkR, Math.abs(refMono[wrapIdx + i]));
    }
    const pkDb = +(20 * Math.log10((pkC + 1e-12) / (pkR + 1e-12)) - rmsDelta).toFixed(2);

    // Worst 4 ms dip in [-15 ms .. +15 ms]
    let worstDip = 0;
    const dipW = Math.round(0.004 * sr);
    for (let ms = -15; ms <= 15; ms += 2) {
      const p = wrapIdx + Math.round(ms * sr / 1000);
      const rc = calcRms(mono, p, dipW);
      const rr = (track.id === 'sine180') ? curRms : calcRms(refMono, p, dipW);
      const dd = 20 * Math.log10((rc + 1e-12) / (rr + 1e-12)) - (track.id === 'sine180' ? 0 : rmsDelta);
      if (dd < worstDip) worstDip = dd;
    }

    const gainNorm = refBodyRms / Math.max(curRms, 1e-9);
    const viz = extractJoinViz(mono, sr, wrapIdx, refVizScale * gainNorm);
    return {
      viz, bandDiff, atkDb, pkDb, dipDb: +worstDip.toFixed(2),
      jumpOff: rendered.jumpOff, renderMs: +rendered.renderMs.toFixed(1), gainNorm
    };
  }

  function computeLoopPlan(loopFrames, tempo, sr) {
    const LoutFloat = Math.max(64, loopFrames / tempo);
    // Render an even number of steady-state loop passes so Web Audio loops on an exact
    // beat boundary (no rhythmic glitch after N wraps) and 180° phase-continued loops
    // (e.g. 440 Hz opposite-phase sine on Bungee spliceGrain) return in phase.
    const minPasses = LoutFloat > 2.0 * sr ? 2 : 4;
    let loopPasses = Math.max(minPasses, Math.min(16, Math.round((3.8 * sr) / LoutFloat)));
    if (loopPasses % 2 !== 0) loopPasses += 1;
    // Place the Web Audio loop seam away from Mixxx loop wraps (k * Lout) and off-beat 8ths (0.5).
    const loopStartFrame = Math.round(1.65 * LoutFloat);
    const loopLenFrames = Math.round(loopPasses * LoutFloat);
    const loopEndFrame = loopStartFrame + loopLenFrames;
    const spliceFrames = Math.min(256, Math.max(32, Math.floor(LoutFloat * 0.15)));
    const outFrames = loopEndFrame + 64;
    return {
      LoutFloat,
      loopPasses,
      loopStartFrame,
      loopEndFrame,
      spliceFrames,
      outFrames,
      loopStartSec: loopStartFrame / sr,
      loopEndSec: loopEndFrame / sr,
    };
  }

  function wrapLoopOffset(posSec, loopStartSec, loopEndSec) {
    if (loopEndSec > loopStartSec && posSec >= loopEndSec) {
      return loopStartSec + ((posSec - loopStartSec) % (loopEndSec - loopStartSec));
    }
    return Math.max(0, posSec);
  }

  function makeAudioBuffer(L, R, sr, gain, loopPlan = null) {
    actx = actx || new AudioContext();
    const clamp = v => Math.max(-0.98, Math.min(0.98, v));
    if (loopPlan) {
      const len = Math.min(L.length, loopPlan.loopEndFrame);
      const buf = actx.createBuffer(2, len, sr);
      const bL = buf.getChannelData(0), bR = buf.getChannelData(1);
      const fadeIn = Math.min(64, Math.max(1, loopPlan.loopStartFrame - loopPlan.spliceFrames));
      for (let i = 0; i < len; i++) {
        const e = i < fadeIn ? (i / fadeIn) : 1;
        bL[i] = clamp(L[i] * gain * e);
        bR[i] = clamp(R[i] * gain * e);
      }
      // Smoothly crossfade the last spliceFrames before loopEndFrame into the identical
      // musical position leading up to loopStartFrame so Web Audio's wrap is click-free.
      const sp = Math.min(loopPlan.spliceFrames, loopPlan.loopStartFrame, len - loopPlan.loopStartFrame);
      for (let i = 0; i < sp; i++) {
        const w = 0.5 - 0.5 * Math.cos(Math.PI * (i + 1) / (sp + 1));
        const dst = len - sp + i;
        const src = loopPlan.loopStartFrame - sp + i;
        bL[dst] = bL[dst] * (1 - w) + clamp(L[src] * gain) * w;
        bR[dst] = bR[dst] * (1 - w) + clamp(R[src] * gain) * w;
      }
      return buf;
    }
    const buf = actx.createBuffer(2, L.length, sr);
    const bL = buf.getChannelData(0), bR = buf.getChannelData(1);
    const fadeIn = Math.min(256, L.length >> 3), fadeOut = Math.min(1024, L.length >> 2);
    for (let i = 0; i < L.length; i++) {
      let e = 1;
      if (i < fadeIn) e = i / fadeIn;
      else if (i >= L.length - fadeOut) e = (L.length - 1 - i) / fadeOut;
      bL[i] = clamp(L[i] * gain * e);
      bR[i] = clamp(R[i] * gain * e);
    }
    return buf;
  }

  async function decodeUploadedFile(file) {
    actx = actx || new AudioContext();
    const ab = await file.arrayBuffer();
    const dec = await actx.decodeAudioData(ab);
    // Keep up to 12 seconds centered or from start so WASM stays instant & lightweight
    const maxF = Math.min(dec.length, dec.sampleRate * 12);
    const L = dec.getChannelData(0).slice(0, maxF);
    const R = (dec.numberOfChannels > 1 ? dec.getChannelData(1) : dec.getChannelData(0)).slice(0, maxF);
    const sr = dec.sampleRate;
    const loopStart = Math.min(Math.round(sr * 1.0), Math.floor(maxF * 0.25));
    const loopFrames = Math.min(Math.round(sr * 0.45), Math.floor((maxF - loopStart) * 0.5));
    return {
      id: 'user-' + Date.now(),
      title: file.name.replace(/\.[^.]+$/, ''),
      sub: `Uploaded (${(maxF / sr).toFixed(1)} s @ ${(sr / 1000).toFixed(1)} kHz)`,
      sr, L, R, loopStart, loopFrames: Math.max(2048, loopFrames), durSec: 3.4, isUser: true
    };
  }

  // ---------------- Shared Waveform Join Canvas Renderer ----------------
  function cssVar(name, fb) {
    return getComputedStyle(document.documentElement).getPropertyValue(name).trim() || fb;
  }

  function setupBands(containerId, prefix) {
    const el = $(containerId);
    el.innerHTML = '';
    BANDS.forEach((b, i) => {
      const c = document.createElement('div');
      c.className = 'bcol';
      c.innerHTML = `<div class="bbar-wrap"><div class="bbar-mid"></div><div class="bbar-fill" id="${prefix}-bf-${i}"></div></div><div class="bval" id="${prefix}-bv-${i}">0.00</div><div class="blbl">${b[2]}</div>`;
      el.appendChild(c);
    });
  }

  function updateBandBars(prefix, diffArr) {
    BANDS.forEach((_, i) => {
      const v = diffArr ? diffArr[i] : 0;
      const cl = Math.max(-3, Math.min(3, v));
      const pct = (Math.abs(cl) / 3) * 50;
      const fill = $(`${prefix}-bf-${i}`);
      if (v >= 0) { fill.style.top = (50 - pct) + '%'; fill.style.height = pct + '%'; fill.style.background = cssVar('--good', '#34d399'); }
      else { fill.style.top = '50%'; fill.style.height = pct + '%'; fill.style.background = cssVar('--warn', '#f59e0b'); }
      $(`${prefix}-bv-${i}`).textContent = (v >= 0 ? '+' : '') + v.toFixed(2);
    });
  }

  function drawJoinCanvas(canvas, refViz, curViz, zoomL, zoomR, dragA, dragB, zoomLabelEl) {
    const ctx = canvas.getContext('2d');
    const W = canvas.width, H = canvas.height;
    const topPad = 20, midY = topPad + (H - topPad) / 2, ampH = (H - topPad) * 0.43;
    const cBg = cssVar('--bg', '#0e1014'), cBorder = cssVar('--border', '#2a3042');
    const cMuted = cssVar('--muted', '#939bb3'), cAcc = cssVar('--accent', '#4f8cff');
    const cDanger = cssVar('--danger', '#f87171'), cPurp = cssVar('--purple', '#a78bfa');

    ctx.fillStyle = cBg; ctx.fillRect(0, 0, W, H);
    const binToMs = b => -45 + (b / 220) * 110;
    const msL = binToMs(zoomL), msR = binToMs(zoomR);
    if (zoomLabelEl) zoomLabelEl.textContent = `${msL.toFixed(0)} .. ${msR >= 0 ? '+' : ''}${msR.toFixed(0)} ms`;

    ctx.strokeStyle = cBorder; ctx.lineWidth = 1;
    ctx.beginPath(); ctx.moveTo(0, midY); ctx.lineTo(W, midY); ctx.stroke();

    const xOf = b => ((b - zoomL) / Math.max(1, zoomR - zoomL)) * W;
    const stepMs = (msR - msL) < 35 ? 5 : 10;
    ctx.font = '11px monospace';
    for (let m = Math.ceil(msL / stepMs) * stepMs; m <= msR; m += stepMs) {
      const x = xOf(((m + 45) / 110) * 220);
      ctx.strokeStyle = m === 0 ? cDanger : cBorder;
      ctx.lineWidth = m === 0 ? 1.6 : 0.7;
      ctx.beginPath(); ctx.moveTo(x, topPad); ctx.lineTo(x, H); ctx.stroke();
      if (x < W - 40) {
        ctx.fillStyle = m === 0 ? cDanger : cMuted;
        ctx.fillText((m > 0 ? '+' : '') + m + 'ms', x + 3, 13);
      }
    }

    const paint = (viz, col, alpha, ghost) => {
      if (!viz) return;
      const b0 = Math.max(0, Math.floor(zoomL)), b1 = Math.min(219, Math.ceil(zoomR));
      ctx.save();
      ctx.beginPath();
      for (let i = b0; i <= b1; i++) {
        const x = xOf(i), y = midY - Math.max(-1, Math.min(1, viz.max[i])) * ampH;
        if (i === b0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      }
      for (let i = b1; i >= b0; i--) {
        ctx.lineTo(xOf(i), midY - Math.max(-1, Math.min(1, viz.min[i])) * ampH);
      }
      ctx.closePath();
      ctx.globalAlpha = alpha; ctx.fillStyle = col; ctx.fill();

      ctx.globalAlpha = ghost ? 0.65 : 0.95;
      ctx.strokeStyle = col; ctx.lineWidth = ghost ? 1.3 : 2.0;
      if (ghost) ctx.setLineDash([4, 3]);
      ctx.beginPath();
      for (let i = b0; i <= b1; i++) {
        const x = xOf(i), y = midY - Math.min(1, viz.env[i] * 1.45) * ampH;
        if (i === b0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      }
      ctx.stroke();
      ctx.restore();
    };

    paint(refViz, cMuted, 0.16, true);
    if (curViz) paint(curViz, cAcc, 0.28, false);

    if (dragA !== null && dragB !== null) {
      const x1 = xOf(Math.min(dragA, dragB)), x2 = xOf(Math.max(dragA, dragB));
      ctx.save(); ctx.fillStyle = cPurp; ctx.globalAlpha = 0.22;
      ctx.fillRect(x1, topPad, x2 - x1, H - topPad); ctx.restore();
    }
  }

  function bindJoinZoom(canvas, getZoom, setZoom, redraw) {
    let dA = null, dB = null;
    const toBin = e => {
      const r = canvas.getBoundingClientRect();
      const f = Math.max(0, Math.min(1, (e.clientX - r.left) / r.width));
      const [zL, zR] = getZoom();
      return zL + f * (zR - zL);
    };
    canvas.onpointerdown = e => { canvas.setPointerCapture(e.pointerId); dA = dB = toBin(e); redraw(dA, dB); };
    canvas.onpointermove = e => { if (dA !== null) { dB = toBin(e); redraw(dA, dB); } };
    canvas.onpointerup = () => {
      if (dA !== null && dB !== null && Math.abs(dB - dA) > 4) {
        setZoom(Math.max(0, Math.min(dA, dB)), Math.min(220, Math.max(dA, dB)));
      }
      dA = dB = null; redraw(null, null);
    };
    canvas.ondblclick = () => { setZoom(0, 220); redraw(null, null); };
  }

  // ---------------- TAB 1: BLIND A/B/C/D TEST ----------------
  const blindTracks = PRESETS.slice();
  let blindRows = []; // [{track, shuffledIds, cache:{}, ref:{}, pickedLetter}]
  let blindSrc = null, blindToken = 0, blindCurRow = -1, blindCurKey = null;
  let blindStartT = 0, blindStartOff = 0, blindCurLoopStart = 0, blindCurLoopEnd = 0;
  let blindSlow = false, blindRevealed = false, blindHideClips = false;
  let blindZoomL = 0, blindZoomR = 220, blindSelRow = 0, blindSelSlot = 0;

  function shuffleArray(arr) {
    const a = arr.slice();
    for (let i = a.length - 1; i > 0; i--) {
      const j = Math.floor(Math.random() * (i + 1));
      [a[i], a[j]] = [a[j], a[i]];
    }
    return a;
  }

  function stopBlind() {
    blindToken++;
    if (blindSrc) { blindSrc.onended = null; try { blindSrc.stop(); } catch (_) {} blindSrc = null; }
    document.querySelectorAll('#blind-rows button[aria-pressed]').forEach(b => b.setAttribute('aria-pressed', 'false'));
    blindCurKey = null;
  }

  function rebuildBlindRows(keepTracks = true) {
    stopBlind();
    const setIds = ENGINE_SETS[$('blind-set').value] || ENGINE_SETS.core;
    blindRows = blindTracks.map(track => ({
      track,
      engines: shuffleArray(setIds),
      cache: {},
      ref: null,
      picked: null,
    }));
    blindRevealed = false;
    blindSelRow = 0;
    blindSelSlot = 0;
    $('blind-reveal').textContent = 'Reveal names';
    renderBlindUI();
    $('blind-status').textContent = 'Ready (renders on demand in WebAssembly)';
  }

  function renderBlindUI() {
    const host = $('blind-rows');
    host.innerHTML = '';
    blindRows.forEach((row, rIdx) => {
      const div = document.createElement('div');
      div.className = 'row' + (rIdx === blindSelRow ? ' selected' : '');
      const title = blindHideClips && !blindRevealed ? `Mystery Clip ${rIdx + 1}` : row.track.title;
      const sub = blindHideClips && !blindRevealed
        ? `${(row.track.loopFrames / row.track.sr * 1000).toFixed(1)} ms loop · source hidden`
        : row.track.sub;
      let btns = `<button class="orig-btn" data-r="${rIdx}" data-slot="orig" aria-pressed="false">Original</button>`;
      row.engines.forEach((eid, sIdx) => {
        const L = 'ABCDEFGH'[sIdx];
        const label = blindRevealed ? `${L}: ${ENGINES[eid].short}` : L;
        btns += `<button class="ver-btn" data-r="${rIdx}" data-slot="${sIdx}" aria-pressed="false">${label}</button>`;
      });
      // Pick favourite dropdown / stars
      let pickHtml = `<select class="pick-sel" data-r="${rIdx}" title="Record your favourite for this row" style="padding:5px 8px;font-size:12px">
        <option value="">★ Pick…</option>`;
      row.engines.forEach((eid, sIdx) => {
        const L = 'ABCDEFGH'[sIdx];
        const sel = row.picked === L ? ' selected' : '';
        pickHtml += `<option value="${L}"${sel}>★ ${L}${blindRevealed ? ' (' + ENGINES[eid].short + ')' : ''}</option>`;
      });
      pickHtml += `<option value="tie"${row.picked === 'tie' ? ' selected' : ''}>★ Tie / Same</option></select>`;

      div.innerHTML = `<div class="row-info"><div class="row-title">${title}</div><div class="row-sub">${sub}</div></div><div class="row-btns">${btns}${pickHtml}</div>`;
      host.appendChild(div);
    });

    host.querySelectorAll('button[data-r]').forEach(btn => {
      btn.onclick = () => playBlindSlot(parseInt(btn.dataset.r, 10), btn.dataset.slot, btn);
    });
    host.querySelectorAll('select.pick-sel').forEach(sel => {
      sel.onchange = () => { blindRows[parseInt(sel.dataset.r, 10)].picked = sel.value || null; };
    });
  }

  function ensureBlindRef(row) {
    if (row.ref) return row.ref;
    const t = row.track;
    const tempo = parseFloat($('blind-tempo').value);
    const plan = computeLoopPlan(t.loopFrames, tempo, t.sr);
    const outF = plan.outFrames;
    const Lout = Math.max(64, Math.round(plan.LoutFloat));
    const origOutF = Math.min(outF, Math.max(128, Math.floor((t.L.length - t.loopStart - 2) / tempo)));
    const origOut = wasmRender(t, t.loopStart, t.loopFrames, tempo, 1024, 7, origOutF);
    // Ideal beat reference for metrics/ghost waveform: at 1.0x repeat untouched loop segment; otherwise use linear fixed 5.8ms
    let refMono;
    if (Math.abs(tempo - 1.0) < 1e-4) {
      refMono = new Float32Array(outF);
      for (let i = 0; i < outF; i++) {
        const idx = t.loopStart + (i % t.loopFrames);
        refMono[i] = idx < t.L.length ? 0.5 * (t.L[idx] + t.R[idx]) : 0;
      }
    } else {
      const lin = wasmRender(t, t.loopStart, t.loopFrames, tempo, 1024, 1, outF);
      refMono = toMono(lin.L, lin.R);
    }
    const wrapK = (3 * Lout + Math.round(0.07 * t.sr) < outF) ? 3 : 1;
    const wrapIdx = wrapK * Lout;
    let pk = 1e-6;
    for (let i = Math.max(0, wrapIdx - 2000); i < Math.min(outF, wrapIdx + 3000); i++) pk = Math.max(pk, Math.abs(refMono[i]));
    const vizScale = 0.95 / pk;
    const bodyStart = Math.min(Lout, Math.max(0, outF - Lout));
    const bodyLen = Math.min(outF - bodyStart - 1024, 3 * Lout);
    const refBodyRms = calcRms(refMono, bodyStart, Math.max(512, bodyLen));
    // Compute refBands from continuous unlooped source segment to avoid raw hard-cut sub-bass artifacts
    const srcMono = toMono(t.L, t.R);
    const refBands = Math.abs(tempo - 1.0) < 1e-4
      ? calcBandDb(srcMono, t.sr, t.loopStart, t.loopFrames)
      : calcBandDb(refMono, t.sr, bodyStart, Math.max(2048, bodyLen));
    const origRms = calcRms(toMono(origOut.L, origOut.R), 0, Math.min(origOutF, 2 * Lout));
    const masterGain = Math.min(0.82 / pk, 0.16 / Math.max(refBodyRms, 1e-6));
    const origBuf = makeAudioBuffer(origOut.L, origOut.R, t.sr, masterGain * (refBodyRms / Math.max(origRms, 1e-9)));
    row.ref = {
      plan, refMono, refBands, refBodyRms, vizScale, masterGain, origBuf,
      viz: extractJoinViz(refMono, t.sr, wrapIdx, vizScale)
    };
    return row.ref;
  }

  function ensureBlindSlot(row, sIdx) {
    const eid = row.engines[sIdx];
    const key = `${eid}_${$('blind-tempo').value}_${$('blind-cb').value}`;
    if (row.cache[key]) return row.cache[key];
    const ref = ensureBlindRef(row);
    const t = row.track;
    const tempo = parseFloat($('blind-tempo').value);
    const cb = parseInt($('blind-cb').value, 10);
    const rend = wasmRender(t, t.loopStart, t.loopFrames, tempo, cb, eid, ref.plan.outFrames);
    const info = analyzeRendered(t, t.loopStart, t.loopFrames, tempo, rend, ref.refMono, ref.refBands, ref.refBodyRms, ref.vizScale);
    const buf = makeAudioBuffer(rend.L, rend.R, t.sr, ref.masterGain * info.gainNorm, ref.plan);
    row.cache[key] = { buf, info, eid, plan: ref.plan };
    return row.cache[key];
  }

  function updateBlindViz(dA = null, dB = null) {
    const row = blindRows[blindSelRow];
    if (!row || !row.ref) return;
    const isOrig = blindSelSlot === 'orig';
    const item = isOrig ? null : ensureBlindSlot(row, blindSelSlot);
    drawJoinCanvas($('cv-blind-join'), row.ref.viz, item ? item.info.viz : null, blindZoomL, blindZoomR, dA, dB, $('bm-zoom'));
    const clipLbl = (blindHideClips && !blindRevealed) ? `Mystery Clip ${blindSelRow + 1}` : row.track.title;
    if (isOrig) {
      $('blind-viz-title').textContent = `${clipLbl} — Original untouched reference`;
      $('bm-dip').textContent = '0.00 dB'; $('bm-atk').textContent = '0.00 dB';
      $('bm-pk').textContent = '0.00 dB'; $('bm-ms').textContent = '—';
      updateBandBars('b', null);
    } else {
      const L = 'ABCDEFGH'[blindSelSlot];
      const vLbl = blindRevealed ? `${L} (${ENGINES[item.eid].name})` : `Version ${L}`;
      $('blind-viz-title').textContent = `${clipLbl} — ${vLbl}`;
      const fmt = v => (v >= 0 ? '+' : '') + v.toFixed(2) + ' dB';
      $('bm-dip').textContent = fmt(item.info.dipDb);
      $('bm-atk').textContent = fmt(item.info.atkDb);
      $('bm-pk').textContent = fmt(item.info.pkDb);
      $('bm-ms').textContent = `${item.info.renderMs} ms`;
      updateBandBars('b', item.info.bandDiff);
    }
  }

  async function playBlindSlot(rIdx, slot, btn) {
    if (!M) return;
    const tok = ++blindToken;
    const row = blindRows[rIdx];
    blindSelRow = rIdx;
    blindSelSlot = slot === 'orig' ? 'orig' : parseInt(slot, 10);
    document.querySelectorAll('#blind-rows .row').forEach((el, i) => el.classList.toggle('selected', i === rIdx));

    $('blind-status').textContent = 'Rendering in WebAssembly…';
    await new Promise(r => setTimeout(r, 0));
    if (tok !== blindToken) return;

    actx = actx || new AudioContext();
    if (actx.state !== 'running') await actx.resume();
    if (tok !== blindToken) return;

    const ref = ensureBlindRef(row);
    const isOrig = slot === 'orig';
    const item = isOrig ? null : ensureBlindSlot(row, blindSelSlot);
    const buf = isOrig ? ref.origBuf : item.buf;
    updateBlindViz();

    const rate = blindSlow ? 0.5 : 1.0;
    let offset = 0;
    if (blindSrc && blindCurRow === rIdx && !isOrig && blindCurKey !== 'orig') {
      offset = wrapLoopOffset(
        blindStartOff + (actx.currentTime - blindStartT) * rate,
        blindCurLoopStart,
        blindCurLoopEnd
      );
      offset = wrapLoopOffset(offset, item.plan.loopStartSec, item.plan.loopEndSec);
    }
    if (blindSrc) { blindSrc.onended = null; try { blindSrc.stop(); } catch (_) {} }
    document.querySelectorAll('#blind-rows button[aria-pressed]').forEach(b => b.setAttribute('aria-pressed', 'false'));

    const src = actx.createBufferSource();
    src.buffer = buf;
    src.playbackRate.value = rate;
    src.loop = !isOrig;
    if (!isOrig) {
      src.loopStart = item.plan.loopStartSec;
      src.loopEnd = item.plan.loopEndSec;
    }
    src.connect(actx.destination);
    src.start(0, offset);
    src.onended = () => {
      if (tok === blindToken) {
        btn.setAttribute('aria-pressed', 'false');
        blindSrc = null;
        $('blind-status').textContent = 'Finished';
      }
    };
    blindSrc = src; blindCurRow = rIdx; blindCurKey = slot;
    blindStartT = actx.currentTime; blindStartOff = offset;
    blindCurLoopStart = isOrig ? 0 : item.plan.loopStartSec;
    blindCurLoopEnd = isOrig ? 0 : item.plan.loopEndSec;
    btn.setAttribute('aria-pressed', 'true');
    const clipLbl = (blindHideClips && !blindRevealed) ? `Mystery Clip ${rIdx + 1}` : row.track.title;
    $('blind-status').textContent = `${blindSlow ? 'Playing 0.5×: ' : 'Playing: '}${clipLbl} · ${btn.textContent}${item ? ' (rendered in ' + item.info.renderMs + ' ms)' : ''}`;
  }

  // ---------------- TAB 2: DROP-YOUR-OWN-AUDIO EXPLORER ----------------
  let exTrack = PRESETS[1]; // Drum groove default
  let exStartSec = exTrack.loopStart / exTrack.sr;
  let exEndSec = (exTrack.loopStart + exTrack.loopFrames) / exTrack.sr;
  let exSrc = null, exPlaying = false, exPlayingOrig = false, exSlow = false;
  let exStartT = 0, exStartOff = 0, exCurLoopStart = 0, exCurLoopEnd = 0, exRaf = null;
  let exCurItem = null, exRef = null, exZoomL = 0, exZoomR = 220;

  function stopExplore() {
    exPlaying = false; exPlayingOrig = false;
    if (exSrc) { exSrc.onended = null; try { exSrc.stop(); } catch (_) {} exSrc = null; }
    if (exRaf) { cancelAnimationFrame(exRaf); exRaf = null; }
    $('ex-play').setAttribute('aria-pressed', 'false'); $('ex-play').textContent = 'Play Loop';
    $('ex-play-orig').setAttribute('aria-pressed', 'false');
  }

  function selectExploreTrack(track) {
    stopExplore();
    exTrack = track;
    exStartSec = track.loopStart / track.sr;
    exEndSec = Math.min(track.L.length / track.sr - 0.05, (track.loopStart + track.loopFrames) / track.sr);
    exZoomL = 0; exZoomR = 220;
    document.querySelectorAll('#ex-presets button').forEach(b => b.classList.toggle('active', b.dataset.pid === track.id));
    rerenderExplore(false);
  }

  function rerenderExplore(restartIfPlaying = true) {
    if (!M || !exTrack) return;
    const sr = exTrack.sr, dur = exTrack.L.length / sr;
    const s0 = Math.max(256, Math.round(exStartSec * sr));
    const s1 = Math.min(exTrack.L.length - 256, Math.max(s0 + 1024, Math.round(exEndSec * sr)));
    const loopFrames = s1 - s0;
    const tempo = parseFloat($('ex-tempo').value);
    const cb = parseInt($('ex-cb').value, 10);
    const eid = parseInt($('ex-engine').value, 10);
    const plan = computeLoopPlan(loopFrames, tempo, sr);
    const outF = plan.outFrames;
    const Lout = Math.max(64, Math.round(plan.LoutFloat));

    $('ex-range').textContent = `${(s0 / sr * 1000).toFixed(0)} → ${(s1 / sr * 1000).toFixed(0)} ms (len ${(loopFrames / sr * 1000).toFixed(1)} ms)`;

    // Reference
    const origOutF = Math.min(outF, Math.max(128, Math.floor((exTrack.L.length - s0 - 2) / tempo)));
    const origOut = wasmRender(exTrack, s0, loopFrames, tempo, 1024, 7, origOutF);
    let refMono;
    if (Math.abs(tempo - 1.0) < 1e-4) {
      refMono = new Float32Array(outF);
      for (let i = 0; i < outF; i++) {
        const idx = s0 + (i % loopFrames);
        refMono[i] = idx < exTrack.L.length ? 0.5 * (exTrack.L[idx] + exTrack.R[idx]) : 0;
      }
    } else {
      const lin = wasmRender(exTrack, s0, loopFrames, tempo, 1024, 1, outF);
      refMono = toMono(lin.L, lin.R);
    }
    const wrapK = (3 * Lout + Math.round(0.07 * sr) < outF) ? 3 : 1;
    const wrapIdx = wrapK * Lout;
    let pk = 1e-6;
    for (let i = Math.max(0, wrapIdx - 2000); i < Math.min(outF, wrapIdx + 3000); i++) pk = Math.max(pk, Math.abs(refMono[i]));
    const vizScale = 0.95 / pk;
    const bodyStart = Math.min(Lout, Math.max(0, outF - Lout));
    const bodyLen = Math.min(outF - bodyStart - 1024, 3 * Lout);
    const refBodyRms = calcRms(refMono, bodyStart, Math.max(512, bodyLen));
    const refBands = Math.abs(tempo - 1.0) < 1e-4
      ? calcBandDb(toMono(exTrack.L, exTrack.R), sr, s0, loopFrames)
      : calcBandDb(refMono, sr, bodyStart, Math.max(2048, bodyLen));
    const masterGain = Math.min(0.85 / pk, 0.16 / Math.max(refBodyRms, 1e-6));
    const origRms = calcRms(toMono(origOut.L, origOut.R), 0, Math.min(origOutF, 2 * Lout));

    exRef = {
      plan,
      viz: extractJoinViz(refMono, sr, wrapIdx, vizScale),
      origBuf: makeAudioBuffer(origOut.L, origOut.R, sr, masterGain * (refBodyRms / Math.max(origRms, 1e-9))),
      s0, loopFrames, Lout, dur
    };

    const rend = wasmRender(exTrack, s0, loopFrames, tempo, cb, eid, outF);
    const info = analyzeRendered(exTrack, s0, loopFrames, tempo, rend, refMono, refBands, refBodyRms, vizScale);
    const buf = makeAudioBuffer(rend.L, rend.R, sr, masterGain * info.gainNorm, plan);
    exCurItem = { buf, info, eid, plan };

    $('ex-join-title').textContent = `${exTrack.title} — ${ENGINES[eid].name}`;
    const fmt = v => (v >= 0 ? '+' : '') + v.toFixed(2) + ' dB';
    $('em-dip').textContent = fmt(info.dipDb);
    $('em-atk').textContent = fmt(info.atkDb);
    $('em-jump').textContent = eid === 6 ? `${info.jumpOff} fr (${(info.jumpOff / sr * 1000).toFixed(1)} ms)` : 'N/A';
    $('em-ms').textContent = `${info.renderMs} ms`;
    updateBandBars('e', info.bandDiff);

    drawExploreFull();
    drawJoinCanvas($('cv-ex-join'), exRef.viz, exCurItem.info.viz, exZoomL, exZoomR, null, null, $('em-zoom'));

    if (restartIfPlaying && exPlaying) startExplorePlayback(exPlayingOrig);
  }

  function startExplorePlayback(isOrig) {
    if (!M || !exRef || !exCurItem) return;
    actx = actx || new AudioContext();
    if (actx.state !== 'running') actx.resume();
    const buf = isOrig ? exRef.origBuf : exCurItem.buf;
    const plan = exCurItem.plan;
    const rate = exSlow ? 0.5 : 1.0;
    let offset = 0;
    if (exSrc && exPlaying && !isOrig && !exPlayingOrig) {
      offset = wrapLoopOffset(
        exStartOff + (actx.currentTime - exStartT) * rate,
        exCurLoopStart,
        exCurLoopEnd
      );
      offset = wrapLoopOffset(offset, plan.loopStartSec, plan.loopEndSec);
    }
    if (exSrc) { exSrc.onended = null; try { exSrc.stop(); } catch (_) {} }
    exSrc = actx.createBufferSource();
    exSrc.buffer = buf;
    exSrc.playbackRate.value = rate;
    exSrc.loop = !isOrig;
    if (!isOrig) {
      exSrc.loopStart = plan.loopStartSec;
      exSrc.loopEnd = plan.loopEndSec;
    }
    exSrc.connect(actx.destination);
    exSrc.start(0, offset);
    exStartT = actx.currentTime;
    exStartOff = offset;
    exCurLoopStart = isOrig ? 0 : plan.loopStartSec;
    exCurLoopEnd = isOrig ? 0 : plan.loopEndSec;
    exPlaying = true; exPlayingOrig = isOrig;
    $('ex-play').setAttribute('aria-pressed', String(!isOrig));
    $('ex-play').textContent = !isOrig ? 'Stop Loop' : 'Play Loop';
    $('ex-play-orig').setAttribute('aria-pressed', String(isOrig));
    exSrc.onended = () => { if (isOrig) stopExplore(); };
    const tick = () => {
      if (!exPlaying) return;
      drawExploreFull();
      exRaf = requestAnimationFrame(tick);
    };
    if (exRaf) cancelAnimationFrame(exRaf);
    exRaf = requestAnimationFrame(tick);
  }

  function drawExploreFull() {
    const cv = $('cv-ex-full'), ctx = cv.getContext('2d');
    const W = cv.width, H = cv.height;
    const cBg = cssVar('--bg', '#0e1014'), cMuted = cssVar('--muted', '#939bb3');
    const cAcc = cssVar('--accent', '#4f8cff'), cDanger = cssVar('--danger', '#f87171');
    ctx.fillStyle = cBg; ctx.fillRect(0, 0, W, H);
    if (!exTrack) return;
    const d = exTrack.L, dur = d.length / exTrack.sr;
    const x0 = (exStartSec / dur) * W, x1 = (exEndSec / dur) * W;

    ctx.save(); ctx.fillStyle = cAcc; ctx.globalAlpha = 0.18;
    ctx.fillRect(x0, 0, x1 - x0, H); ctx.restore();

    const spp = Math.max(1, Math.floor(d.length / W));
    ctx.strokeStyle = cMuted; ctx.lineWidth = 1; ctx.beginPath();
    for (let x = 0; x < W; x++) {
      let mn = 1, mx = -1;
      const base = x * spp;
      for (let i = 0; i < spp && base + i < d.length; i += Math.max(1, spp >> 4)) {
        const v = d[base + i]; if (v < mn) mn = v; if (v > mx) mx = v;
      }
      ctx.moveTo(x, H / 2 - mx * (H * 0.44));
      ctx.lineTo(x, H / 2 - mn * (H * 0.44));
    }
    ctx.stroke();

    ctx.strokeStyle = cAcc; ctx.lineWidth = 2.5;
    ctx.beginPath(); ctx.moveTo(x0, 0); ctx.lineTo(x0, H); ctx.moveTo(x1, 0); ctx.lineTo(x1, H); ctx.stroke();

    if (exPlaying && exRef) {
      const rate = exSlow ? 0.5 : 1.0;
      const tempo = parseFloat($('ex-tempo').value);
      const curSec = exPlayingOrig
        ? (exStartOff + (actx.currentTime - exStartT) * rate)
        : wrapLoopOffset(exStartOff + (actx.currentTime - exStartT) * rate, exCurLoopStart, exCurLoopEnd);
      const elapsed = curSec * tempo;
      const refStartSec = exRef.s0 / exTrack.sr;
      const loopDur = exRef.loopFrames / exTrack.sr;
      const posSec = exPlayingOrig ? (refStartSec + elapsed) : (refStartSec + (elapsed % loopDur));
      const xp = (posSec / dur) * W;
      ctx.strokeStyle = cDanger; ctx.lineWidth = 1.6;
      ctx.beginPath(); ctx.moveTo(xp, 0); ctx.lineTo(xp, H); ctx.stroke();
    }
  }

  // Interactive drag handles on full explorer waveform
  (() => {
    const cv = $('cv-ex-full');
    let dragMode = null, anchor = 0, oS = 0, oE = 0;
    cv.onpointerdown = e => {
      if (!exTrack) return;
      cv.setPointerCapture(e.pointerId);
      const dur = exTrack.L.length / exTrack.sr;
      const r = cv.getBoundingClientRect();
      const sec = ((e.clientX - r.left) / r.width) * dur;
      const tol = 0.025 * dur;
      if (Math.abs(sec - exStartSec) < tol) dragMode = 'L';
      else if (Math.abs(sec - exEndSec) < tol) dragMode = 'R';
      else if (sec > exStartSec && sec < exEndSec) dragMode = 'M';
      else { dragMode = 'N'; exStartSec = sec; exEndSec = sec + 0.1; }
      anchor = sec; oS = exStartSec; oE = exEndSec;
    };
    cv.onpointermove = e => {
      if (!dragMode || !exTrack) return;
      const dur = exTrack.L.length / exTrack.sr;
      const r = cv.getBoundingClientRect();
      const sec = Math.max(0.02, Math.min(dur - 0.02, ((e.clientX - r.left) / r.width) * dur));
      if (dragMode === 'L') exStartSec = Math.min(exEndSec - 0.05, sec);
      else if (dragMode === 'R') exEndSec = Math.max(exStartSec + 0.05, sec);
      else if (dragMode === 'M') {
        const len = oE - oS;
        exStartSec = Math.max(0.02, Math.min(dur - 0.02 - len, oS + (sec - anchor)));
        exEndSec = exStartSec + len;
      } else {
        exStartSec = Math.min(anchor, sec);
        exEndSec = Math.max(anchor + 0.05, sec);
      }
      $('ex-range').textContent = `${(exStartSec * 1000).toFixed(0)} → ${(exEndSec * 1000).toFixed(0)} ms (len ${((exEndSec - exStartSec) * 1000).toFixed(1)} ms)`;
      drawExploreFull();
    };
    cv.onpointerup = () => {
      if (dragMode) { dragMode = null; rerenderExplore(true); }
    };
  })();

  // ---------------- TAB 3: INTERACTIVE DIAGRAM 1 ----------------
  function renderDiagram1() {
    const idx = parseInt($('diag-cb').value, 10);
    const cfgs = [
      { cb: 256, ms: '5.8 ms', oldDip: '3.8 ms', oldClk: '−21 dB (short read!)', barW: 36, note: 'Short remainder read → harsh click (−21 to −23 dB)' },
      { cb: 1024, ms: '23 ms', oldDip: '16.1 ms', oldClk: '−32 dB', barW: 110, note: 'Variable 1..1024 fr fade → up to 16 ms dip' },
      { cb: 4096, ms: '93 ms', oldDip: '61.2 ms', oldClk: '−37 dB', barW: 260, note: 'Huge 4096-fr fade → 61 ms dropout on Linear!' },
    ];
    const c = cfgs[idx];
    $('diag-cb-lbl').textContent = `${c.cb} frames (${c.ms})`;
    $('diag1').innerHTML = `
      <svg viewBox="0 0 880 185" width="880" height="185" font-family="system-ui, sans-serif">
        <g fill="currentColor" font-size="12.5">
          <text x="16" y="28" font-weight="700">Old Mixxx (variable fade = remaining read before loopEnd)</text>
          <rect x="16" y="38" width="600" height="32" rx="5" fill="#4f8cff" fill-opacity="0.12" stroke="#4f8cff" stroke-opacity="0.5"/>
          <rect x="${616 - c.barW}" y="38" width="${c.barW}" height="32" rx="4" fill="#f87171" fill-opacity="0.35" stroke="#f87171"/>
          <line x1="616" y1="30" x2="616" y2="80" stroke="#f87171" stroke-width="2"/>
          <text x="624" y="58" font-size="11.5" fill="#f87171">loopEnd → wrap</text>
          <text x="${616 - c.barW / 2}" y="58" text-anchor="middle" font-size="11" font-weight="600">fade: ${c.ms}</text>
          <text x="16" y="88" font-size="11.5" opacity="0.78">${c.note} · worst dip ${c.oldDip}, worst click ${c.oldClk}</text>

          <text x="16" y="120" font-weight="700">PR #108 Fixed 256-frame (5.8 ms) crossfade — same at every buffer size</text>
          <rect x="16" y="130" width="600" height="32" rx="5" fill="#4f8cff" fill-opacity="0.12" stroke="#4f8cff" stroke-opacity="0.5"/>
          <rect x="572" y="130" width="44" height="32" rx="4" fill="#34d399" fill-opacity="0.35" stroke="#34d399"/>
          <line x1="616" y1="122" x2="616" y2="172" stroke="#34d399" stroke-width="2"/>
          <text x="624" y="150" font-size="11.5" fill="#34d399">loopEnd → wrap</text>
          <text x="594" y="150" text-anchor="middle" font-size="10.5" font-weight="600">5.8ms</text>
          <text x="16" y="179" font-size="11.5" opacity="0.78">Constant 3.8 ms dip &amp; −42 to −46 dB click across 256 / 1024 / 4096-frame callbacks (fixes Signalsmith's −23 dB click too)</text>
        </g>
      </svg>`;
  }

  // ---------------- Wire Up Events & Initialization ----------------
  function wireDropzone(zoneId, inputId, onFile) {
    const z = $(zoneId), inp = $(inputId);
    z.onclick = () => inp.click();
    z.onkeydown = e => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); inp.click(); } };
    z.ondragover = e => { e.preventDefault(); z.classList.add('drag'); };
    z.ondragleave = () => z.classList.remove('drag');
    z.ondrop = e => { e.preventDefault(); z.classList.remove('drag'); if (e.dataTransfer.files[0]) onFile(e.dataTransfer.files[0]); };
    inp.onchange = () => { if (inp.files[0]) onFile(inp.files[0]); inp.value = ''; };
  }

  // Tabs
  const tabs = [['tab-blind', 'view-blind'], ['tab-explore', 'view-explore'], ['tab-explain', 'view-explain']];
  tabs.forEach(([tid, vid]) => {
    $(tid).onclick = () => {
      stopBlind(); stopExplore();
      tabs.forEach(([t, v]) => {
        const on = t === tid;
        $(t).classList.toggle('active', on);
        $(t).setAttribute('aria-selected', String(on));
        $(v).classList.toggle('hidden', !on);
      });
      if (tid === 'tab-explore') {
        document.querySelectorAll('#ex-presets button').forEach(b => b.classList.toggle('active', b.dataset.pid === exTrack.id));
        rerenderExplore(false);
      }
      if (tid === 'tab-explain') renderDiagram1();
    };
  });

  // Theme toggle
  const themes = ['auto', 'dark', 'light'];
  let themeIdx = 0;
  $('btn-theme').onclick = () => {
    themeIdx = (themeIdx + 1) % themes.length;
    document.documentElement.dataset.theme = themes[themeIdx];
    $('btn-theme').textContent = 'Theme: ' + themes[themeIdx][0].toUpperCase() + themes[themeIdx].slice(1);
    updateBlindViz();
    if (exRef && exCurItem) {
      drawExploreFull();
      drawJoinCanvas($('cv-ex-join'), exRef.viz, exCurItem.info.viz, exZoomL, exZoomR, null, null, $('em-zoom'));
    }
  };

  // Blind tab controls
  $('blind-stop').onclick = () => { stopBlind(); $('blind-status').textContent = 'Stopped'; };
  $('blind-slow').onclick = e => {
    const oldRate = blindSlow ? 0.5 : 1.0;
    blindSlow = !blindSlow;
    e.target.setAttribute('aria-pressed', String(blindSlow));
    if (blindSrc && actx) {
      blindStartOff = wrapLoopOffset(blindStartOff + (actx.currentTime - blindStartT) * oldRate, blindCurLoopStart, blindCurLoopEnd);
      blindStartT = actx.currentTime;
      blindSrc.playbackRate.value = blindSlow ? 0.5 : 1.0;
    }
  };
  $('blind-tempo').onchange = () => { stopBlind(); blindRows.forEach(r => { r.cache = {}; r.ref = null; }); $('blind-status').textContent = 'Tempo updated — click any letter to render & play'; };
  $('blind-cb').onchange = () => { stopBlind(); blindRows.forEach(r => { r.cache = {}; }); $('blind-status').textContent = 'Callback size updated'; };
  $('blind-set').onchange = () => rebuildBlindRows();
  $('blind-hide-clips').onclick = e => {
    blindHideClips = !blindHideClips;
    e.target.setAttribute('aria-pressed', String(blindHideClips));
    renderBlindUI(); updateBlindViz();
  };
  $('blind-show-viz').onclick = e => {
    const on = e.target.getAttribute('aria-pressed') !== 'true';
    e.target.setAttribute('aria-pressed', String(on));
    $('blind-viz-card').classList.toggle('hidden', !on);
    if (on && blindRows[blindSelRow]) { ensureBlindRef(blindRows[blindSelRow]); updateBlindViz(); }
  };
  $('blind-reshuffle').onclick = () => rebuildBlindRows();
  $('blind-reveal').onclick = e => {
    blindRevealed = !blindRevealed;
    e.target.textContent = blindRevealed ? 'Hide names' : 'Reveal names';
    renderBlindUI(); updateBlindViz();
  };
  $('blind-reset-zoom').onclick = () => { blindZoomL = 0; blindZoomR = 220; updateBlindViz(); };
  $('blind-copy').onclick = async () => {
    const tempo = $('blind-tempo').value, cb = $('blind-cb').value;
    let md = `### Blind Loop Quality Picks (tempo ${tempo}×, callback ${cb} fr)\n\n| Clip | Pick | Decoded Engine |\n|---|---|---|\n`;
    blindRows.forEach(r => {
      let dec = '—';
      if (r.picked && r.picked !== 'tie') {
        const idx = 'ABCDEFGH'.indexOf(r.picked);
        if (idx >= 0) dec = ENGINES[r.engines[idx]].name;
      } else if (r.picked === 'tie') dec = 'Tie / Same';
      md += `| ${r.track.title} | ${r.picked || '—'} | ${dec} |\n`;
    });
    try { await navigator.clipboard.writeText(md); $('blind-status').textContent = 'Copied Markdown picks to clipboard!'; }
    catch (_) { prompt('Copy Markdown:', md); }
  };

  wireDropzone('blind-drop', 'blind-file', async file => {
    $('blind-status').textContent = `Decoding ${file.name}…`;
    const trk = await decodeUploadedFile(file);
    blindTracks.unshift(trk);
    rebuildBlindRows();
    $('blind-status').textContent = `Added "${trk.title}" to blind test (row 1)!`;
  });

  // Explorer controls
  const exPresetsHost = $('ex-presets');
  PRESETS.forEach(p => {
    const b = document.createElement('button');
    b.textContent = p.title.split('(')[0].trim();
    b.dataset.pid = p.id;
    b.onclick = () => selectExploreTrack(p);
    exPresetsHost.appendChild(b);
  });
  wireDropzone('ex-drop', 'ex-file', async file => {
    const trk = await decodeUploadedFile(file);
    selectExploreTrack(trk);
  });
  $('ex-play').onclick = () => { if (exPlaying && !exPlayingOrig) stopExplore(); else startExplorePlayback(false); };
  $('ex-play-orig').onclick = () => { if (exPlaying && exPlayingOrig) stopExplore(); else startExplorePlayback(true); };
  $('ex-slow').onclick = e => {
    const oldRate = exSlow ? 0.5 : 1.0;
    exSlow = !exSlow;
    e.target.setAttribute('aria-pressed', String(exSlow));
    if (exSrc && actx) {
      exStartOff = wrapLoopOffset(exStartOff + (actx.currentTime - exStartT) * oldRate, exCurLoopStart, exCurLoopEnd);
      exStartT = actx.currentTime;
      exSrc.playbackRate.value = exSlow ? 0.5 : 1.0;
    }
  };
  ['ex-engine', 'ex-tempo', 'ex-cb'].forEach(id => $(id).onchange = () => rerenderExplore(true));
  document.querySelectorAll('[data-ex-len]').forEach(b => {
    b.onclick = () => {
      const ms = parseFloat(b.dataset.exLen);
      const dur = exTrack.L.length / exTrack.sr;
      exEndSec = Math.min(dur - 0.02, exStartSec + ms / 1000);
      rerenderExplore(true);
    };
  });
  $('ex-reset-zoom').onclick = () => {
    exZoomL = 0; exZoomR = 220;
    if (exRef && exCurItem) drawJoinCanvas($('cv-ex-join'), exRef.viz, exCurItem.info.viz, exZoomL, exZoomR, null, null, $('em-zoom'));
  };
  $('ex-to-blind').onclick = () => {
    const sr = exTrack.sr;
    const s0 = Math.max(256, Math.round(exStartSec * sr));
    const s1 = Math.min(exTrack.L.length - 256, Math.max(s0 + 1024, Math.round(exEndSec * sr)));
    const custom = {
      ...exTrack,
      id: 'ex-' + Date.now(),
      title: `${exTrack.title} (${((s1 - s0) / sr * 1000).toFixed(0)} ms dragged loop)`,
      loopStart: s0, loopFrames: s1 - s0
    };
    blindTracks.unshift(custom);
    $('blind-tempo').value = $('ex-tempo').value;
    $('blind-cb').value = $('ex-cb').value;
    $('tab-blind').click();
    rebuildBlindRows();
    $('blind-status').textContent = `Loaded your dragged loop into Row 1 for blind testing!`;
  };

  $('diag-cb').oninput = renderDiagram1;

  setupBands('blind-bands', 'b');
  setupBands('ex-bands', 'e');
  bindJoinZoom($('cv-blind-join'), () => [blindZoomL, blindZoomR], (a, b) => { blindZoomL = a; blindZoomR = b; }, (dA, dB) => updateBlindViz(dA, dB));
  bindJoinZoom($('cv-ex-join'), () => [exZoomL, exZoomR], (a, b) => { exZoomL = a; exZoomR = b; }, (dA, dB) => {
    if (exRef && exCurItem) drawJoinCanvas($('cv-ex-join'), exRef.viz, exCurItem.info.viz, exZoomL, exZoomR, dA, dB, $('em-zoom'));
  });

  // Boot WASM!
  (async () => {
    try {
      M = await createScalerDSP();
      $('wasm-pill').textContent = 'WASM Ready';
      $('wasm-pill').classList.add('ok');
      rebuildBlindRows();
      renderDiagram1();
      console.log('wasm_demo_ready', true);
    } catch (e) {
      $('wasm-pill').textContent = 'WASM Error: ' + e.message;
      $('blind-status').textContent = 'Failed to load dsp.wasm: ' + e.message;
      console.error('wasm_demo_error', e);
    }
  })();
})();
