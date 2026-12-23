// Audio quality harness for the keylock scalers.
//
// Drives the real EngineMixer -> EngineDeck -> EngineBuffer -> ReadAheadManager
// -> CachingReader -> scaler path with generated WAV tracks and records the
// deck output (post EnginePregain, pre fader). Nothing in the audio path is
// substituted; only the sound card is missing, so callbacks run back to back.
//
// It is skipped unless MIXXX_SCALER_QUALITY_OUT names an output directory:
//
//   MIXXX_SCALER_QUALITY_OUT=/path/out mixxx-test --gtest_filter='ScalerQuality*'
//
// Optional environment:
//   MIXXX_SCALER_QUALITY_ENGINES  comma list: linear,soundtouch,rb_r3,bungee
//   MIXXX_SCALER_QUALITY_FILTER   only run scenarios whose name contains this
//   MIXXX_SCALER_QUALITY_RAW=1    also write each run's left channel as .f32
//   MIXXX_SCALER_QUALITY_SAMPLERATE  engine rate (tracks stay 44.1 kHz)
//   MIXXX_SCALER_QUALITY_LOOPS    text file with loops in other tracks, for
//                                 TrackLoops. One loop per line:
//                                 name wav-file start-frame frames tempo seconds
//
// Each run appends one JSON object to metrics.jsonl and plot data to
// plots.jsonl. tools/scaler_quality/report.py turns them into a report.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numeric>
#include <thread>
#include <vector>

#include "control/controlobject.h"
#include "engine/bufferscalers/enginebufferscale.h"
#include "engine/bufferscalers/loopjumpsearch.h"
#include "engine/enginebuffer.h"
#include "engine/readaheadmanager.h"
#include "sources/soundsourceproxy.h"
#include "test/signalpathtest.h"
#include "track/track.h"
#include "util/samplebuffer.h"

namespace {

constexpr int kTrackRate = 44100; // generated tracks
// Engine (output) sample rate; MIXXX_SCALER_QUALITY_SAMPLERATE overrides it.
int gOutRate = 44100;
constexpr double kSineHz = 440.0;
constexpr double kSineAmp = 0.5;
constexpr double kTrackSeconds = 12.0;
constexpr double kClickPeriodSec = 0.5;
constexpr double kClickFirstSec = 0.25;
constexpr double kClickAmp = 0.8;
constexpr double kClickHz = 3000.0;
constexpr double kClickLenSec = 0.0015;
constexpr double kMusicDrumsSec = 6.0;

double dB(double ratio) {
    return ratio > 0 ? 20.0 * std::log10(ratio) : -200.0;
}

// Mirrors EnginePregain's vinyl emulation gain (pregain 1.0, no ReplayGain).
double expectedSpeedGain(double speed, double pregain = 1.0) {
    double g = std::log10(std::fabs(speed) * 4.0 + 1.0) / std::log10(5.0);
    if (pregain > 0.9) {
        g = std::min(1.0, g);
    } else {
        g = std::min(0.9 / pregain, g);
    }
    return g;
}

bool writeWavFloatStereo(const QString& path, const std::vector<float>& mono) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    const uint32_t frames = static_cast<uint32_t>(mono.size());
    const uint32_t dataBytes = frames * 2 * 4;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4);
    u32(36 + dataBytes);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    u32(16);
    u16(3); // IEEE float
    u16(2);
    u32(kTrackRate);
    u32(kTrackRate * 2 * 4);
    u16(2 * 4);
    u16(32);
    f.write("data", 4);
    u32(dataBytes);
    std::vector<float> stereo(mono.size() * 2);
    for (size_t i = 0; i < mono.size(); ++i) {
        stereo[2 * i] = mono[i];
        stereo[2 * i + 1] = mono[i];
    }
    f.write(reinterpret_cast<const char*>(stereo.data()), dataBytes);
    return true;
}

std::vector<float> makeSine() {
    const size_t n = static_cast<size_t>(kTrackSeconds * kTrackRate);
    std::vector<float> s(n);
    for (size_t i = 0; i < n; ++i) {
        s[i] = static_cast<float>(kSineAmp * std::sin(2 * M_PI * kSineHz * i / kTrackRate));
    }
    return s;
}

// Click centred on frame c: Hann windowed 3 kHz burst, 1.5 ms long.
std::vector<double> clickCentersFrames() {
    std::vector<double> c;
    for (double t = kClickFirstSec; t < kTrackSeconds - 0.1; t += kClickPeriodSec) {
        c.push_back(t * kTrackRate);
    }
    return c;
}

std::vector<float> makeClicks() {
    const size_t n = static_cast<size_t>(kTrackSeconds * kTrackRate);
    std::vector<float> s(n, 0.0f);
    const int len = static_cast<int>(kClickLenSec * kTrackRate);
    for (double c : clickCentersFrames()) {
        const int start = static_cast<int>(c) - len / 2;
        for (int i = 0; i < len; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * M_PI * (i + 0.5) / len);
            s[start + i] = static_cast<float>(kClickAmp * w *
                    std::sin(2 * M_PI * kClickHz * (i - len / 2) / kTrackRate));
        }
    }
    return s;
}

// Near full scale programme material. 0..6 s: a sustained 7 note chord only
// (for envelope modulation / "warping" checks). 6..12 s: the chord plus a kick
// every 0.5 s and noise hats every 0.25 s. Normalised to a 0.95 peak ("just
// below clipping").
std::vector<float> makeMusic() {
    const size_t n = static_cast<size_t>(kTrackSeconds * kTrackRate);
    std::vector<double> s(n, 0.0);
    const double partials[] = {110.0, 164.81, 220.0, 277.18, 329.63, 440.0, 659.26};
    for (size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kTrackRate;
        double v = 0;
        int k = 1;
        for (double f : partials) {
            v += std::sin(2 * M_PI * f * t + k) / (1.0 + 0.3 * k);
            ++k;
        }
        s[i] = 0.12 * v;
    }
    uint32_t lcg = 12345;
    for (double t0 = kMusicDrumsSec; t0 < kTrackSeconds; t0 += 0.25) {
        const size_t b = static_cast<size_t>(t0 * kTrackRate);
        const bool kick = std::fmod(t0, 0.5) < 1e-9;
        for (size_t i = 0; i < static_cast<size_t>(0.2 * kTrackRate) && b + i < n; ++i) {
            const double t = static_cast<double>(i) / kTrackRate;
            if (kick) {
                const double f = 50.0 + 100.0 * std::exp(-t * 30.0);
                s[b + i] += 0.6 * std::exp(-t * 12.0) * std::sin(2 * M_PI * f * t);
            }
            lcg = lcg * 1664525u + 1013904223u;
            const double noise = (static_cast<double>(lcg >> 8) / (1u << 24)) * 2.0 - 1.0;
            s[b + i] += 0.25 * std::exp(-t * 80.0) * noise;
        }
    }
    double peak = 0;
    for (double v : s) {
        peak = std::max(peak, std::fabs(v));
    }
    std::vector<float> out(n);
    for (size_t i = 0; i < n; ++i) {
        out[i] = static_cast<float>(s[i] * 0.95 / peak);
    }
    return out;
}

enum class Engine {
    Linear,
    SoundTouch,
    RubberBandR3,
    Bungee,
    Signalsmith,
};

struct EngineInfo {
    Engine engine;
    const char* name;
    const char* expectedClass;
};

const std::vector<EngineInfo>& allEngines() {
    static const std::vector<EngineInfo> engines = {
            {Engine::Linear, "linear", "EngineBufferScaleLinear"},
            {Engine::SoundTouch, "soundtouch", "EngineBufferScaleST"},
#ifdef __RUBBERBAND__
            {Engine::RubberBandR3, "rb_r3", "EngineBufferScaleRubberBand"},
#endif
#ifdef __BUNGEE__
            {Engine::Bungee, "bungee", "EngineBufferScaleBungee"},
#endif
#ifdef __SIGNALSMITH__
            {Engine::Signalsmith, "signalsmith", "EngineBufferScaleSignalSmith"},
#endif
    };
    return engines;
}

