#include <gtest/gtest.h>

#include "analyzer/phrasemeter.h"
#include "util/fpclassify.h"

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

TEST(PhraseMeterTest, EdgesResolveAmbiguityButCannotCreateMeter) {
    Pattern p(4, 2);
    for (int i = 0; i < 99; i += 4) {
        p.frames[i * 5 + i / 20][3] = 4;
    }
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    for (int i = 8; i < 99; i += 16) {
        auto& frame = p.frames[i * 5 + i / 20];
        frame[0] = frame[1] = 6;
    }
    std::vector<double> anchors;
    EXPECT_EQ(PhraseMeter::estimate(p.frames, p.grid, &anchors), (PhraseMeter{4, 0}));
    ASSERT_EQ(anchors.size(), 25);
    EXPECT_EQ(anchors[12], p.grid[48]);
    for (auto& frame : p.frames) {
        frame[3] = 0;
    }
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid, &anchors));
    EXPECT_TRUE(anchors.empty());
}

TEST(PhraseMeterTest, AWeakPhaseNeedsMoreThanEvenWeakerAlternatives) {
    Pattern p(4, 2);
    for (auto& frame : p.frames) {
        frame[3] = -4;
    }
    for (int i = 2; i < 99; i += 4) {
        p.frames[i * 5 + i / 20][3] = 0.15f;
    }
    std::vector<double> anchors;
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid, &anchors));
    EXPECT_TRUE(anchors.empty());

    for (int i : {18, 82}) {
        auto& frame = p.frames[i * 5 + i / 20];
        frame[0] = frame[1] = 6;
    }
    EXPECT_EQ(PhraseMeter::estimate(p.frames, p.grid), (PhraseMeter{4, 2}));
}

TEST(PhraseMeterTest, RequiresIndependentSectionEdgesToIgnoreAShortWeakFill) {
    Pattern p(4, 0);
    for (int i = 32; i < 48; ++i) {
        p.frames[i * 5 + i / 20][3] = i % 4 == 2 ? 0.7f : 0.0f;
    }
    const auto markEdge = [&p](int i) {
        auto& frame = p.frames[i * 5 + i / 20];
        frame[0] = frame[1] = 6;
    };
    markEdge(16);
    markEdge(20);
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    markEdge(80);
    std::vector<double> anchors;
    EXPECT_EQ(PhraseMeter::estimate(p.frames, p.grid, &anchors), (PhraseMeter{4, 0}));
    ASSERT_EQ(anchors.size(), 25);
    EXPECT_EQ(anchors[10], p.grid[40]);
    markEdge(30);
    markEdge(70);
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
}

TEST(PhraseMeterTest, RejectsStrongOrSustainedDisplacementDespiteSectionEdges) {
    for (const int length : {16, 32}) {
        Pattern p(4, 0);
        for (int i : {16, 80}) {
            auto& frame = p.frames[i * 5 + i / 20];
            frame[0] = frame[1] = 6;
        }
        for (int i = 32; i < 32 + length; ++i) {
            const float strength = length == 16 ? 4.0f : 0.7f;
            p.frames[i * 5 + i / 20][3] = i % 4 == 2 ? strength : 0.0f;
        }
        EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid)) << length;
    }
}

TEST(PhraseMeterTest, TracksSustainedDisplacementWithoutOfferingAGlobalChange) {
    Pattern p(4, 0);
    const Pattern shifted(4, 2);
    std::copy(shifted.frames.begin() + 240, shifted.frames.end(), p.frames.begin() + 240);
    std::vector<double> anchors;
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid, &anchors));
    std::vector<double> expected;
    for (int i = 0; i < 99; ++i) {
        if (i % 4 == (i < 48 ? 0 : 2)) {
            expected.push_back(p.grid[i]);
        }
    }
    EXPECT_EQ(anchors, expected);
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, {}, &anchors));
    EXPECT_TRUE(anchors.empty());
}

TEST(PhraseMeterTest, RecoversALatePhaseShiftEvenWhenBothHalvesFavorTheEarlierPhase) {
    Pattern p(4, 1);
    const Pattern shifted(4, 2);
    std::copy(shifted.frames.begin() + 400, shifted.frames.end(), p.frames.begin() + 400);
    std::vector<double> anchors;
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid, &anchors));
    ASSERT_EQ(anchors.size(), 25);
    EXPECT_EQ(anchors[19], p.grid[77]);
    EXPECT_EQ(anchors[20], p.grid[82]);
    EXPECT_EQ(anchors.back(), p.grid[98]);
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
    p.grid[1] = util_double_nan();
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
    p.grid[1] = 0.5;
    p.frames[5][3] = util_float_infinity();
    EXPECT_FALSE(PhraseMeter::estimate(p.frames, p.grid));
}
} // namespace
