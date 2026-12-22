// Loops a WAV file with Bungee outside of Mixxx, to compare ways to join the
// end of a loop with its start and to check the Mixxx integration.
//
// Usage: loop_jump_reference <in.wav> <out.f32> <loop start, seconds>
//     <loop length, frames> <tempo> <seconds> <fade|position|splice> [cold]
//     [frames]
//
// The input must be a 32 bit float stereo WAV file at 44.1 kHz. The output is
// raw 32 bit float stereo.
//
//   fade      crossfade the last 256 frames before Bungee, like
//             ReadAheadManager::getNextSamples()
//   position  give Bungee the real position, which jumps back at the loop end.
//             This needs no change to Bungee.
//   splice    let Bungee join both sides with Stretcher::spliceGrain(), from
//             bungee-splice-grain.patch
//
// With cold, there is silence before the loop start until the first jump. This
// is what a deck does that starts to play there.
//
// The last argument is only for splice. It moves the jump to that many frames
// before the loop end, as src/engine/bufferscalers/loopjumpsearch.h does.
//
// Build it with the headers and library from build_bungee.sh.

#include <bungee/Bungee.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr int kRate = 44100;
constexpr int kFadeFrames = 256;

std::vector<float> readWav(const char* path) {
    std::vector<char> bytes;
    if (FILE* f = std::fopen(path, "rb")) {
        char block[65536];
        while (const size_t n = std::fread(block, 1, sizeof(block), f)) {
            bytes.insert(bytes.end(), block, block + n);
        }
        std::fclose(f);
    }
    for (size_t i = 12; i + 8 < bytes.size(); ++i) {
        if (!std::memcmp(&bytes[i], "data", 4)) {
            std::vector<float> samples((bytes.size() - i - 8) / 4);
            std::memcpy(samples.data(), &bytes[i + 8], samples.size() * 4);
            return samples;
        }
    }
    std::fprintf(stderr, "cannot read %s\n", path);
    std::exit(1);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 8 || argc > 10) {
        std::fprintf(stderr, "see the comment in the source for the usage\n");
        return 1;
    }
    const std::vector<float> in = readWav(argv[1]);
    const long start = std::lround(std::atof(argv[3]) * kRate);
    const long length = std::atol(argv[4]);
    const double tempo = std::atof(argv[5]);
    const size_t want = static_cast<size_t>(std::atof(argv[6]) * kRate) * 2;
    const std::string mode = argv[7];
    const bool cold = argc > 8 && !std::strcmp(argv[8], "cold");
    const long lead = argc > (cold ? 9 : 8) ? std::atol(argv[argc - 1]) : 0;

    const auto sample = [&](long frame, int channel) {
        const long i = 2 * (start + frame) + channel;
        return i < 0 || i >= static_cast<long>(in.size()) ? 0.f : in[i];
    };
    const auto fadedSample = [&](long frame, int channel) {
        if (frame < 0) {
            return sample(frame, channel);
        }
        frame %= length;
        const float gain = std::max(0.f, 1.f - (length - frame - 1.f) / kFadeFrames);
        return sample(frame, channel) * (1 - gain) + sample(frame - length, channel) * gain;
    };

    Bungee::Stretcher<Bungee::Basic> stretcher({kRate, kRate}, 2);
    Bungee::Request request{};
    request.position = 0;
    request.speed = tempo;
    request.pitch = 1;
    request.reset = true;
    request.resampleMode = resampleMode_autoOut;
    for (int i = 0; i < 3; ++i) {
        stretcher.preroll(request);
    }

    std::vector<float> out;
    std::vector<float> data;
    long previousPass = 0;
    while (out.size() < want) {
        const long pass = std::max(0L,
                static_cast<long>(
                        std::floor((request.position + lead) / length)));
        Bungee::Request grain = request;
        if (mode == "position") {
            grain.position -= static_cast<double>(pass) * length;
        }
        const Bungee::InputChunk chunk = stretcher.specifyGrain(grain);
        const long frames = chunk.end - chunk.begin;
        // Audio of the given repetition of the loop, also beyond its ends
        const auto fill = [&](long repetition) {
            data.resize(frames * 2);
            for (int channel = 0; channel < 2; ++channel) {
                for (long i = 0; i < frames; ++i) {
                    data[channel * frames + i] = cold && repetition == 0 && chunk.begin + i < 0
                            ? 0.f
                            : mode == "fade"
                            ? fadedSample(chunk.begin + i, channel)
                            : sample(chunk.begin + i -
                                              (mode == "splice" ? repetition * length : 0),
                                      channel);
                }
            }
        };
        fill(previousPass);
        stretcher.analyseGrain(data.data(), frames);
        if (mode == "splice" && pass != previousPass) {
            fill(pass);
            stretcher.spliceGrain(data.data(), frames);
        }
        previousPass = pass;
        Bungee::OutputChunk output{};
        stretcher.synthesiseGrain(output);
        stretcher.next(request);
        if (output.request[0] && !std::isnan(output.request[0]->position) &&
                (!out.empty() || output.request[0]->position >= -1e-6)) {
            for (int i = 0; i < output.frameCount; ++i) {
                out.push_back(output.data[i]);
                out.push_back(output.data[i + output.channelStride]);
            }
        }
    }
    FILE* f = std::fopen(argv[2], "wb");
    if (!f || std::fwrite(out.data(), 4, want, f) != want) {
        std::fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    std::fclose(f);
    return 0;
}