enum class Signal {
    Sine,
    Clicks,
    Music
};

struct Event {
    double atSec; // output time, relative to run start
    std::function<void()> action;
    QString label;
    double windowSec = 0.4; // analysis window after the event
    double refTempo = 0.0;  // tempo after the event, 0 = the run's tempo
};

struct Scenario {
    QString name;
    QString kind; // steady, start_stop, seek, loop, tempo_change, reverse_toggle
    Signal signal = Signal::Sine;
    EngineInfo engine;
    int bufferFrames = 1024;
    double tempo = 1.0;
    bool reverse = false;
    double startSec = 1.0;
    double durationSec = 3.0;
    bool startPlaying = true;
    double loopLenSec = 0.0; // > 0 enables a loop [startSec, startSec + loopLenSec)
    double pregain = 1.0;    // deck gain knob
    std::vector<Event> events;
};

struct Recording {
    std::vector<float> left;
    std::vector<float> right;
    std::vector<double> cbPosFrames; // m_playPos before each callback (+1 at end)
    std::vector<double> cbTempo;     // signed tempo during each callback
    std::vector<double> cbNanos;
    std::vector<int64_t> eventFrames;
    QString scalerClassStart;
    QString scalerClassEnd;
};

// ---------------------------------------------------------------- analysis

std::vector<float> peakEnvelope(const std::vector<float>& x, int halfWin) {
    const int n = static_cast<int>(x.size());
    std::vector<float> e(n, 0.0f);
    for (int i = 0; i < n; ++i) {
        float m = 0;
        const int a = std::max(0, i - halfWin);
        const int b = std::min(n - 1, i + halfWin);
        for (int j = a; j <= b; ++j) {
            m = std::max(m, std::fabs(x[j]));
        }
        e[i] = m;
    }
    return e;
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) {
        return 0;
    }
    std::sort(v.begin(), v.end());
    const double idx = p * (v.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = std::min(v.size() - 1, lo + 1);
    return v[lo] + (v[hi] - v[lo]) * (idx - lo);
}

double median(std::vector<double> v) {
    return percentile(std::move(v), 0.5);
}

// Residual of the sine annihilating filter x[n+1] - 2cos(w)x[n] + x[n-1].
// Zero for any clean sine of angular frequency w; spikes at discontinuities.
std::vector<float> sineResidual(const std::vector<float>& x, const std::vector<float>& hzPerFrame) {
    const size_t n = x.size();
    std::vector<float> r(n, 0.0f);
    for (size_t i = 1; i + 1 < n; ++i) {
        const double c = 2.0 * std::cos(2 * M_PI * hzPerFrame[i] / gOutRate);
        r[i] = static_cast<float>(x[i + 1] - c * x[i] + x[i - 1]);
    }
    return r;
}

QJsonArray decimatedEnvelopeDb(const std::vector<float>& env, double ref, int step) {
    QJsonArray a;
    for (size_t i = 0; i < env.size(); i += step) {
        float m = 0;
        for (size_t j = i; j < std::min(env.size(), i + step); ++j) {
            m = std::max(m, env[j]);
        }
        a.append(std::round(dB(m / ref) * 100.0) / 100.0);
    }
    return a;
}

QJsonArray excerpt(const std::vector<float>& x, int64_t center, int half) {
    QJsonArray a;
    for (int64_t i = center - half; i < center + half; ++i) {
        a.append(i >= 0 && i < static_cast<int64_t>(x.size())
                        ? std::round(x[i] * 1e5) / 1e5
                        : 0.0);
    }
    return a;
}

struct SteadyStats {
    double rmsDb = 0; // re input RMS at unity gain
    double peak = 0;
    int clipped = 0;
    double amDepthDb = 0; // 20log10(p99/p1) of per-ms peak envelope
    double modHz = 0;     // strongest envelope modulation 0.5..100 Hz
    double modPct = 0;    // its modulation index in percent
    double freqMeanHz = 0;
    double freqStdCents = 0;
    double freqMaxDevCents = 0;
    double snrMedianDb = 0;
    double snrMinDb = 0;
    double residualBaselineDb = 0; // median |sine residual| re amplitude
    double residualMaxDb = 0;
    int dropouts = 0;
};

SteadyStats steadyStats(const std::vector<float>& x,
        const std::vector<float>& env,
        const std::vector<float>& residual,
        double hz,
        double inputRms,
        int64_t a,
        int64_t b) {
    SteadyStats s;
    if (b - a < gOutRate / 4) {
        return s;
    }
    double sq = 0;
    for (int64_t i = a; i < b; ++i) {
        sq += double(x[i]) * x[i];
        s.peak = std::max(s.peak, double(std::fabs(x[i])));
        if (std::fabs(x[i]) >= 1.0f) {
            ++s.clipped;
        }
    }
    s.rmsDb = dB(std::sqrt(sq / (b - a)) / inputRms);

    // per-ms peak envelope
    const int ms = gOutRate / 1000;
    std::vector<double> envMs;
    for (int64_t i = a; i + ms <= b; i += ms) {
        float m = 0;
        for (int j = 0; j < ms; ++j) {
            m = std::max(m, env[i + j]);
        }
        envMs.push_back(m);
    }
    const double envMean = std::accumulate(envMs.begin(), envMs.end(), 0.0) / envMs.size();
    s.amDepthDb = dB(percentile(envMs, 0.99) / std::max(1e-9, percentile(envMs, 0.01)));
    // modulation spectrum of the envelope (1 kHz sampled)
    double bestMag = 0;
    for (double f = 0.5; f <= 100.0; f += 0.25) {
        double re = 0, im = 0;
        for (size_t i = 0; i < envMs.size(); ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / (envMs.size() - 1));
            const double v = (envMs[i] - envMean) * w;
            re += v * std::cos(2 * M_PI * f * i / 1000.0);
            im -= v * std::sin(2 * M_PI * f * i / 1000.0);
        }
        // Hann coherent gain 0.5
        const double mag = 2.0 * std::sqrt(re * re + im * im) / (0.5 * envMs.size());
        if (mag > bestMag) {
            bestMag = mag;
            s.modHz = f;
        }
    }
    s.modPct = 100.0 * bestMag / std::max(1e-9, envMean);

    // per cycle frequency from rising zero crossings
    std::vector<double> crossings;
    for (int64_t i = a; i + 1 < b; ++i) {
        if (x[i] < 0 && x[i + 1] >= 0) {
            crossings.push_back(i + x[i] / (x[i] - x[i + 1]));
        }
    }
    std::vector<double> cents;
    double fsum = 0;
    for (size_t i = 1; i < crossings.size(); ++i) {
        const double f = gOutRate / (crossings[i] - crossings[i - 1]);
        fsum += f;
        cents.push_back(1200.0 * std::log2(f / hz));
    }
    if (!cents.empty()) {
        s.freqMeanHz = fsum / cents.size();
        const double mean = std::accumulate(cents.begin(), cents.end(), 0.0) / cents.size();
        double var = 0;
        for (double c : cents) {
            var += (c - mean) * (c - mean);
            s.freqMaxDevCents = std::max(s.freqMaxDevCents, std::fabs(c));
        }
        s.freqStdCents = std::sqrt(var / cents.size());
    }

    // block least squares sine fit at the expected frequency
    std::vector<double> snrs;
    const int blk = 4096;
    for (int64_t i0 = a; i0 + blk <= b; i0 += blk) {
        double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0, xx = 0;
        for (int i = 0; i < blk; ++i) {
            const double ph = 2 * M_PI * hz * i / gOutRate;
            const double c = std::cos(ph), sn = std::sin(ph), v = x[i0 + i];
            cc += c * c;
            ss += sn * sn;
            cs += c * sn;
            xc += v * c;
            xs += v * sn;
            xx += v * v;
        }
        const double det = cc * ss - cs * cs;
        const double ca = (xc * ss - xs * cs) / det;
        const double sa = (xs * cc - xc * cs) / det;
        const double fitted = ca * xc + sa * xs; // energy explained
        const double resid = std::max(1e-12, xx - fitted);
        snrs.push_back(10.0 * std::log10(std::max(1e-12, fitted) / resid));
    }
    s.snrMedianDb = median(snrs);
    s.snrMinDb = snrs.empty() ? 0 : *std::min_element(snrs.begin(), snrs.end());

    std::vector<double> absRes;
    double maxRes = 0;
    for (int64_t i = a; i < b; ++i) {
        absRes.push_back(std::fabs(residual[i]));
        maxRes = std::max(maxRes, double(std::fabs(residual[i])));
    }
    const double amp = std::max(1e-9, median(envMs));
    s.residualBaselineDb = dB(median(absRes) / amp);
    s.residualMaxDb = dB(maxRes / amp);

    // dropouts: >= 2 ms of near silence inside a sine
    int run = 0;
    for (int64_t i = a; i < b; ++i) {
        if (std::fabs(x[i]) < 1e-4f) {
            if (++run == 2 * ms) {
                ++s.dropouts;
            }
        } else {
            run = 0;
        }
    }
    return s;
}

