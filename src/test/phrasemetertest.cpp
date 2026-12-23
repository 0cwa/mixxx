#include <gtest/gtest.h>

#include <limits>

#include "analyzer/phrasemeter.h"

namespace {
using mixxx::PhraseMeter;
using mixxx::PhraseModel;

struct Pattern {
    Pattern(int pulses, int phase) {
        for (int i = 0; i < 99; ++i) {
            const int tick = i * 5 + i / 20;
            grid.push_back(tick / 10.0);
            frames[tick][2] = 4;
            if (i % pulses == phase) {
                frames[tick][3] = 4;
            }
        }
    }
    std::vector<double> grid;
    std::vector<PhraseModel::Output> frames{505};
};

TEST(PhraseMeterTest, CountsFromAPickupOnANonuniformGridWithoutChangingIt) {
    for (int pulses : {3, 4}) {
        for (int phase = 0; phase < pulses; ++phase) {
            const Pattern p(pulses, phase);
            const auto before = p.grid;
            EXPECT_EQ(PhraseMeter::estimate(p.frames, p.grid), (PhraseMeter{pulses, phase}));
            EXPECT_EQ(p.grid, before);
        }
    }
}

TEST(PhraseMeterTest, AbstainsOnWeakEvidenceOddMeterAndChangingPhase) {
    const Pattern seven(7, 0);
    EXPECT_FALSE(PhraseMeter::estimate(seven.frames, seven.grid));
    Pattern p(4, 1);
    const Pattern shifted(4, 2);
    std::copy(shifted.frames.begin() + 250, shifted.frames.end(), p.frames.begin() + 250);
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    p = Pattern(4, 1);
    std::copy(shifted.frames.end() - 90, shifted.frames.end(), p.frames.end() - 90);
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    for (auto& frame : p.frames) {
        frame.fill(0);
    }
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    p = Pattern(3, 0);
    for (auto& frame : p.frames) {
        frame[2] = 0;
    }
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
}

TEST(PhraseMeterTest, RejectsShortMissingOrBrokenGridAndCorruptScores) {
    Pattern p(4, 0);
    EXPECT_FALSE(PhraseMeter::estimate({}, p.grid));
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, {}));
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, std::span(p.grid).first(31)));
    p.grid.push_back(50.5);
    p.grid.push_back(51.0);
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    p.grid.resize(99);
    p.grid[1] = p.grid[0];
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    p.grid[1] = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    p.grid[1] = 0.5;
    p.frames[5][3] = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
}
} // namespace
