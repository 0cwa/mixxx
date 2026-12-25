// wasm-demo/dsp.cpp — Real Mixxx keylock scaler + loop-join comparison engine in WebAssembly.
// Bundles stateful streaming renderers matching Mixxx's real C++ code:
//   0: Mixxx Linear + old ReadAheadManager variable-length crossfade (main)
//   1: Mixxx Linear + PR #108 constant 256-frame (5.8 ms) crossfade
//   2: Signalsmith Stretch v1.3.2 (ca2d43712e) + old variable-length crossfade
//   3: Signalsmith Stretch v1.3.2 + PR #108 constant 256-frame crossfade
//   4: Bungee Basic v2.4.15 unpatched (PR #105 / #16435) + PR #108 256-frame crossfade
//   5: Bungee Basic v2.4.15 + spliceGrain() exact loop end (PR #117)
//   6: Bungee Basic v2.4.15 + spliceGrain() + LoopJumpSearch (PR #117)
//   7: Original unlooped track at target tempo
//
// License: Bungee Basic + spliceGrain() patch are MPL-2.0; Signalsmith Stretch is MIT.

#include "bungee/Bungee.h"
#include "signalsmith-stretch.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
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

struct OwnedTrack {
    std::vector<float> L;
    std::vector<float> R;
    int N = 0;

    OwnedTrack(const float* inL, const float* inR, int n)
        : L(inL, inL + n), R(inR, inR + n), N(n) {}

    inline float at(int idx, int ch) const {
        if (idx < 0 || idx >= N) return 0.0f;
        return ch == 0 ? L[idx] : R[idx];
    }
};

// Simulates Mixxx ReadAheadManager loop reads with either:
//   fixedFade = false -> Mixxx's current variable-length crossfade (SampleUtil::linearCrossfadeStereoBuffersOut:
//                        fades ONLY the final read hitting loopEnd over `chunk` frames with g = i / chunk).
//   fixedFade = true  -> PR #108 constant 256-frame (5.8 ms @ 44.1k) crossfade (SampleUtil::applyRampingGain:
//                        fades the last 256 frames before loopEnd with g = (k + 1) / fadeLen).
class LoopReader {
  public:
    LoopReader(const OwnedTrack& trk, int loopStart, int loopFrames, bool fixedFade)
        : m_trk(trk), m_start(loopStart), m_len(std::max(1, loopFrames)),
          m_end(loopStart + std::max(1, loopFrames)), m_pos(loopStart),
          m_fixed(fixedFade) {}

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

            for (int i = 0; i < chunk; ++i) {
                outL[done + i] = m_trk.at(m_pos + i, 0);
                outR[done + i] = m_trk.at(m_pos + i, 1);
            }