QJsonObject steadyJson(const SteadyStats& s) {
    QJsonObject o;
    o["rms_db"] = s.rmsDb;
    o["peak"] = s.peak;
    o["clipped_samples"] = s.clipped;
    o["am_depth_db"] = s.amDepthDb;
    o["mod_hz"] = s.modHz;
    o["mod_pct"] = s.modPct;
    o["freq_mean_hz"] = s.freqMeanHz;
    o["freq_std_cents"] = s.freqStdCents;
    o["freq_maxdev_cents"] = s.freqMaxDevCents;
    o["snr_median_db"] = s.snrMedianDb;
    o["snr_min_db"] = s.snrMinDb;
    o["residual_baseline_db"] = s.residualBaselineDb;
    o["residual_max_db"] = s.residualMaxDb;
    o["dropouts"] = s.dropouts;
    return o;
}

// Envelope behaviour after an event at frame e, relative to amplitude ref.
QJsonObject eventJson(const std::vector<float>& env,
        const std::vector<float>& residual,
        int64_t e,
        int64_t windowFrames,
        double ref,
        double residualBaseline) {
    QJsonObject o;
    const int64_t n = static_cast<int64_t>(env.size());
    const int64_t a = std::max<int64_t>(0, e - gOutRate / 200);
    const int64_t b = std::min<int64_t>(n, e + windowFrames);
    double minEnv = 1e9, maxEnv = 0, runMax = 0, sag = 0, maxRes = 0;
    int64_t below = 0, lastOutside = -1, firstWithin1dB = -1;
    for (int64_t i = a; i < b; ++i) {
        const double v = env[i];
        minEnv = std::min(minEnv, v);
        maxEnv = std::max(maxEnv, v);
        if (i >= e) {
            runMax = std::max(runMax, v);
            if (runMax > 0.1 * ref && v > 0) {
                sag = std::max(sag, dB(runMax / v));
            }
            if (v < ref * 0.891) {
                ++below;
            }
            if (std::fabs(dB(std::max(1e-9, v) / ref)) > 1.0) {
                lastOutside = i;
            } else if (firstWithin1dB < 0) {
                firstWithin1dB = i;
            }
        }
        maxRes = std::max(maxRes, double(std::fabs(residual[i])));
    }
    o["frame"] = static_cast<double>(e);
    o["dip_db"] = dB(minEnv / ref);
    o["overshoot_db"] = dB(maxEnv / ref);
    o["sag_db"] = sag;
    o["below_1db_ms"] = 1000.0 * below / gOutRate;
    o["settle_ms"] = lastOutside < 0 ? 0.0 : 1000.0 * (lastOutside - e) / gOutRate;
    o["reach_ms"] = firstWithin1dB < 0 ? -1.0 : 1000.0 * (firstWithin1dB - e) / gOutRate;
    o["click_db"] = dB(maxRes / ref);
    o["click_over_baseline_db"] = dB(maxRes / ref) - residualBaseline;
    return o;
}

// Expected output frame at which the reported play position passes source
// frame s, or -1. Interpolates linearly within each callback.
double expectedOutputFrame(const Recording& r, int bufferFrames, double s, int64_t from = 0) {
    for (size_t c = std::max<int64_t>(0, from / bufferFrames); c + 1 < r.cbPosFrames.size(); ++c) {
        const double p0 = r.cbPosFrames[c];
        const double p1 = r.cbPosFrames[c + 1];
        if (p0 == p1) {
            continue;
        }
        if ((s >= p0 && s < p1) || (s <= p0 && s > p1)) {
            return c * bufferFrames + bufferFrames * (s - p0) / (p1 - p0);
        }
    }
    return -1;
}

} // namespace

class ScalerQualityTest : public BaseSignalPathTest {
  protected:
    void SetUp() override {
        BaseSignalPathTest::SetUp();
        m_outDir = qEnvironmentVariable("MIXXX_SCALER_QUALITY_OUT");
        if (m_outDir.isEmpty()) {
            GTEST_SKIP() << "Set MIXXX_SCALER_QUALITY_OUT to run the scaler quality harness";
        }
        QDir().mkpath(m_outDir);
        m_filter = qEnvironmentVariable("MIXXX_SCALER_QUALITY_FILTER");
        m_writeRaw = qEnvironmentVariable("MIXXX_SCALER_QUALITY_RAW") == "1";
        gOutRate = qEnvironmentVariableIntValue("MIXXX_SCALER_QUALITY_SAMPLERATE");
        if (gOutRate <= 0) {
            gOutRate = kTrackRate;
        }
        const QString engines = qEnvironmentVariable("MIXXX_SCALER_QUALITY_ENGINES");
        for (const auto& e : allEngines()) {
            if (engines.isEmpty() || engines.split(',').contains(e.name)) {
                m_engines.push_back(e);
            }
        }
        ControlObject::set(ConfigKey(QStringLiteral("[App]"), QStringLiteral("samplerate")),
                gOutRate);

        ASSERT_TRUE(m_tracksDir.isValid());
        const QString sine = m_tracksDir.filePath("sine440.wav");
        const QString clicks = m_tracksDir.filePath("clicks.wav");
        const QString music = m_tracksDir.filePath("music.wav");
        ASSERT_TRUE(writeWavFloatStereo(sine, makeSine()));
        ASSERT_TRUE(writeWavFloatStereo(clicks, makeClicks()));
        ASSERT_TRUE(writeWavFloatStereo(music, makeMusic()));
        if (m_writeRaw) {
            // inputs for offline comparisons (tools/scaler_quality)
            for (const QString& f : {sine, clicks, music}) {
                QFile::copy(f, QDir(m_outDir).filePath(QFileInfo(f).fileName()));
            }
        }
        ASSERT_TRUE(loadTrack(m_pMixerDeck1.get(), Track::newTemporary(sine)));
        ASSERT_TRUE(loadTrack(m_pMixerDeck2.get(), Track::newTemporary(clicks)));
        ASSERT_TRUE(loadTrack(m_pMixerDeck3.get(), Track::newTemporary(music)));
        for (int d = 0; d < 3; ++d) {
            const QString g = group(d);
            ControlObject::set(ConfigKey(g, "rateRange"), 0.9);
            ControlObject::set(ConfigKey(g, "quantize"), 0.0);
            ControlObject::set(ConfigKey(g, "pregain"), 1.0);
            warmCache(d);
        }
    }

    static QString group(int deck) {
        return deck == 0 ? m_sGroup1 : deck == 1 ? m_sGroup2
                                                 : m_sGroup3;
    }
    EngineDeck* channel(int deck) {
        return deck == 0 ? m_pChannel1 : deck == 1 ? m_pChannel2
                                                   : m_pChannel3;
    }
    EngineBuffer* buffer(int deck) {
        return channel(deck)->getEngineBuffer();
    }

    void process(int bufferFrames) {
        m_pEngineMixer->process(bufferFrames * 2);
    }

