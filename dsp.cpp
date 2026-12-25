// wasm-demo/dsp.cpp — Real Mixxx keylock scaler + loop-join comparison engine in WebAssembly.
// Bundles:
//   - Mixxx Linear (old variable-length ReadAheadManager crossfade vs PR #108 fixed 256-frame crossfade)
//   - Signalsmith Stretch v1.3.2 (ca2d43712e Default preset, old variable vs fixed 256-frame crossfade)
//   - Bungee Basic v2.4.15 unpatched (PR #105 / #16435 + fixed 256-frame crossfade)
//   - Bungee Basic v2.4.15 + spliceGrain() (PR #117 / fe156b61bf polish, exact end & LoopJumpSearch)
//
// License: Bungee Basic + spliceGrain() patch are MPL-2.0; Signalsmith Stretch is MIT.

#include "bungee/Bungee.h"
#include "signalsmith-stretch.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define WASM_EXPORT extern "C"
#endif

namespace {

constexpr int kFixedFadeFrames = 256;
int g_lastJumpOffsetFrames = 0;

struct StereoTrack {
    const float* L;
    const float* R;
    int N;

    float at(int idx, int ch) const {
        if (idx < 0 || idx >= N) return 0.0f;
        return ch == 0 ? L[idx] : R[idx];
    }
};

// Simulates Mixxx ReadAheadManager loop reads with either:
//   fixedFade = false -> Mixxx's current variable-length crossfade (fades over the
//                        final read chunk reaching loopEnd, which varies from 1 frame
//                        up to readChunkFrames depending on loop alignment & buffer size).
//   fixedFade = true  -> PR #108 fixed 256-frame (5.8 ms @ 44.1k) crossfade.
class LoopReader {
  public:
    LoopReader(const StereoTrack& trk, int loopStart, int loopFrames, bool fixedFade)
        : m_trk(trk), m_start(loopStart), m_len(std::max(1, loopFrames)),
          m_end(loopStart + std::max(1, loopFrames)), m_pos(loopStart),
          m_fixed(fixedFade), m_fadeInGain(0.0f) {}

    void setPos(int pos) { m_pos = pos; m_fadeInGain = 0.0f; }

    // Read `frames` stereo planar frames into outL, outR (one ReadAheadManager-like call).
    void read(float* outL, float* outR, int frames) {
        int done = 0;
        while (done < frames) {
            int rem = frames - done;
            int toEnd = m_end - m_pos;
            if (toEnd <= 0) {
                m_pos = m_start;
                toEnd = m_len;
            }
            int chunk = std::min(rem, toEnd);
            bool hitEnd = (chunk == toEnd);

            // Base read from [m_pos, m_pos + chunk)
            for (int i = 0; i < chunk; ++i) {
                outL[done + i] = m_trk.at(m_pos + i, 0);
                outR[done + i] = m_trk.at(m_pos + i, 1);
            }

            if (m_fixed) {
                // Fixed 256-frame crossfade finishing at m_end
                int fadeLen = std::min(kFixedFadeFrames, m_len);
                int fadeStart = m_end - fadeLen;
                for (int i = 0; i < chunk; ++i) {
                    int p = m_pos + i;
                    if (p >= fadeStart && p < m_end) {
                        float g = float(p - fadeStart + 1) / float(fadeLen);
                        int pre = p - m_len; // corresponding frame before loopStart
                        outL[done + i] = outL[done + i] * (1.0f - g) + m_trk.at(pre, 0) * g;
                        outR[done + i] = outR[done + i] * (1.0f - g) + m_trk.at(pre, 1) * g;
                    }
                }
            } else if (hitEnd && chunk > 0) {
                // Old Mixxx ReadAheadManager + SampleUtil::linearCrossfadeStereoBuffersOut:
                // crossfades ONLY the final read that hits loopEnd over `chunk` frames,
                // with cross_mix = i / chunk (so chunk == 1 applies 0 crossfade -> hard cut!).
                for (int i = 0; i < chunk; ++i) {
                    float g = float(i) / float(chunk);
                    int pre = m_start - chunk + i;
                    outL[done + i] = outL[done + i] * (1.0f - g) + m_trk.at(pre, 0) * g;
                    outR[done + i] = outR[done + i] * (1.0f - g) + m_trk.at(pre, 1) * g;
                }
            }

            m_pos += chunk;
            if (m_pos >= m_end) m_pos = m_start;
            done += chunk;
        }
    }

