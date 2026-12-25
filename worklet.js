// worklet.js — Gapless streaming stereo ring buffer with continuous cubic resampling & click-free A/B crossfade
class StreamPlayerProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this.cap = 1 << 20; // 1,048,576 frames (~23.7 s @ 44.1 kHz, ~5.46 s @ 192 kHz)
    this.mask = this.cap - 1;
    this.bufL = new Float32Array(this.cap);
    this.bufR = new Float32Array(this.cap);
    this.writePos = 0; // integer samples written into ring buffer
    this.readPos = 0;  // continuous fractional read cursor in source-sample coordinates
    this.playing = false;
    this.streamId = 0;
    this.srcSr = sampleRate;
    this.rate = 1.0;
    this.gain = 1.0;
    this.ended = false;
    this.lowWaterPending = false;
    this.needThresh = 66150; // ~1.5 s at 44.1 kHz

    // Short 128-sample anti-click crossfade when hot-swapping A/B/C/D engines
    this.xfadeLen = 128;
    this.xfadeIdx = 128;
    this.oldL = new Float32Array(128);
    this.oldR = new Float32Array(128);
    this.fadeInIdx = 64;
    this.fadeInLen = 64;

    this.port.onmessage = e => {
      const d = e.data;
      if (d.type === 'start') {
        // Capture current output tail for 2.7 ms anti-click crossfade if already playing
        if (this.playing && d.crossfade) {
          const step = (this.srcSr / sampleRate) * this.rate;
          for (let i = 0; i < this.xfadeLen; i++) {
            const p = this.readPos + i * step;
            if (p + 2 < this.writePos) {
              const s = this.sampleCubic(p);
              this.oldL[i] = s[0];
              this.oldR[i] = s[1];
            } else {
              this.oldL[i] = 0;
              this.oldR[i] = 0;
            }
          }
          this.xfadeIdx = 0;
          this.fadeInIdx = this.fadeInLen;
        } else {
          this.xfadeIdx = this.xfadeLen;
          this.fadeInIdx = 0;
        }
        this.writePos = 0;
        this.streamId = d.id || 0;
        this.readPos = d.startOffset || 0;
        this.srcSr = d.srcSr || sampleRate;
        this.rate = d.rate || 1.0;
        this.gain = d.gain !== undefined ? d.gain : 1.0;
        this.ended = !!d.eof;
        this.playing = true;
        this.lowWaterPending = false;
        this.needThresh = Math.round(this.srcSr * 1.5);
        this.pushChunk(d.L, d.R);
      } else if (d.type === 'chunk') {
        if ((d.id || 0) !== this.streamId) return;
        this.lowWaterPending = false;
        if (d.L && d.L.length) this.pushChunk(d.L, d.R);
        if (d.eof) this.ended = true;
      } else if (d.type === 'rate') {
        if (d.id !== undefined && d.id !== this.streamId) return;
        this.rate = d.rate || 1.0;
      } else if (d.type === 'gain') {
        if (d.id !== undefined && d.id !== this.streamId) return;
        this.gain = d.gain !== undefined ? d.gain : 1.0;
      } else if (d.type === 'stop') {
        this.playing = false;
        this.lowWaterPending = false;
        this.streamId = d.id || (this.streamId + 1);
      }
    };
  }

  pushChunk(L, R) {
    const n = L.length;
    for (let i = 0; i < n; i++) {
      const idx = this.writePos & this.mask;
      this.bufL[idx] = L[i];
      this.bufR[idx] = R[i];
      this.writePos++;
    }
  }

  sampleCubic(pos) {
    const i1 = Math.floor(pos);
    const t = pos - i1;
    const i0 = (i1 > 0 ? i1 - 1 : 0) & this.mask;
    const m1 = i1 & this.mask;
    const i2 = (i1 + 1) & this.mask;
    const i3 = (i1 + 2) & this.mask;

    const l0 = this.bufL[i0], l1 = this.bufL[m1], l2 = this.bufL[i2], l3 = this.bufL[i3];
    const r0 = this.bufR[i0], r1 = this.bufR[m1], r2 = this.bufR[i2], r3 = this.bufR[i3];

    // Catmull-Rom cubic interpolation (continuous C1 across 44.1 -> 48 kHz & 0.5x slow-mo)
    const cL = 0.5 * ((2 * l1) + (-l0 + l2) * t + (2 * l0 - 5 * l1 + 4 * l2 - l3) * t * t + (-l0 + 3 * l1 - 3 * l2 + l3) * t * t * t);
    const cR = 0.5 * ((2 * r1) + (-r0 + r2) * t + (2 * r0 - 5 * r1 + 4 * r2 - r3) * t * t + (-r0 + 3 * r1 - 3 * r2 + r3) * t * t * t);
    return [cL * this.gain, cR * this.gain];
  }

  process(inputs, outputs) {
    const out = outputs[0];
    const oL = out[0], oR = out[1] || out[0];
    if (!this.playing) {
      oL.fill(0);
      if (out[1]) oR.fill(0);
      return true;
    }

    const step = (this.srcSr / sampleRate) * this.rate;
    const n = oL.length;

    for (let i = 0; i < n; i++) {
      if (this.readPos + 2 < this.writePos) {
        const s = this.sampleCubic(this.readPos);
        let l = s[0], r = s[1];
        if (this.xfadeIdx < this.xfadeLen) {
          const w = this.xfadeIdx / this.xfadeLen;
          l = this.oldL[this.xfadeIdx] * (1 - w) + l * w;
          r = this.oldR[this.xfadeIdx] * (1 - w) + r * w;
          this.xfadeIdx++;
        } else if (this.fadeInIdx < this.fadeInLen) {
          const w = this.fadeInIdx / this.fadeInLen;
          l *= w; r *= w;
          this.fadeInIdx++;
        }
        oL[i] = Math.max(-0.98, Math.min(0.98, l));
        if (out[1]) oR[i] = Math.max(-0.98, Math.min(0.98, r));
        this.readPos += step;
      } else {
        oL[i] = 0;
        if (out[1]) oR[i] = 0;
        if (this.ended) {
          this.playing = false;
          this.port.postMessage({ type: 'ended', id: this.streamId });
          break;
        }
      }
    }

    const avail = this.writePos - this.readPos;
    if (this.playing && !this.ended && !this.lowWaterPending && avail < this.needThresh) {
      this.lowWaterPending = true;
      this.port.postMessage({ type: 'need', id: this.streamId, readPos: this.readPos });
    }
    return true;
  }
}

registerProcessor('stream-player', StreamPlayerProcessor);