    void seekFrames(int deck, double frame) {
        buffer(deck)->queueNewPlaypos(mixxx::audio::FramePos(frame), EngineBuffer::SEEK_EXACT);
    }

    // Read the whole (12 s, 65 chunk) track once so the 80 chunk cache never
    // misses during measurement.
    void warmCache(int deck) {
        const QString g = group(deck);
        ControlObject::set(ConfigKey(g, "keylock"), 0.0);
        ControlObject::set(ConfigKey(g, "rate"), 0.0);
        for (double sec = 0; sec < kTrackSeconds; sec += 0.05) {
            seekFrames(deck, sec * kTrackRate);
            for (int i = 0; i < 4; ++i) {
                process(1024);
                std::this_thread::sleep_for(std::chrono::microseconds(300));
            }
        }
    }

    void setTempo(int deck, double tempo) {
        ControlObject::set(ConfigKey(group(deck), "rate"), (tempo - 1.0) / 0.9);
    }

    void selectEngine(int deck, const EngineInfo& e) {
        const QString g = group(deck);
        if (e.engine == Engine::Linear) {
            ControlObject::set(ConfigKey(g, "keylock"), 0.0);
            return;
        }
        int value = 0;
        switch (e.engine) {
        case Engine::SoundTouch:
            value = static_cast<int>(EngineBuffer::KeylockEngine::SoundTouch);
            break;
#ifdef __RUBBERBAND__
        case Engine::RubberBandR3:
            value = static_cast<int>(EngineBuffer::KeylockEngine::RubberBandFiner);
            break;
#endif
#ifdef __BUNGEE__
        case Engine::Bungee:
            value = static_cast<int>(EngineBuffer::KeylockEngine::Bungee);
            break;
#endif
#ifdef __SIGNALSMITH__
        case Engine::Signalsmith:
            value = static_cast<int>(EngineBuffer::KeylockEngine::SignalSmithDefault);
            break;
#endif
        default:
            break;
        }
        ControlObject::set(ConfigKey(QStringLiteral("[App]"), QStringLiteral("keylock_engine")),
                value);
        ControlObject::set(ConfigKey(g, "keylock"), 1.0);
    }

    QString scalerClass(int deck) {
        return QString::fromLatin1(buffer(deck)->m_pScale->metaObject()->className());
    }

    static int deckFor(Signal s) {
        return s == Signal::Sine ? 0 : s == Signal::Clicks ? 1
                                                           : 2;
    }