  private:
    const StereoTrack& m_trk;
    int m_start;
    int m_len;
    int m_end;
    int m_pos;
    bool m_fixed;
    float m_fadeInGain;
};

// Simple radix-2 FFT for LoopJumpSearch (matches src/engine/bufferscalers/loopjumpsearch.cpp!)
static void fftRadix2(std::vector<std::complex<double>>& a) {
    const int n = int(a.size());
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * M_PI / len;
        std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (int i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (int j = 0; j < len / 2; ++j) {
                auto u = a[i + j];
                auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

// Faithful port of Mixxx's LoopJumpSearch (1/sqrt(bin) weighted complex spectral distance over +/-50 ms)
static int findBestJumpOffset(const StereoTrack& trk, int sampleRate, int loopStart, int loopFrames) {
    constexpr int kGrain = 4096;
    constexpr int kStep = kGrain / 32; // 128 frames
    int loopEnd = loopStart + loopFrames;
    int maxOffset = std::min(int(std::lround(0.05 * sampleRate)), loopFrames / 4);
    int framesBefore = loopStart - kGrain / 2;
    int framesBehind = trk.N - loopEnd - kGrain / 2;
    if (framesBefore < 0 || framesBehind < 0) return 0;

    int lastCand = std::min(maxOffset, framesBefore);
    int firstCand = -(std::min(maxOffset, framesBehind) / kStep * kStep);

    std::vector<double> win(kGrain);
    for (int i = 0; i < kGrain; ++i) {
        win[i] = 0.5 - 0.5 * std::cos(2.0 * M_PI * i / kGrain);
    }
    std::vector<double> weights(kGrain / 2 + 1);
    for (int b = 1; b <= kGrain / 2; ++b) {
        weights[b] = 1.0 / std::sqrt(double(b));
    }

    std::vector<std::complex<double>> buf(kGrain);
    int bestCand = 0;
    double bestDiff = 1e300;

    for (int cand = firstCand; cand <= lastCand; cand += kStep) {
        int cEnd = loopEnd - cand - kGrain / 2;
        int cStart = loopStart - cand - kGrain / 2;
        for (int i = 0; i < kGrain; ++i) {
            double e = (trk.at(cEnd + i, 0) + trk.at(cEnd + i, 1)) * win[i];
            double s = (trk.at(cStart + i, 0) + trk.at(cStart + i, 1)) * win[i];
            buf[i] = std::complex<double>(e, s);
        }
        fftRadix2(buf);

        double diff = 0.0, sum = 0.0;
        for (int b = 1; b <= kGrain / 2; ++b) {
            int m = kGrain - b;
            double er = buf[b].real() + buf[m].real();
            double ei = buf[b].imag() - buf[m].imag();
            double sr = buf[b].imag() + buf[m].imag();
            double si = buf[m].real() - buf[b].real();
            double d = (er - sr) * (er - sr) + (ei - si) * (ei - si);
            double s = er * er + ei * ei + sr * sr + si * si;
            diff += weights[b] * d;
            sum += weights[b] * s;
        }
        if (sum > 0.0 && diff / sum < bestDiff) {
            bestDiff = diff / sum;
            bestCand = cand;
        }
    }
    return bestCand;
}

static void renderLinear(const StereoTrack& trk, int loopStart, int loopFrames,
                         double tempo, int callbackFrames, bool fixedFade,
                         float* outL, float* outR, int outFrames) {
    // Mirrors Mixxx's EngineBufferScaleLinear + ReadAheadManager:
    //  - At tempo == 1.0, EngineBufferScaleLinear::do_copy reads exact callbackFrames chunks.
    //  - At tempo != 1.0, EngineBufferScaleLinear::do_refill_buffer reads up to 5120 frames
    //    (kiLinearScaleReadAheadLength / 2 stereo channels) per refill.
    LoopReader reader(trk, loopStart, loopFrames, fixedFade);
    if (std::abs(tempo - 1.0) < 1e-9) {
        int written = 0;
        while (written < outFrames) {
            int cb = std::min(callbackFrames, outFrames - written);
            reader.read(outL + written, outR + written, cb);
            written += cb;
        }
        return;
    }

    constexpr int kMaxRefillFrames = 5120; // kiLinearScaleReadAheadLength (10240 samples) / 2
    double fracPos = 0.0;
    std::vector<float> inL, inR;
    inL.reserve(callbackFrames * 2 + 16);
    inR.reserve(callbackFrames * 2 + 16);
    std::vector<float> tmpL, tmpR;

    int written = 0;
    while (written < outFrames) {
        int cb = std::min(callbackFrames, outFrames - written);
        double endFrac = fracPos + cb * tempo;
        int needTotal = int(std::floor(endFrac)) + 2;
        while (int(inL.size()) < needTotal) {
            int toRead = std::min(kMaxRefillFrames, needTotal - int(inL.size()));
            tmpL.resize(toRead); tmpR.resize(toRead);
            reader.read(tmpL.data(), tmpR.data(), toRead);
            inL.insert(inL.end(), tmpL.begin(), tmpL.end());
            inR.insert(inR.end(), tmpR.begin(), tmpR.end());
        }
        for (int i = 0; i < cb; ++i) {
            double p = fracPos + i * tempo;
            int idx = int(std::floor(p));
            float a = float(p - idx);
            outL[written + i] = inL[idx] * (1.0f - a) + inL[idx + 1] * a;
            outR[written + i] = inR[idx] * (1.0f - a) + inR[idx + 1] * a;
        }
        written += cb;
        int drop = int(std::floor(endFrac));
        fracPos = endFrac - drop;
        if (drop > 0) {
            inL.erase(inL.begin(), inL.begin() + drop);
            inR.erase(inR.begin(), inR.begin() + drop);
        }
    }
}

static void renderSignalsmith(const StereoTrack& trk, int sampleRate, int loopStart, int loopFrames,
                              double tempo, int callbackFrames, bool fixedFade,
                              float* outL, float* outR, int outFrames) {
    signalsmith::stretch::SignalsmithStretch<float> stretch(42);
    stretch.presetDefault(2, float(sampleRate));
    stretch.setTransposeFactor(1.0f);

    // Mirrors EngineBufferScaleSignalSmith (ca2d43712e):
    // m_expectedFrameLatency = inputLatency() + round(tempo * outputLatency()),
    // with positive fractional leftover in [0, 1) via std::floor(readAcc).
    LoopReader reader(trk, loopStart, loopFrames, fixedFade);
    int seekLen = stretch.inputLatency() + int(std::lround(tempo * double(stretch.outputLatency())));
    std::vector<float> preL(std::max(1, seekLen)), preR(std::max(1, seekLen));
    if (seekLen > 0) {
        reader.read(preL.data(), preR.data(), seekLen);
        float* prePtrs[2] = {preL.data(), preR.data()};
        stretch.outputSeek(prePtrs, seekLen);
    }
    double readAcc = 0.0;
    std::vector<float> inL, inR;
    int written = 0;
    while (written < outFrames) {
        int cb = std::min(callbackFrames, outFrames - written);
        readAcc += cb * tempo;
        int inNeed = int(std::floor(readAcc));
        readAcc -= inNeed;
        if (inNeed < 0) inNeed = 0;

        inL.resize(std::max(1, inNeed));
        inR.resize(std::max(1, inNeed));
        if (inNeed > 0) {
            reader.read(inL.data(), inR.data(), inNeed);
        }
        float* inPtrs[2] = {inL.data(), inR.data()};
        float* outPtrs[2] = {outL + written, outR + written};
        stretch.process(inPtrs, inNeed, outPtrs, cb);
        written += cb;
    }
}

static void renderBungee(const StereoTrack& trk, int sampleRate, int loopStart, int loopFrames,
                         double tempo, bool useSplice, bool useSearch,
                         float* outL, float* outR, int outFrames) {
    int lead = 0;
    if (useSplice && useSearch && loopFrames >= 4096) {
        lead = findBestJumpOffset(trk, sampleRate, loopStart, loopFrames);
    }
    g_lastJumpOffsetFrames = lead;

    // Can we jump unfaded? Same rule as ReadAheadManager::canJumpUnfaded()
    const bool canSplice = useSplice && loopFrames >= 4096 &&
                           loopStart >= 2048 && (trk.N - (loopStart + loopFrames)) >= 2048;

    auto fadedSample = [&](int u, int ch) -> float {
        if (u < 0) return trk.at(loopStart + u, ch);
        int p = u % loopFrames;
        int fadeLen = std::min(kFixedFadeFrames, loopFrames);
        int d = loopFrames - p;
        float x = trk.at(loopStart + p, ch);
        if (d <= fadeLen) {
            float g = 1.0f - float(d - 1) / float(fadeLen);
            return x * (1.0f - g) + trk.at(loopStart + p - loopFrames, ch) * g;
        }
        return x;
    };

    Bungee::Stretcher<Bungee::Basic> st({sampleRate, sampleRate}, 2, 0);
    Bungee::Request req{};
    req.position = 0.0;
    req.speed = tempo;
    req.pitch = 1.0;
    req.reset = true;
    req.resampleMode = resampleMode_autoOut;
    for (int i = 0; i < 3; ++i) st.preroll(req);

    std::vector<float> buf;
    int prevPass = 0;
    int written = 0;

    while (written < outFrames) {
        int pass = (!canSplice || req.position < 0.0)
            ? 0
            : std::max(0, int(std::floor((req.position + lead) / double(loopFrames))));

        Bungee::InputChunk ic = st.specifyGrain(req);
        int len = ic.end - ic.begin;
        buf.resize(len * 2);

        auto fill = [&](int p) {
            for (int i = 0; i < len; ++i) {
                int u = ic.begin + i;
                if (p == 0 && u < 0) {
                    // Matches EngineBufferScaleBungee: frames before reset position 0 are silent.
                    buf[i] = 0.0f;
                    buf[len + i] = 0.0f;
                } else if (!canSplice) {
                    buf[i] = fadedSample(u, 0);
                    buf[len + i] = fadedSample(u, 1);
                } else {
                    int idx = loopStart + u - p * loopFrames;
                    buf[i] = trk.at(idx, 0);
                    buf[len + i] = trk.at(idx, 1);
                }
            }
        };

        if (canSplice && pass != prevPass) {
            fill(prevPass);
            st.analyseGrain(buf.data(), len, 0, 0);
            fill(pass);
            st.spliceGrain(buf.data(), len, 0, 0);
        } else {
            fill(pass);
            st.analyseGrain(buf.data(), len, 0, 0);
        }
        prevPass = pass;

        Bungee::OutputChunk oc{};
        st.synthesiseGrain(oc);
        st.next(req);

        if (oc.request[0] && !std::isnan(oc.request[0]->position) &&
            (written > 0 || oc.request[0]->position >= -1e-6)) {
            int nCopy = std::min(oc.frameCount, outFrames - written);
            for (int i = 0; i < nCopy; ++i) {
                outL[written + i] = oc.data[i];
                outR[written + i] = oc.data[i + oc.channelStride];
            }
            written += nCopy;
        }
    }
}

static void renderOriginalUnlooped(const StereoTrack& trk, int loopStart, double tempo,
                                   float* outL, float* outR, int outFrames) {
    for (int i = 0; i < outFrames; ++i) {
        double p = loopStart + i * tempo;
        int idx = int(std::floor(p));
        float a = float(p - idx);
        outL[i] = trk.at(idx, 0) * (1.0f - a) + trk.at(idx + 1, 0) * a;
        outR[i] = trk.at(idx, 1) * (1.0f - a) + trk.at(idx + 1, 1) * a;
    }
}

} // namespace

WASM_EXPORT int get_last_jump_offset() {
    return g_lastJumpOffsetFrames;
}

WASM_EXPORT int render_loop(
    const float* inL, const float* inR, int inFrames, int sampleRate,
    int loopStart, int loopFrames, float tempo, int callbackFrames,
    int mode, float* outL, float* outR, int outFrames)
{
    if (!inL || !inR || !outL || !outR || inFrames <= 0 || outFrames <= 0 || loopFrames < 64) {
        return -1;
    }
    if (sampleRate < 8000 || sampleRate > 192000) sampleRate = 44100;
    if (callbackFrames < 64) callbackFrames = 256;
    if (callbackFrames > 8192) callbackFrames = 8192;
    double spd = std::clamp(double(tempo), 0.4, 2.0);
    g_lastJumpOffsetFrames = 0;

    StereoTrack trk{inL, inR, inFrames};

    switch (mode) {
        case 0: renderLinear(trk, loopStart, loopFrames, spd, callbackFrames, false, outL, outR, outFrames); break;
        case 1: renderLinear(trk, loopStart, loopFrames, spd, callbackFrames, true,  outL, outR, outFrames); break;
        case 2: renderSignalsmith(trk, sampleRate, loopStart, loopFrames, spd, callbackFrames, false, outL, outR, outFrames); break;
        case 3: renderSignalsmith(trk, sampleRate, loopStart, loopFrames, spd, callbackFrames, true,  outL, outR, outFrames); break;
        case 4: renderBungee(trk, sampleRate, loopStart, loopFrames, spd, false, false, outL, outR, outFrames); break;
        case 5: renderBungee(trk, sampleRate, loopStart, loopFrames, spd, true,  false, outL, outR, outFrames); break;
        case 6: renderBungee(trk, sampleRate, loopStart, loopFrames, spd, true,  true,  outL, outR, outFrames); break;
        case 7: renderOriginalUnlooped(trk, loopStart, spd, outL, outR, outFrames); break;
        default: return -2;
    }
    return outFrames;
}