            if (m_fixed) {
                int fadeLen = std::min(kFixedFadeFrames, m_len);
                int fadeStart = m_end - fadeLen;
                for (int i = 0; i < chunk; ++i) {
                    int p = m_pos + i;
                    if (p >= fadeStart && p < m_end) {
                        float g = float(p - fadeStart + 1) / float(fadeLen);
                        int pre = p - m_len;
                        outL[done + i] = outL[done + i] * (1.0f - g) + m_trk.at(pre, 0) * g;
                        outR[done + i] = outR[done + i] * (1.0f - g) + m_trk.at(pre, 1) * g;
                    }
                }
            } else if (hitEnd && chunk > 0) {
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
    const OwnedTrack& m_trk;
    int m_start;
    int m_len;
    int m_end;
    int m_pos;
    bool m_fixed;
};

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
static int findBestJumpOffset(const OwnedTrack& trk, int sampleRate, int loopStart, int loopFrames) {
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

class LoopStream {
  public:
    LoopStream(const float* inL, const float* inR, int inFrames, int sampleRate,
               int loopStart, int loopFrames, double tempo, int callbackFrames, int mode)
        : m_trk(inL, inR, inFrames),
          m_sr(sampleRate),
          m_loopStart(loopStart),
          m_loopFrames(loopFrames),
          m_tempo(tempo),
          m_cbFrames(callbackFrames),
          m_mode(mode) {
        init();
    }

    int jumpOffset() const { return m_jumpOffset; }

    // Produce exact `frames` stereo planar frames continuously with zero seam across calls.
    int render(float* outL, float* outR, int frames) {
        int written = 0;
        while (written < frames) {
            if (m_fifoPos < int(m_fifoL.size())) {
                int avail = int(m_fifoL.size()) - m_fifoPos;
                int take = std::min(avail, frames - written);
                std::memcpy(outL + written, m_fifoL.data() + m_fifoPos, take * sizeof(float));
                std::memcpy(outR + written, m_fifoR.data() + m_fifoPos, take * sizeof(float));
                m_fifoPos += take;
                written += take;
                if (m_fifoPos >= int(m_fifoL.size())) {
                    m_fifoL.clear();
                    m_fifoR.clear();
                    m_fifoPos = 0;
                }
                continue;
            }
            produceBlock();
            if (m_fifoL.empty()) break;
        }
        return written;
    }

  private:
    void init() {
        switch (m_mode) {
            case 0:
            case 1:
                m_reader = std::make_unique<LoopReader>(m_trk, m_loopStart, m_loopFrames, m_mode == 1);
                break;
            case 2:
            case 3: {
                m_reader = std::make_unique<LoopReader>(m_trk, m_loopStart, m_loopFrames, m_mode == 3);
                m_ss = std::make_unique<signalsmith::stretch::SignalsmithStretch<float>>(42);
                m_ss->presetDefault(2, float(m_sr));
                m_ss->setTransposeFactor(1.0f);
                int seekLen = m_ss->inputLatency() +
                              int(std::lround(m_tempo * double(m_ss->outputLatency())));
                if (seekLen > 0) {
                    std::vector<float> preL(seekLen), preR(seekLen);
                    m_reader->read(preL.data(), preR.data(), seekLen);
                    float* prePtrs[2] = {preL.data(), preR.data()};
                    m_ss->outputSeek(prePtrs, seekLen);
                }
                break;
            }
            case 4:
            case 5:
            case 6: {
                bool useSplice = (m_mode == 5 || m_mode == 6);
                bool useSearch = (m_mode == 6);
                m_bungee = std::make_unique<Bungee::Stretcher<Bungee::Basic>>(
                        Bungee::SampleRates{m_sr, m_sr}, 2, 0);
                // Query actual grain length from Bungee (handles 44.1, 48, 96 kHz accurately).
                Bungee::Request probeReq{};
                probeReq.position = 0.0;
                probeReq.speed = m_tempo;
                probeReq.pitch = 1.0;
                probeReq.reset = true;
                probeReq.resampleMode = resampleMode_autoOut;
                Bungee::Stretcher<Bungee::Basic> probe({m_sr, m_sr}, 2, 0);
                Bungee::InputChunk probeChunk = probe.specifyGrain(probeReq);
                int grainFrames = std::max(256, probeChunk.end - probeChunk.begin);

                if (useSplice && useSearch && m_loopFrames >= grainFrames) {
                    m_jumpOffset = findBestJumpOffset(m_trk, m_sr, m_loopStart, m_loopFrames);
                }
                g_lastJumpOffsetFrames = m_jumpOffset;

                m_canSplice = useSplice && m_loopFrames >= grainFrames &&
                              m_loopStart >= grainFrames / 2 &&
                              (m_trk.N - (m_loopStart + m_loopFrames)) >= grainFrames / 2;

                m_bReq = Bungee::Request{};
                m_bReq.position = 0.0;
                m_bReq.speed = m_tempo;
                m_bReq.pitch = 1.0;
                m_bReq.reset = true;
                m_bReq.resampleMode = resampleMode_autoOut;
                for (int i = 0; i < 3; ++i) m_bungee->preroll(m_bReq);
                break;
            }
            case 7:
            default:
                break;
        }
    }

    float fadedSample(int u, int ch) const {
        if (u < 0) return 0.0f;
        int p = u % m_loopFrames;
        int fadeLen = std::min(kFixedFadeFrames, m_loopFrames);
        int d = m_loopFrames - p;
        float x = m_trk.at(m_loopStart + p, ch);
        if (d <= fadeLen) {
            float g = 1.0f - float(d - 1) / float(fadeLen);
            return x * (1.0f - g) + m_trk.at(m_loopStart + p - m_loopFrames, ch) * g;
        }
        return x;
    }

    void produceBlock() {
        m_fifoL.clear();
        m_fifoR.clear();
        m_fifoPos = 0;

        if (m_mode == 0 || m_mode == 1) {
            // Exact Mixxx EngineBufferScaleLinear callback chunking
            int cb = m_cbFrames;
            m_fifoL.resize(cb);
            m_fifoR.resize(cb);
            if (std::abs(m_tempo - 1.0) < 1e-9) {
                m_reader->read(m_fifoL.data(), m_fifoR.data(), cb);
                return;
            }
            constexpr int kMaxRefillFrames = 5120; // kiLinearScaleReadAheadLength / 2
            double endFrac = m_linFracPos + cb * m_tempo;
            int needTotal = int(std::floor(endFrac)) + 2;
            while (int(m_linInL.size()) < needTotal) {
                int toRead = std::min(kMaxRefillFrames, needTotal - int(m_linInL.size()));
                m_tmpL.resize(toRead);
                m_tmpR.resize(toRead);
                m_reader->read(m_tmpL.data(), m_tmpR.data(), toRead);
                m_linInL.insert(m_linInL.end(), m_tmpL.begin(), m_tmpL.end());
                m_linInR.insert(m_linInR.end(), m_tmpR.begin(), m_tmpR.end());
            }
            for (int i = 0; i < cb; ++i) {
                double p = m_linFracPos + i * m_tempo;
                int idx = int(std::floor(p));
                float a = float(p - idx);
                m_fifoL[i] = m_linInL[idx] * (1.0f - a) + m_linInL[idx + 1] * a;
                m_fifoR[i] = m_linInR[idx] * (1.0f - a) + m_linInR[idx + 1] * a;
            }
            int drop = int(std::floor(endFrac));
            m_linFracPos = endFrac - drop;
            if (drop > 0) {
                m_linInL.erase(m_linInL.begin(), m_linInL.begin() + drop);
                m_linInR.erase(m_linInR.begin(), m_linInR.begin() + drop);
            }
            return;
        }

        if (m_mode == 2 || m_mode == 3) {
            // Exact Mixxx EngineBufferScaleSignalSmith callback chunking
            int cb = m_cbFrames;
            m_ssReadAcc += cb * m_tempo;
            int inNeed = int(std::floor(m_ssReadAcc));
            m_ssReadAcc -= inNeed;
            if (inNeed < 0) inNeed = 0;

            m_tmpL.resize(std::max(1, inNeed));
            m_tmpR.resize(std::max(1, inNeed));
            if (inNeed > 0) {
                m_reader->read(m_tmpL.data(), m_tmpR.data(), inNeed);
            }
            m_fifoL.resize(cb);
            m_fifoR.resize(cb);
            float* inPtrs[2] = {m_tmpL.data(), m_tmpR.data()};
            float* outPtrs[2] = {m_fifoL.data(), m_fifoR.data()};
            m_ss->process(inPtrs, inNeed, outPtrs, cb);
            return;
        }

        if (m_mode == 4 || m_mode == 5 || m_mode == 6) {
            while (m_fifoL.empty()) {
                int pass = (!m_canSplice || m_bReq.position < 0.0)
                        ? 0
                        : std::max(0, int(std::floor((m_bReq.position + m_jumpOffset) / double(m_loopFrames))));

                Bungee::InputChunk ic = m_bungee->specifyGrain(m_bReq);
                int len = ic.end - ic.begin;
                m_bBuf.resize(len * 2);

                auto fill = [&](int p) {
                    for (int i = 0; i < len; ++i) {
                        int u = ic.begin + i;
                        if (p == 0 && u < 0) {
                            m_bBuf[i] = 0.0f;
                            m_bBuf[len + i] = 0.0f;
                        } else if (!m_canSplice) {
                            m_bBuf[i] = fadedSample(u, 0);
                            m_bBuf[len + i] = fadedSample(u, 1);
                        } else {
                            int idx = m_loopStart + u - p * m_loopFrames;
                            m_bBuf[i] = m_trk.at(idx, 0);
                            m_bBuf[len + i] = m_trk.at(idx, 1);
                        }
                    }
                };

                if (m_canSplice && pass != m_bPrevPass) {
                    fill(m_bPrevPass);
                    m_bungee->analyseGrain(m_bBuf.data(), len, 0, 0);
                    fill(pass);
                    m_bungee->spliceGrain(m_bBuf.data(), len, 0, 0);
                } else {
                    fill(pass);
                    m_bungee->analyseGrain(m_bBuf.data(), len, 0, 0);
                }
                m_bPrevPass = pass;

                Bungee::OutputChunk oc{};
                m_bungee->synthesiseGrain(oc);
                m_bungee->next(m_bReq);

                if (oc.request[0] && !std::isnan(oc.request[0]->position) &&
                    (m_bStarted || oc.request[0]->position >= -1e-6)) {
                    m_bStarted = true;
                    if (oc.frameCount > 0) {
                        m_fifoL.resize(oc.frameCount);
                        m_fifoR.resize(oc.frameCount);
                        for (int i = 0; i < oc.frameCount; ++i) {
                            m_fifoL[i] = oc.data[i];
                            m_fifoR[i] = oc.data[i + oc.channelStride];
                        }
                    }
                }
            }
            return;
        }

        // Mode 7: original unlooped track
        int cb = 1024;
        m_fifoL.resize(cb);
        m_fifoR.resize(cb);
        for (int i = 0; i < cb; ++i) {
            double p = m_loopStart + double(m_origPos + i) * m_tempo;
            int idx = int(std::floor(p));
            float a = float(p - idx);
            m_fifoL[i] = m_trk.at(idx, 0) * (1.0f - a) + m_trk.at(idx + 1, 0) * a;
            m_fifoR[i] = m_trk.at(idx, 1) * (1.0f - a) + m_trk.at(idx + 1, 1) * a;
        }
        m_origPos += cb;
    }

    OwnedTrack m_trk;
    int m_sr;
    int m_loopStart;
    int m_loopFrames;
    double m_tempo;
    int m_cbFrames;
    int m_mode;

    std::unique_ptr<LoopReader> m_reader;
    std::unique_ptr<signalsmith::stretch::SignalsmithStretch<float>> m_ss;
    std::unique_ptr<Bungee::Stretcher<Bungee::Basic>> m_bungee;

    // Linear state
    double m_linFracPos = 0.0;
    std::vector<float> m_linInL, m_linInR;

    // Signalsmith state
    double m_ssReadAcc = 0.0;

    // Bungee state
    Bungee::Request m_bReq{};
    std::vector<float> m_bBuf;
    int m_bPrevPass = 0;
    bool m_bStarted = false;
    bool m_canSplice = false;
    int m_jumpOffset = 0;

    // Mode 7 state
    int64_t m_origPos = 0;

    // Shared scratch & output FIFO
    std::vector<float> m_tmpL, m_tmpR;
    std::vector<float> m_fifoL, m_fifoR;
    int m_fifoPos = 0;
};

std::vector<std::unique_ptr<LoopStream>> g_streams;

} // namespace

WASM_EXPORT int get_last_jump_offset() {
    return g_lastJumpOffsetFrames;
}

WASM_EXPORT int stream_create(
    const float* inL, const float* inR, int inFrames, int sampleRate,
    int loopStart, int loopFrames, double tempo, int callbackFrames, int mode)
{
    if (!inL || !inR || inFrames <= 0 || loopFrames < 64 || mode < 0 || mode > 7) {
        return -1;
    }
    if (sampleRate < 8000 || sampleRate > 192000) sampleRate = 44100;
    if (callbackFrames < 64) callbackFrames = 256;
    if (callbackFrames > 8192) callbackFrames = 8192;
    double spd = std::clamp(tempo, 0.4, 2.0);
    g_lastJumpOffsetFrames = 0;

    auto ptr = std::make_unique<LoopStream>(
            inL, inR, inFrames, sampleRate, loopStart, loopFrames, spd, callbackFrames, mode);
    for (int i = 0; i < int(g_streams.size()); ++i) {
        if (!g_streams[i]) {
            g_streams[i] = std::move(ptr);
            return i + 1;
        }
    }
    g_streams.push_back(std::move(ptr));
    return int(g_streams.size());
}

WASM_EXPORT int stream_render(int handle, float* outL, float* outR, int outFrames) {
    if (handle <= 0 || handle > int(g_streams.size()) || !g_streams[handle - 1] ||
        !outL || !outR || outFrames <= 0) {
        return -1;
    }
    return g_streams[handle - 1]->render(outL, outR, outFrames);
}

WASM_EXPORT int stream_get_jump_offset(int handle) {
    if (handle <= 0 || handle > int(g_streams.size()) || !g_streams[handle - 1]) {
        return 0;
    }
    return g_streams[handle - 1]->jumpOffset();
}

WASM_EXPORT void stream_destroy(int handle) {
    if (handle > 0 && handle <= int(g_streams.size())) {
        g_streams[handle - 1].reset();
    }
}

WASM_EXPORT int render_loop(
    const float* inL, const float* inR, int inFrames, int sampleRate,
    int loopStart, int loopFrames, double tempo, int callbackFrames,
    int mode, float* outL, float* outR, int outFrames)
{
    if (!outL || !outR || outFrames <= 0) return -1;
    int h = stream_create(inL, inR, inFrames, sampleRate, loopStart, loopFrames, tempo, callbackFrames, mode);
    if (h <= 0) return -1;
    int got = stream_render(h, outL, outR, outFrames);
    g_lastJumpOffsetFrames = stream_get_jump_offset(h);
    stream_destroy(h);
    return got;
}