    // Puts the deck into a known stopped state at startSec with the engine
    // active. Scalers are only switched while transport runs, so play briefly
    // elsewhere first and wait for (Bungee's worker published) scaler.
    bool prepare(const Scenario& run) {
        const int deck = deckFor(run.signal);
        const QString g = group(deck);
        for (int d = 0; d < 3; ++d) {
            ControlObject::set(ConfigKey(group(d), "play"), 0.0);
            ControlObject::set(ConfigKey(group(d), "reverse"), 0.0);
            // disable looping (a valid, unused loop near the track end)
            buffer(d)->setLoop(mixxx::audio::FramePos(11.6 * kTrackRate),
                    mixxx::audio::FramePos(11.7 * kTrackRate),
                    false);
        }
        process(run.bufferFrames);
        process(run.bufferFrames);
        selectEngine(deck, run.engine);
        setTempo(deck, run.tempo);
        ControlObject::set(ConfigKey(g, "pregain"), run.pregain);
        ControlObject::set(ConfigKey(g, "reverse"), run.reverse ? 1.0 : 0.0);
        seekFrames(deck, 6.0 * kTrackRate);
        process(run.bufferFrames);
        ControlObject::set(ConfigKey(g, "play"), 1.0);
        bool ok = false;
        for (int i = 0; i < 2000; ++i) {
            process(run.bufferFrames);
            if (scalerClass(deck) == run.engine.expectedClass && i > 20) {
                ok = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        ControlObject::set(ConfigKey(g, "play"), 0.0);
        for (int i = 0; i < 4; ++i) {
            process(run.bufferFrames);
        }
        if (run.loopLenSec > 0) {
            const double a = run.startSec * kTrackRate;
            buffer(deck)->setLoop(mixxx::audio::FramePos(a),
                    mixxx::audio::FramePos(a + run.loopLenSec * kTrackRate),
                    true);
        }
        seekFrames(deck, run.startSec * kTrackRate);
        process(run.bufferFrames);
        process(run.bufferFrames);
        return ok;
    }

    Recording record(const Scenario& run) {
        const int deck = deckFor(run.signal);
        const QString g = group(deck);
        Recording r;
        r.scalerClassStart = scalerClass(deck);
        const int callbacks = static_cast<int>(
                std::ceil(run.durationSec * gOutRate / run.bufferFrames));
        r.left.reserve(callbacks * run.bufferFrames);
        r.right.reserve(callbacks * run.bufferFrames);
        std::vector<bool> fired(run.events.size(), false);
        if (run.startPlaying) {
            ControlObject::set(ConfigKey(g, "play"), 1.0);
        }
        for (int c = 0; c < callbacks; ++c) {
            const double tSec = static_cast<double>(c) * run.bufferFrames / gOutRate;
            for (size_t e = 0; e < run.events.size(); ++e) {
                if (!fired[e] && tSec >= run.events[e].atSec) {
                    fired[e] = true;
                    run.events[e].action();
                    r.eventFrames.push_back(static_cast<int64_t>(c) * run.bufferFrames);
                }
            }
            r.cbPosFrames.push_back(buffer(deck)->getPlayPos().value());
            const auto t0 = std::chrono::steady_clock::now();
            process(run.bufferFrames);
            const auto t1 = std::chrono::steady_clock::now();
            r.cbNanos.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count());
            r.cbTempo.push_back(buffer(deck)->getSpeed());
            const auto out = m_pEngineMixer->getDeckBuffer(deck);
            for (int i = 0; i < run.bufferFrames; ++i) {
                r.left.push_back(out[2 * i]);
                r.right.push_back(out[2 * i + 1]);
            }
        }
        r.cbPosFrames.push_back(buffer(deck)->getPlayPos().value());
        r.scalerClassEnd = scalerClass(deck);
        ControlObject::set(ConfigKey(g, "play"), 0.0);
        return r;
    }

    void runAndAnalyse(const Scenario& run) {
        if (!m_filter.isEmpty() && !run.name.contains(m_filter)) {
            return;
        }
        const bool active = prepare(run);
        const Recording r = record(run);
        const int64_t n = static_cast<int64_t>(r.left.size());
        const bool keylock = run.engine.engine != Engine::Linear;

        QJsonObject m;
        m["name"] = run.name;
        m["kind"] = run.kind;
        m["engine"] = run.engine.name;
        m["signal"] = run.signal == Signal::Sine ? "sine" : run.signal == Signal::Clicks ? "clicks"
                                                                                         : "music";
        m["buffer_frames"] = run.bufferFrames;
        m["engine_rate"] = gOutRate;
        m["buffer_ms"] = 1000.0 * run.bufferFrames / gOutRate;
        m["tempo"] = run.tempo;
        m["reverse"] = run.reverse;
        m["loop_len_ms"] = run.loopLenSec * 1000.0;
        m["scaler_class_start"] = r.scalerClassStart;
        m["scaler_class_end"] = r.scalerClassEnd;
        m["engine_active"] = active && r.scalerClassStart == run.engine.expectedClass &&
                r.scalerClassEnd == run.engine.expectedClass;

        // processing time
        {
            std::vector<double> ms;
            for (double ns : r.cbNanos) {
                ms.push_back(ns / 1e6);
            }
            const double cbMs = 1000.0 * run.bufferFrames / gOutRate;
            QJsonObject t;
            t["mean_ms"] = std::accumulate(ms.begin(), ms.end(), 0.0) / ms.size();
            t["p99_ms"] = percentile(ms, 0.99);
            t["max_ms"] = *std::max_element(ms.begin(), ms.end());
            t["max_pct_of_callback"] = 100.0 * t["max_ms"].toDouble() / cbMs;
            t["mean_pct_of_callback"] = 100.0 * t["mean_ms"].toDouble() / cbMs;
            m["timing"] = t;
        }

        // per frame expected frequency (keylock keeps 440 Hz)
        std::vector<float> hz(n);
        for (int64_t i = 0; i < n; ++i) {
            const double t = std::fabs(r.cbTempo[i / run.bufferFrames]);
            hz[i] = static_cast<float>(keylock ? kSineHz : kSineHz * (t > 0 ? t : run.tempo));
        }
        const double minHz = *std::min_element(hz.begin(), hz.end());
        const int halfWin = static_cast<int>(std::ceil(0.5 * gOutRate / minHz));
        const std::vector<float> env = peakEnvelope(r.left, halfWin);
        const std::vector<float> res = sineResidual(r.left, hz);
        const double gain = expectedSpeedGain(run.tempo, run.pregain);
        m["pregain"] = run.pregain;
        m["expected_speed_gain_db"] = dB(gain);

        QJsonObject plot;
        plot["name"] = run.name;

        if (run.signal == Signal::Sine) {
            const double ampRef = kSineAmp * gain;
            const double hzSteady = keylock ? kSineHz : kSineHz * run.tempo;
            int64_t sa = static_cast<int64_t>(0.7 * gOutRate);
            int64_t sb = n - gOutRate / 10;
            if (!r.eventFrames.empty() && run.kind != "loop") {
                sb = std::min(sb, r.eventFrames.front() - gOutRate / 50);
            }
            const SteadyStats s = steadyStats(r.left,
                    env,
                    res,
                    hzSteady,
                    kSineAmp / std::sqrt(2.0),
                    sa,
                    sb);
            m["steady"] = steadyJson(s);
            QJsonArray events;
            for (size_t e = 0; e < r.eventFrames.size(); ++e) {
                QJsonObject ev = eventJson(env,
                        res,
                        r.eventFrames[e],
                        static_cast<int64_t>(
                                run.events[e].windowSec * gOutRate),
                        kSineAmp *
                                expectedSpeedGain(run.events[e].refTempo > 0
                                                ? run.events[e].refTempo
                                                : run.tempo),
                        s.residualBaselineDb);
                ev["label"] = run.events[e].label;
                events.append(ev);
                plot["excerpt_" + QString::number(e)] = excerpt(r.left,
                        r.eventFrames[e],
                        static_cast<int>(0.03 * gOutRate));
            }
            if (run.kind == "start_stop") {
                // the run itself starts at frame 0 with play
                QJsonObject ev = eventJson(env,
                        res,
                        0,
                        static_cast<int64_t>(0.4 * gOutRate),
                        ampRef,
                        s.residualBaselineDb);
                ev["label"] = "start";
                events.insert(0, ev);
                plot["excerpt_start"] = excerpt(r.left,
                        static_cast<int>(0.02 * gOutRate),
                        static_cast<int>(0.03 * gOutRate));
                if (!r.eventFrames.empty()) {
                    // fade-out: time until -40 dB and monotonicity
                    const int64_t e = r.eventFrames.front();
                    double runMin = 1e9, bump = 0;
                    int64_t silentAt = -1;
                    for (int64_t i = e; i < n; ++i) {
                        runMin = std::min(runMin, double(env[i]));
                        if (env[i] > 0 && runMin > 0) {
                            bump = std::max(bump, dB(env[i] / runMin));
                        }
                        if (silentAt < 0 && env[i] < ampRef * 0.01) {
                            silentAt = i;
                        }
                    }
                    m["stop_to_minus40db_ms"] = silentAt < 0
                            ? -1.0
                            : 1000.0 * (silentAt - e) / gOutRate;
                    m["stop_bump_db"] = bump;
                }
            }
            if (run.kind == "loop") {
                // Wrap times from the reported position jumping back.
                QJsonArray wraps;
                std::vector<int64_t> wrapFrames;
                for (size_t c = 1; c < r.cbPosFrames.size(); ++c) {
                    const double d = r.cbPosFrames[c] - r.cbPosFrames[c - 1];
                    if ((run.reverse ? d > 0 : d < 0)) {
                        // the jump happened inside callback c-1: locate it by
                        // extrapolating the previous callback's advance
                        const double p = r.cbPosFrames[c - 1];
                        const double loopEnd = (run.startSec + run.loopLenSec) * kTrackRate;
                        const double adv = std::fabs(run.tempo) *
                                run.bufferFrames * kTrackRate / gOutRate;
                        const double frac = std::clamp((loopEnd - p) / adv, 0.0, 1.0);
                        wrapFrames.push_back(static_cast<int64_t>(
                                (c - 1 + frac) * run.bufferFrames));
                    }
                }
                const int64_t loopOut = static_cast<int64_t>(
                        run.loopLenSec * gOutRate / std::fabs(run.tempo));
                std::vector<double> dips, clicks, overs;
                // synchronous average of the envelope around wraps, -L/2..+L/2
                const int64_t half = std::min<int64_t>(loopOut / 2, gOutRate / 10);
                std::vector<double> avg(2 * half, 0.0);
                int used = 0;
                for (int64_t w : wrapFrames) {
                    if (w - half < static_cast<int64_t>(0.5 * gOutRate) || w + half >= n) {
                        continue;
                    }
                    double mn = 1e9, mx = 0, mr = 0;
                    for (int64_t i = w - half; i < w + half; ++i) {
                        mn = std::min(mn, double(env[i]));
                        mx = std::max(mx, double(env[i]));
                        mr = std::max(mr, double(std::fabs(res[i])));
                        avg[i - (w - half)] += env[i];
                    }
                    ++used;
                    dips.push_back(dB(mn / ampRef));
                    overs.push_back(dB(mx / ampRef));
                    clicks.push_back(dB(mr / ampRef));
                    wraps.append(static_cast<double>(w));
                }
                QJsonObject lw;
                lw["count"] = used;
                lw["dip_db_median"] = median(dips);
                lw["dip_db_worst"] = dips.empty() ? 0 : *std::min_element(dips.begin(), dips.end());
                lw["overshoot_db_worst"] = overs.empty()
                        ? 0
                        : *std::max_element(overs.begin(), overs.end());
                lw["click_db_median"] = median(clicks);
                lw["click_db_worst"] = clicks.empty()
                        ? 0
                        : *std::max_element(clicks.begin(), clicks.end());
                m["loop_wraps"] = lw;
                QJsonArray avgDb;
                for (int64_t i = 0; i < 2 * half; i += gOutRate / 2000) {
                    avgDb.append(used ? std::round(dB(avg[i] / used / ampRef) * 100) / 100 : 0.0);
                }
                plot["wrap_avg_env_db"] = avgDb;
                plot["wrap_avg_step_ms"] = 0.5;
                plot["wraps"] = wraps;
                // excerpt of the worst wrap
                if (!dips.empty()) {
                    size_t worst = std::min_element(dips.begin(), dips.end()) - dips.begin();
                    plot["excerpt_wrap"] = excerpt(r.left,
                            static_cast<int64_t>(wraps[static_cast<int>(worst)].toDouble()),
                            static_cast<int>(0.03 * gOutRate));
                }
            }
            m["events"] = events;
            plot["env_db"] = decimatedEnvelopeDb(env, ampRef, gOutRate / 1000);
            plot["env_step_ms"] = 1.0;
        } else if (run.signal == Signal::Clicks) {
            // energy envelope, 1 ms boxcar
            const int w = gOutRate / 1000;
            std::vector<double> e2(n, 0.0);
            double acc = 0;
            for (int64_t i = 0; i < n; ++i) {
                acc += double(r.left[i]) * r.left[i];
                if (i >= w) {
                    acc -= double(r.left[i - w]) * r.left[i - w];
                }
                e2[i] = std::max(0.0, acc / w);
            }
            QJsonArray clicks;
            std::vector<double> offsets, widths, preEchoes, peaks;
            for (double s : clickCentersFrames()) {
                const double exp = expectedOutputFrame(r, run.bufferFrames, s);
                if (exp < 0.4 * gOutRate || exp > n - 0.3 * gOutRate) {
                    continue;
                }
                const int64_t a = static_cast<int64_t>(exp - 0.15 * gOutRate);
                const int64_t b = static_cast<int64_t>(exp + 0.25 * gOutRate);
                int64_t pk = a;
                for (int64_t i = a; i < b; ++i) {
                    if (e2[i] > e2[pk]) {
                        pk = i;
                    }
                }
                // centroid of x^2 within +-10 ms of the energy peak
                double num = 0, den = 0, pkAbs = 0;
                for (int64_t i = pk - w * 10; i < pk + w * 10; ++i) {
                    const double v = double(r.left[i]) * r.left[i];
                    num += v * i;
                    den += v;
                    pkAbs = std::max(pkAbs, double(std::fabs(r.left[i])));
                }
                const double centroid = den > 0 ? num / den : pk;
                // the 1 ms boxcar delays e2 by w/2; centroid is unbiased
                int64_t lo = pk, hi = pk;
                while (lo > a && e2[lo] > e2[pk] / 100) {
                    --lo;
                }
                while (hi < b - 1 && e2[hi] > e2[pk] / 100) {
                    ++hi;
                }
                double pre = 0;
                for (int64_t i = pk - 40 * w; i < pk - 8 * w; ++i) {
                    pre = std::max(pre, e2[i]);
                }
                offsets.push_back(1000.0 * (centroid - exp) / gOutRate);
                widths.push_back(1000.0 * (hi - lo) / gOutRate);
                preEchoes.push_back(10 * std::log10(std::max(1e-20, pre) / e2[pk]));
                peaks.push_back(pkAbs / (kClickAmp * gain));
                QJsonObject c;
                c["expected_frame"] = exp;
                c["centroid_frame"] = centroid;
                clicks.append(c);
            }
            QJsonObject t;
            t["count"] = static_cast<int>(offsets.size());
            t["offset_ms_median"] = median(offsets);
            t["offset_ms_min"] = offsets.empty()
                    ? 0
                    : *std::min_element(offsets.begin(), offsets.end());
            t["offset_ms_max"] = offsets.empty()
                    ? 0
                    : *std::max_element(offsets.begin(), offsets.end());
            t["width_ms_median"] = median(widths);
            t["pre_echo_db_median"] = median(preEchoes);
            t["peak_ratio_median"] = median(peaks);
            m["clicks"] = t;
            if (!clicks.isEmpty()) {
                const int mid = static_cast<int>(clicks.size() / 2);
                const auto c = clicks[mid].toObject();
                plot["excerpt_click"] = excerpt(r.left,
                        static_cast<int64_t>(c["expected_frame"].toDouble()),
                        static_cast<int>(0.03 * gOutRate));
                plot["excerpt_click_centroid_offset"] =
                        c["centroid_frame"].toDouble() - c["expected_frame"].toDouble();
            }
        } else {
            // music: level and peak against the source's 0.95 peak
            const int64_t sa = static_cast<int64_t>(0.7 * gOutRate);
            const int64_t sb = n - gOutRate / 10;
            double sq = 0, pk = 0;
            int clipped = 0;
            for (int64_t i = sa; i < sb; ++i) {
                sq += double(r.left[i]) * r.left[i];
                pk = std::max(pk, double(std::fabs(r.left[i])));
                clipped += std::fabs(r.left[i]) >= 1.0f ? 1 : 0;
            }
            QJsonObject mu;
            mu["rms"] = std::sqrt(sq / (sb - sa));
            mu["peak"] = pk;
            mu["peak_db_re_source"] = dB(pk / 0.95);
            mu["clipped_samples"] = clipped;
            // Envelope modulation of the sustained chord: RMS in 5 ms windows
            // every 1 ms, strongest component 1..40 Hz relative to the mean.
            std::vector<double> envMs;
            const int ms = gOutRate / 1000;
            for (int64_t i = sa; i + 5 * ms <= sb; i += ms) {
                double e = 0;
                for (int j = 0; j < 5 * ms; ++j) {
                    e += double(r.left[i + j]) * r.left[i + j];
                }
                envMs.push_back(std::sqrt(e / (5 * ms)));
            }
            const double mean = std::accumulate(envMs.begin(), envMs.end(), 0.0) / envMs.size();
            double best = 0, bestHz = 0;
            for (double f = 1.0; f <= 40.0; f += 0.25) {
                double re = 0, im = 0;
                for (size_t i = 0; i < envMs.size(); ++i) {
                    const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / (envMs.size() - 1));
                    re += (envMs[i] - mean) * w * std::cos(2 * M_PI * f * i / 1000.0);
                    im -= (envMs[i] - mean) * w * std::sin(2 * M_PI * f * i / 1000.0);
                }
                const double mag = 2.0 * std::sqrt(re * re + im * im) / (0.5 * envMs.size());
                if (mag > best) {
                    best = mag;
                    bestHz = f;
                }
            }
            mu["env_mod_pct"] = 100.0 * best / std::max(1e-9, mean);
            mu["env_mod_hz"] = bestHz;
            mu["env_depth_db"] = dB(percentile(envMs, 0.99) /
                    std::max(1e-9, percentile(envMs, 0.01)));
            m[run.kind == "chord" ? "chord" : "music"] = mu;
        }

        appendJson("metrics.jsonl", m);
        appendJson("plots.jsonl", plot);
        if (m_writeRaw) {
            QFile f(QDir(m_outDir).filePath(run.name + ".f32"));
            if (f.open(QIODevice::WriteOnly)) {
                f.write(reinterpret_cast<const char*>(r.left.data()), r.left.size() * 4);
            }
            // play position in frames before each callback, 64 bit float
            QFile positions(QDir(m_outDir).filePath(run.name + ".pos.f64"));
            if (positions.open(QIODevice::WriteOnly)) {
                positions.write(reinterpret_cast<const char*>(r.cbPosFrames.data()),
                        r.cbPosFrames.size() * 8);
            }
        }
        EXPECT_TRUE(m["engine_active"].toBool())
                << run.name.toStdString() << " ran on " << r.scalerClassStart.toStdString()
                << " / " << r.scalerClassEnd.toStdString();
    }

