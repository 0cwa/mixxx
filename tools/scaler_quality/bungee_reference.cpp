// Reference Bungee run outside Mixxx, for checking the Mixxx scaler wrapper.
//
// Stretches a 32-bit float stereo WAV (as written by ScalerQualityTest) with
// Bungee's documented granular loop: one preroll, specify/analyse/synthesise/
// next per grain, real input audio on both sides of the start position (no
// muting). Writes the left channel of the output from the start position on as
// raw float32 and prints its peak.
//
// Build: c++ -O2 -std=c++20 -I<bungee-prefix>/include bungee_reference.cpp \
//            <bungee-prefix>/lib/libbungee.a -o bungee_reference
// Usage: bungee_reference <in.wav> <out.f32> <start-seconds> <speed> <seconds> [mixxx.f32]
// With mixxx.f32 (the harness's recording of the same run) it also prints the
// best alignment lag and the difference between the two after alignment.

#include <bungee/Bungee.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 6 && argc != 7) {
        std::fprintf(stderr, "usage: %s in.wav out.f32 start-sec speed seconds\n", argv[0]);
        return 2;
    }
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) {
        return 1;
    }
    std::fseek(f, 0, SEEK_END);
    const long bytes = std::ftell(f) - 44;
    std::fseek(f, 44, SEEK_SET);
    std::vector<float> interleaved(bytes / 4);
    if (std::fread(interleaved.data(), 4, interleaved.size(), f) != interleaved.size()) {
        return 1;
    }
    std::fclose(f);
    const int sr = 44100;
    const int frames = static_cast<int>(interleaved.size() / 2);
    std::vector<float> planar(2 * frames);
    for (int i = 0; i < frames; ++i) {
        planar[i] = interleaved[2 * i];
        planar[frames + i] = interleaved[2 * i + 1];
    }
    const double start = std::atof(argv[3]) * sr;
    const double speed = std::atof(argv[4]);
    const int wanted = static_cast<int>(std::atof(argv[5]) * sr);

    Bungee::Stretcher<Bungee::Basic> stretcher({sr, sr}, 2, 0);
    Bungee::Request request{};
    request.position = start;
    request.speed = speed;
    request.pitch = 1.0;
    request.reset = true;
    request.resampleMode = resampleMode_autoOut;
    stretcher.preroll(request);

    std::vector<float> out;
    while (static_cast<int>(out.size()) < wanted) {
        const Bungee::InputChunk chunk = stretcher.specifyGrain(request);
        const int begin = std::clamp(chunk.begin, 0, frames);
        const int end = std::clamp(chunk.end, 0, frames);
        const int muteHead = begin - chunk.begin;
        const int muteTail = chunk.end - end;
        std::vector<float> grain(2 * (chunk.end - chunk.begin), 0.0f);
        const int len = chunk.end - chunk.begin;
        for (int c = 0; c < 2; ++c) {
            for (int i = begin; i < end; ++i) {
                grain[c * len + (i - chunk.begin)] = planar[c * frames + i];
            }
        }
        stretcher.analyseGrain(grain.data(), len, muteHead, muteTail);
        Bungee::OutputChunk output{};
        stretcher.synthesiseGrain(output);
        stretcher.next(request);
        request.reset = false;
        if (!output.request[0] || output.request[0]->position < start - 1e-8) {
            continue; // preroll output
        }
        for (int i = 0; i < output.frameCount; ++i) {
            out.push_back(output.data[i]);
        }
    }
    out.resize(wanted);
    float peak = 0;
    for (float v : out) {
        peak = std::max(peak, std::fabs(v));
    }
    FILE* o = std::fopen(argv[2], "wb");
    std::fwrite(out.data(), 4, out.size(), o);
    std::fclose(o);
    std::printf("reference peak %.4f frames %zu\n", peak, out.size());
    if (argc == 7) {
        FILE* m = std::fopen(argv[6], "rb");
        if (!m) {
            return 1;
        }
        std::vector<float> mixxx(wanted * 2);
        mixxx.resize(std::fread(mixxx.data(), 4, mixxx.size(), m));
        std::fclose(m);
        // align on 0.3..1.3 s of the reference, lags -4096..4096
        const int a = sr * 3 / 10, n = sr;
        int bestLag = 0;
        double best = -1e30;
        for (int lag = -4096; lag <= 4096; ++lag) {
            double acc = 0;
            for (int i = a; i < a + n; ++i) {
                const int j = i + lag;
                if (j >= 0 && j < static_cast<int>(mixxx.size())) {
                    acc += double(out[i]) * mixxx[j];
                }
            }
            if (acc > best) {
                best = acc;
                bestLag = lag;
            }
        }
        double e = 0, d = 0, mpeak = 0;
        for (int i = a; i < static_cast<int>(out.size()) - 4096; ++i) {
            const int j = i + bestLag;
            if (j < 0 || j >= static_cast<int>(mixxx.size())) {
                continue;
            }
            e += double(out[i]) * out[i];
            d += (double(out[i]) - mixxx[j]) * (double(out[i]) - mixxx[j]);
            mpeak = std::max(mpeak, double(std::fabs(mixxx[j])));
        }
        std::printf("mixxx peak %.4f lag %d frames, difference %.1f dB re reference\n",
                mpeak,
                bestLag,
                10 * std::log10(d / e));
    }
    return 0;
}