    void appendJson(const QString& file, const QJsonObject& o) {
        QFile f(QDir(m_outDir).filePath(file));
        ASSERT_TRUE(f.open(QIODevice::Append | QIODevice::Text));
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.write("\n");
    }

    QString runName(const QString& kind,
            const EngineInfo& e,
            int bufferFrames,
            double tempo,
            const QString& extra = QString()) {
        return QStringLiteral("%1_%2_b%3_t%4%5")
                .arg(kind, e.name)
                .arg(bufferFrames)
                .arg(QString::number(tempo, 'f', 2), extra.isEmpty() ? QString() : "_" + extra);
    }

    QTemporaryDir m_tracksDir;
    QString m_outDir;
    QString m_filter;
    bool m_writeRaw = false;
    std::vector<EngineInfo> m_engines;
};

namespace {
const std::vector<int> kBuffers = {256, 1024, 4096}; // 5.8, 23, 93 ms
const std::vector<double> kTempos = {0.6, 0.85, 1.0, 1.4, 1.5};
} // namespace

TEST_F(ScalerQualityTest, Steady) {
    for (const auto& e : m_engines) {
        for (int b : kBuffers) {
            for (double t : kTempos) {
                for (Signal sig : {Signal::Sine, Signal::Clicks, Signal::Music}) {
                    if (sig == Signal::Music && b != 1024) {
                        continue;
                    }
                    Scenario run;
                    run.kind = "steady";
                    run.signal = sig;
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.durationSec = 3.0;
                    if (sig == Signal::Music) {
                        run.startSec = kMusicDrumsSec + 0.5;
                    }
                    run.name = runName(sig == Signal::Sine  ? "steady"
                                    : sig == Signal::Clicks ? "clicks"
                                                            : "music",
                            e,
                            b,
                            t);
                    runAndAnalyse(run);
                    if (sig == Signal::Music) {
                        // the sustained chord section
                        run.kind = "chord";
                        run.startSec = 0.5;
                        run.durationSec = std::min(3.0, 5.0 / t);
                        run.name = runName("chord", e, b, t);
                        runAndAnalyse(run);
                    }
                }
            }
            // deck gain turned down (hot track): EnginePregain's speed gain
            // may then boost above the knob setting
            if (b == 1024) {
                for (double t : {1.0, 1.5}) {
                    Scenario run;
                    run.kind = "steady";
                    run.signal = Signal::Music;
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.pregain = 0.8;
                    run.startSec = kMusicDrumsSec + 0.5;
                    run.name = runName("musicgain08", e, b, t);
                    runAndAnalyse(run);
                }
            }
            // reverse playback
            for (double t : {0.85, 1.0}) {
                for (Signal sig : {Signal::Sine, Signal::Clicks}) {
                    Scenario run;
                    run.kind = "steady";
                    run.signal = sig;
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.reverse = true;
                    run.startSec = 8.0;
                    run.durationSec = 3.0;
                    run.name = runName(sig == Signal::Sine ? "reverse" : "clicksrev", e, b, t);
                    runAndAnalyse(run);
                }
            }
        }
    }
}

TEST_F(ScalerQualityTest, Transitions) {
    for (const auto& e : m_engines) {
        for (int b : kBuffers) {
            for (double t : {0.85, 1.0}) {
                // start from stop, stop after 1.2 s
                {
                    Scenario run;
                    run.kind = "start_stop";
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.durationSec = 1.6;
                    const QString g = group(0);
                    run.events.push_back({1.2,
                            [g] {
                                ControlObject::set(ConfigKey(g, "play"), 0.0);
                            },
                            "stop",
                            0.3});
                    run.name = runName("startstop", e, b, t);
                    runAndAnalyse(run);
                }
                // seek while playing; the target is 0.37 periods off phase
                {
                    Scenario run;
                    run.kind = "seek";
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.durationSec = 2.2;
                    run.events.push_back({1.2,
                            [this] {
                                seekFrames(0,
                                        6.0 * kTrackRate +
                                                0.37 * kTrackRate / kSineHz);
                            },
                            "seek",
                            0.5});
                    run.name = runName("seek", e, b, t);
                    runAndAnalyse(run);
                }
                // direction change while playing
                {
                    Scenario run;
                    run.kind = "reverse_toggle";
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.startSec = 3.0;
                    run.durationSec = 2.6;
                    const QString g = group(0);
                    run.events.push_back({1.2,
                            [g] {
                                ControlObject::set(
                                        ConfigKey(g, "reverse"), 1.0);
                            },
                            "reverse_on",
                            0.5});
                    run.events.push_back({1.9,
                            [g] {
                                ControlObject::set(
                                        ConfigKey(g, "reverse"), 0.0);
                            },
                            "reverse_off",
                            0.5});
                    run.name = runName("revtoggle", e, b, t);
                    runAndAnalyse(run);
                }
            }
            // tempo steps while playing (keylock engines keep 440 Hz)
            {
                Scenario run;
                run.kind = "tempo_change";
                run.engine = e;
                run.bufferFrames = b;
                run.tempo = 1.0;
                run.durationSec = 3.4;
                run.events.push_back({1.2, [this] { setTempo(0, 0.85); }, "tempo", 0.6, 0.85});
                run.events.push_back({2.0, [this] { setTempo(0, 1.4); }, "tempo", 0.6, 1.4});
                run.events.push_back({2.8, [this] { setTempo(0, 1.0); }, "tempo", 0.5, 1.0});
                run.name = runName("tempochange", e, b, 1.0);
                runAndAnalyse(run);
            }
        }
    }
}

TEST_F(ScalerQualityTest, Loops) {
    // P = 100.227 frames. "half" loops end 180 degrees out of phase with the
    // loop start (worst case for any crossfade), "whole" loops are an exact
    // number of periods (the crossfade sees identical material).
    const double period = kTrackRate / kSineHz;
    struct LoopLen {
        const char* name;
        double sec;
    };
    const std::vector<LoopLen> loops = {
            {"long_half", (440 + 0.5) * period / kTrackRate}, // ~1.0 s
            {"beat_half", (110 + 0.5) * period / kTrackRate}, // ~0.25 s
            {"short_half", (27 + 0.5) * period / kTrackRate}, // ~62 ms
            {"beat_whole", 110 * period / kTrackRate},
            {"beat_third", (110 + 0.33) * period / kTrackRate},
    };
    for (const auto& e : m_engines) {
        for (int b : kBuffers) {
            for (double t : {0.85, 1.0, 1.4}) {
                for (const auto& l : loops) {
                    Scenario run;
                    run.kind = "loop";
                    run.engine = e;
                    run.bufferFrames = b;
                    run.tempo = t;
                    run.startSec = 2.0;
                    run.loopLenSec = l.sec;
                    run.durationSec = std::max(3.0, 4.5 * l.sec / t);
                    run.name = runName("loop", e, b, t, l.name);
                    runAndAnalyse(run);
                }
            }
        }
    }
}

// Changes close to the end of a loop, and jumps that are not loops. Compare the
// raw recordings of two builds: positions and levels must not differ.
TEST_F(ScalerQualityTest, LoopChanges) {
    const QString g = group(0);
    const double period = 1 / kSineHz;
    const double loopSec = 110.5 * period; // ends with the opposite phase
    const auto frames = [](double sec) {
        return mixxx::audio::FramePos(sec * kTrackRate);
    };
    const auto set = [g](const char* name, double value) {
        return [g, name, value] {
            ControlObject::set(ConfigKey(g, name), value);
        };
    };
    const auto setLoop = [this, frames](double startSec, double lengthSec) {
        return [this, frames, startSec, lengthSec] {
            buffer(0)->setLoop(frames(startSec), frames(startSec + lengthSec), true);
        };
    };

    TrackPointer pTrack = m_pMixerDeck1->getLoadedTrack();
    ASSERT_TRUE(pTrack);
    // from 3 s to 7 s, with opposite phase
    pTrack->createAndAddCue(mixxx::CueType::Jump,
            0,
            frames(7.0 + 0.5 * period),
            frames(3.0));

    for (const auto& e : m_engines) {
        for (int b : {256, 1024}) {
            const auto add = [&](const QString& name,
                                     double startSec,
                                     double loop,
                                     std::vector<Event> events,
                                     double tempo = 1.0) {
                Scenario run;
                run.kind = "loop_change";
                run.engine = e;
                run.bufferFrames = b;
                run.tempo = tempo;
                run.startSec = startSec;
                run.loopLenSec = loop;
                run.durationSec = 2.5;
                run.events = std::move(events);
                run.name = runName("change", e, b, tempo, name);
                runAndAnalyse(run);
                for (const char* control : {"slip_enabled",
                             "repeat",
                             "scratch2_enable",
                             "scratch2",
                             "pitch",
                             "reverse"}) {
                    ControlObject::set(ConfigKey(g, control), 0.0);
                }
            };
            for (const double distance : {0.005, 0.03, 0.06}) {
                const double at = 5 * loopSec - distance;
                const QString suffix = QString::number(1000 * distance) + "ms";
                add("disable_" + suffix,
                        2.0,
                        loopSec,
                        {{at, set("loop_enabled", 0.0), "disable"}});
                add("shorten_" + suffix,
                        2.0,
                        loopSec,
                        {{at, setLoop(2.0, 60.5 * period), "shorten"}});
                add("lengthen_" + suffix,
                        2.0,
                        loopSec,
                        {{at, setLoop(2.0, 160.5 * period), "lengthen"}});
                add("move_" + suffix,
                        2.0,
                        loopSec,
                        {{at, setLoop(2.0 + 30.3 * period, loopSec), "move"}});
                add("enable_" + suffix,
                        1.5,
                        0.0,
                        {{0.5 + loopSec - distance, setLoop(2.0, loopSec), "enable"}});
                add("reverse_" + suffix,
                        2.0,
                        loopSec,
                        {{at, set("reverse", 1.0), "reverse"},
                                {at + 0.35, set("reverse", 0.0), "forward"}});
                add("seek_" + suffix,
                        2.0,
                        loopSec,
                        {{at, [this] { seekFrames(0, 2.1 * kTrackRate); }, "seek"}});
                add("tempo_" + suffix,
                        2.0,
                        loopSec,
                        {{at, [this] { setTempo(0, 0.92); }, "tempo", 0.4, 0.92},
                                {at + 0.8, [this] { setTempo(0, 1.0); }, "tempo", 0.4, 1.0}});
                add("pitch_" + suffix,
                        2.0,
                        loopSec,
                        {{at, set("pitch", 2.0), "pitch"},
                                {at + 0.8, set("pitch", 0.0), "pitch"}});
                add("scratch_" + suffix,
                        2.0,
                        loopSec,
                        {{at, set("scratch2", 1.0), "scratch"},
                                {at, set("scratch2_enable", 1.0), "scratch"},
                                {at + 0.05, set("scratch2", -1.0), "scratch"},
                                {at + 0.12, set("scratch2", 1.0), "scratch"},
                                {at + 0.2, set("scratch2", -0.5), "scratch"},
                                {at + 0.3, set("scratch2_enable", 0.0), "scratch"}});
            }
            add("slip",
                    2.0,
                    0.0,
                    {{0.1, set("slip_enabled", 1.0), "slip"},
                            {0.2, setLoop(2.1, loopSec), "loop"},
                            {1.3, set("loop_enabled", 0.0), "disable"},
                            {1.4, set("slip_enabled", 0.0), "slip_off"}});
            add("saved_jump",
                    2.5,
                    0.0,
                    {{0.0, set("hotcue_1_activate", 1.0), "arm"},
                            {0.1, set("hotcue_1_activate", 0.0), "arm"}});
            add("repeat", 11.0, 0.0, {{0.0, set("repeat", 1.0), "repeat"}});
            add("track_start", 0.0, loopSec, {});
            add("track_end", kTrackSeconds - loopSec, loopSec, {});
        }
    }
}

#ifdef __BUNGEE__
namespace {

/// Reads from a track in memory
class TrackReadAhead final : public ReadAheadManager {
  public:
    explicit TrackReadAhead(TrackPointer pTrack) {
        const auto pSource = SoundSourceProxy(pTrack).openAudioSource();
        VERIFY_OR_DEBUG_ASSERT(pSource) {
            return;
        }
        m_channelCount = pSource->getSignalInfo().getChannelCount();
        const SINT samples = pSource->frameLength() * m_channelCount;
        m_samples = mixxx::SampleBuffer(samples);
        pSource->readSampleFrames(mixxx::WritableSampleFrames(
                pSource->frameIndexRange(),
                mixxx::SampleBuffer::WritableSlice(m_samples)));
    }

    CachingReader::ReadResult readTrackFrames(SINT startFrame,
            SINT numFrames,
            bool reverse,
            CSAMPLE* pOutput,
            mixxx::audio::ChannelCount channelCount) override {
        const SINT first = startFrame * m_channelCount;
        const SINT samples = numFrames * m_channelCount;
        if (reverse || channelCount != m_channelCount || first < 0 ||
                first + samples > m_samples.size()) {
            return CachingReader::ReadResult::UNAVAILABLE;
        }
        SampleUtil::copy(pOutput, m_samples.data(first), samples);
        return CachingReader::ReadResult::AVAILABLE;
    }

    mixxx::audio::ChannelCount m_channelCount;

  private:
    mixxx::SampleBuffer m_samples;
};

} // namespace

// Where Bungee jumps back in the loops of TrackLoops, and how long it takes to
// find that out. Writes jump_search.jsonl, with the offset in frames before the
// loop end and the processing time of every step in microseconds.
TEST_F(ScalerQualityTest, LoopJumpSearch) {
    QFile list(qEnvironmentVariable("MIXXX_SCALER_QUALITY_LOOPS"));
    if (!list.open(QIODevice::ReadOnly | QIODevice::Text)) {
        GTEST_SKIP() << "Set MIXXX_SCALER_QUALITY_LOOPS to search in other tracks";
    }
    while (!list.atEnd()) {
        const QStringList fields =
                QString::fromUtf8(list.readLine()).simplified().split(' ');
        if (fields.size() != 6) {
            continue;
        }
        TrackReadAhead readAhead(Track::newTemporary(fields[1]));
        LoopJumpSearch search;
        std::vector<CSAMPLE> buffer(4096 * readAhead.m_channelCount);
        const SINT start = fields[2].toInt();
        search.setLoop(start,
                start + fields[3].toInt(),
                std::numeric_limits<SINT>::max(),
                2205);
        QJsonArray micros;
        while (!search.offsetFrames() && micros.size() < 100) {
            const auto begin = std::chrono::steady_clock::now();
            search.searchStep(&readAhead, buffer.data(), 4096, readAhead.m_channelCount);
            micros.append(std::chrono::duration<double, std::micro>(
                    std::chrono::steady_clock::now() - begin)
                            .count());
        }
        ASSERT_TRUE(search.offsetFrames()) << fields[0].toStdString();
        appendJson("jump_search.jsonl",
                QJsonObject{{"name", fields[0]},
                        {"offset", static_cast<int>(*search.offsetFrames())},
                        {"step_us", micros}});
    }
}
#endif

// Loops in other tracks, for listening and for comparisons with
// tools/scaler_quality/loop_jump_reference.cpp. Writes stereo .f32 files that
// begin at the loop start, and timing.jsonl with the processing time of every
// callback in microseconds.
TEST_F(ScalerQualityTest, TrackLoops) {
    QFile list(qEnvironmentVariable("MIXXX_SCALER_QUALITY_LOOPS"));
    if (!list.open(QIODevice::ReadOnly | QIODevice::Text)) {
        GTEST_SKIP() << "Set MIXXX_SCALER_QUALITY_LOOPS to run loops in other tracks";
    }
    while (!list.atEnd()) {
        const QStringList fields =
                QString::fromUtf8(list.readLine()).simplified().split(' ');
        if (fields.size() != 6) {
            continue;
        }
        ASSERT_TRUE(loadTrack(m_pMixerDeck1.get(), Track::newTemporary(fields[1])));
        warmCache(0);
        for (const auto& e : m_engines) {
            Scenario run;
            run.kind = "track";
            run.engine = e;
            run.bufferFrames = 1024;
            run.startSec = fields[2].toDouble() / kTrackRate;
            run.loopLenSec = fields[3].toDouble() / kTrackRate;
            run.tempo = fields[4].toDouble();
            run.durationSec = fields[5].toDouble();
            run.name = fields[0] + "_" + e.name;
            EXPECT_TRUE(prepare(run)) << run.name.toStdString();
            const Recording r = record(run);
            QFile f(QDir(m_outDir).filePath(run.name + ".f32"));
            ASSERT_TRUE(f.open(QIODevice::WriteOnly));
            for (size_t i = 0; i < r.left.size(); ++i) {
                const float frame[2] = {r.left[i], r.right[i]};
                f.write(reinterpret_cast<const char*>(frame), sizeof(frame));
            }
            QJsonArray micros;
            for (double nanos : r.cbNanos) {
                micros.append(std::round(nanos / 100) / 10);
            }
            appendJson("timing.jsonl",
                    QJsonObject{{"name", run.name}, {"callback_us", micros}});
        }
    }
}

// Processing time only: long steady runs, nothing else running.
TEST_F(ScalerQualityTest, Timing) {
    for (const auto& e : m_engines) {
        for (int b : {256, 1024}) {
            for (double t : {0.85, 1.0, 1.5}) {
                Scenario run;
                run.kind = "timing";
                run.engine = e;
                run.bufferFrames = b;
                run.tempo = t;
                run.startSec = 0.5;
                run.durationSec = 7.0;
                run.name = runName("timing", e, b, t);
                runAndAnalyse(run);
            }
        }
    }
}
