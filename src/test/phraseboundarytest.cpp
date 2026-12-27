#include <gtest/gtest.h>

#include "analyzer/phraseboundary.h"
#include "util/fpclassify.h"

namespace {
using mixxx::PhraseBoundary;
using mixxx::PhraseModel;

TEST(PhraseBoundaryTest, RequiresBothEdgeScalesAndKeepsTheStrongerNeighbor) {
    std::vector<PhraseModel::Output> frames(300);
    frames[5][0] = frames[5][1] = 7;
    frames[75][0] = frames[75][1] = 3;
    frames[80][0] = frames[80][1] = 6;
    frames[115][0] = frames[115][1] = 5;
    frames[180][0] = 10;
    frames[240][1] = 10;
    frames[292][0] = frames[292][1] = 8;
    const auto edges = PhraseBoundary::decode(frames, 0.8f);
    ASSERT_EQ(edges.size(), 2);
    EXPECT_EQ(edges[0].step, 80);
    EXPECT_EQ(edges[1].step, 115);
    EXPECT_GT(edges[0].confidence, edges[1].confidence);
    EXPECT_FALSE(edges[0].role);
}

TEST(PhraseBoundaryTest, UsesPlateauCenterAndAbstainsForAmbiguousOrShortRoles) {
    std::vector<PhraseModel::Output> frames(200);
    for (int i : {50, 51, 52, 110, 185}) {
        frames[i][0] = frames[i][1] = 5;
    }
    // With five competing logits at zero, these give about 62% and 57%.
    for (int i = 51; i < 110; ++i) {
        frames[i][6] = 2.1f;
    }
    for (int i = 110; i < 185; ++i) {
        frames[i][5] = 1.9f;
    }
    for (int i = 185; i < 200; ++i) {
        frames[i][8] = 6;
    }
    const auto edges = PhraseBoundary::decode(frames, 0.8f);
    ASSERT_EQ(edges.size(), 3);
    EXPECT_EQ(edges[0].step, 51);
    EXPECT_EQ(edges[0].role, PhraseBoundary::Role::Drop);
    EXPECT_FALSE(edges[1].role);
    EXPECT_FALSE(edges[2].role);
}

TEST(PhraseBoundaryTest, ClassifiesTheFullSpanAndCoalescesOnlyWeakRepeatedRoles) {
    std::vector<PhraseModel::Output> frames(480);
    for (int i = 50; i < 480; ++i) {
        // A brief opening buildup should not label the full groove.
        frames[i][i < 110 ? 5 : 9] = 8;
    }
    for (int step : {50, 250, 350}) {
        frames[step][0] = frames[step][1] = 8;
    }
    frames[250][1] = 1.2f;
    const auto edges = PhraseBoundary::decode(frames, 0.85f);
    ASSERT_EQ(edges.size(), 2);
    EXPECT_EQ(edges[0].step, 50);
    EXPECT_EQ(edges[1].step, 350);
    EXPECT_EQ(edges[0].role, PhraseBoundary::Role::Groove);
    EXPECT_EQ(edges[1].role, PhraseBoundary::Role::Groove);

    for (auto& frame : frames) {
        frame[9] = 0;
    }
    EXPECT_EQ(PhraseBoundary::decode(frames, 0.85f).size(), 3);
}

TEST(PhraseBoundaryTest, KeepsIntroAndOutroAtTheEdgesOfTheArrangement) {
    std::vector<PhraseModel::Output> frames(300);
    for (int step : {40, 100, 160, 220}) {
        frames[step][0] = frames[step][1] = 8;
    }
    for (int i = 40; i < 300; ++i) {
        const bool intro = i < 100 || (i >= 160 && i < 220);
        frames[i][intro ? 4 : 8] = 6;
    }
    const auto edges = PhraseBoundary::decode(frames, 0.85f);
    ASSERT_EQ(edges.size(), 4);
    EXPECT_EQ(edges.front().role, PhraseBoundary::Role::Intro);
    EXPECT_FALSE(edges[1].role);
    EXPECT_FALSE(edges[2].role);
    EXPECT_EQ(edges.back().role, PhraseBoundary::Role::Outro);
}

TEST(PhraseBoundaryTest, SnapsOnlyNearbyEdgesAndPreservesModelIdentity) {
    std::vector<PhraseModel::Output> frames(160);
    frames[50][0] = frames[50][1] = frames[110][0] = frames[110][1] = 8;
    std::vector<double> downbeats{1.1, 3.1, 5.103, 7.1, 9.1, 11.13};
    const auto edges = PhraseBoundary::decode(frames, 0.85f, downbeats);
    ASSERT_EQ(edges.size(), 2);
    EXPECT_EQ(edges[0].step, 50);
    EXPECT_DOUBLE_EQ(edges[0].seconds, downbeats[2]);
    EXPECT_DOUBLE_EQ(edges[1].seconds, 11.0);

    downbeats.back() = util_double_nan();
    for (const auto& grid : {downbeats, std::vector<double>{}, std::vector<double>{5.103, 3.1}}) {
        const auto unsnapped = PhraseBoundary::decode(frames, 0.85f, grid);
        ASSERT_EQ(unsnapped.size(), 2);
        EXPECT_DOUBLE_EQ(unsnapped[0].seconds, 5.0);
    }
}

struct Groove {
    explicit Groove(int bars)
            : frames(bars * 20),
              levels(frames.size()) {
        for (auto& f : frames) {
            f[9] = 8;
        }
        for (int i = 0; i < bars; ++i) {
            downbeats.push_back(2.0 * i);
        }
    }

    std::vector<PhraseBoundary> decode() const {
        return PhraseBoundary::decode(frames, 0.85f, downbeats, levels);
    }

    std::vector<PhraseModel::Output> frames;
    std::vector<mixxx::PhraseFeatures::Levels> levels;
    std::vector<double> downbeats;
};

TEST(PhraseBoundaryTest, SubdividesOnSustainedBarChangesAndSkipsThePickup) {
    Groove groove(50);
    for (int i = 18 * 20; i < 34 * 20; ++i) {
        groove.levels[i].subBass = -1.5f;
    }
    const auto edges = groove.decode();
    ASSERT_EQ(edges.size(), 2);
    EXPECT_EQ(edges[0].seconds, 36.0);
    EXPECT_EQ(edges[1].seconds, 68.0);
    EXPECT_EQ(edges[1].role, PhraseBoundary::Role::Groove);
    EXPECT_TRUE(PhraseBoundary::decode(groove.frames, 0.85f, groove.downbeats).empty());
}

TEST(PhraseBoundaryTest, PrefersLongerPhrasesOnExtendedRuns) {
    Groove groove(96);
    for (int i = 32 * 20; i < 64 * 20; ++i) {
        groove.levels[i].full = -1.0f;
    }
    const auto edges = groove.decode();
    ASSERT_EQ(edges.size(), 2);
    EXPECT_EQ(edges[0].step, 32 * 20);
    EXPECT_EQ(edges[1].step, 64 * 20);
}

TEST(PhraseBoundaryTest, SplitsAnUnlabelledGrooveOnSpectralAndSoftEdgeEvidence) {
    Groove groove(32);
    for (auto& frame : groove.frames) {
        frame[9] = 0;
        frame[0] = -6;
    }
    constexpr int kMiddle = 16 * 20;
    groove.levels[kMiddle].contrast = 0.15f;
    EXPECT_TRUE(groove.decode().empty());
    groove.frames[kMiddle][0] = 1;
    const auto edges = groove.decode();
    ASSERT_EQ(edges.size(), 1);
    EXPECT_EQ(edges.front().seconds, 32.0);
    EXPECT_FALSE(edges.front().role);
    groove.levels[kMiddle].contrast = 0;
    EXPECT_TRUE(groove.decode().empty());
}

TEST(PhraseBoundaryTest, KeepsALateChangeWithoutInventingIntermediateCuts) {
    Groove groove(80);
    for (int i = 64 * 20; i < 80 * 20; ++i) {
        groove.levels[i].full = -1;
    }
    const auto edges = groove.decode();
    ASSERT_EQ(edges.size(), 1);
    EXPECT_EQ(edges[0].step, 64 * 20);
}

TEST(PhraseBoundaryTest, SkipsFlatSectionsShortTailsAndUnusableBarEvidence) {
    Groove groove(16);
    groove.levels[8 * 20].full = -4.0f;
    EXPECT_TRUE(groove.decode().empty());
    for (int i = 8 * 20; i < 16 * 20; ++i) {
        groove.levels[i].full = -1.0f;
    }
    ASSERT_EQ(groove.decode().size(), 1);
    groove.downbeats[2] += 0.05;
    EXPECT_EQ(groove.decode().size(), 1);
    groove.downbeats[2] = 4.6;
    EXPECT_TRUE(groove.decode().empty());
    groove.downbeats[2] = 4.0;
    groove.levels.back().full = util_float_nan();
    EXPECT_TRUE(groove.decode().empty());
    // Keep all 16 downbeats. One missing 100 ms frame is within
    // the grid tolerance, but two leave the final bar incomplete.
    groove.levels.pop_back();
    groove.frames.pop_back();
    EXPECT_EQ(groove.decode().size(), 1);
    groove.levels.pop_back();
    groove.frames.pop_back();
    EXPECT_TRUE(groove.decode().empty());
    groove.levels.resize(15 * 20);
    groove.frames.resize(15 * 20);
    groove.downbeats.resize(15);
    EXPECT_TRUE(groove.decode().empty());
}

TEST(PhraseBoundaryTest, PreservesLabelledBreakdownsAndAdjacentSectionEdges) {
    Groove groove(48);
    for (int i = 0; i < 48 * 20; ++i) {
        if (i < 16 * 20) {
            groove.frames[i][9] = 0;
            groove.frames[i][7] = 8;
        }
        groove.levels[i].full = i < 8 * 20 || i >= 32 * 20 ? -1 : 0;
    }
    groove.frames[16 * 20][0] = groove.frames[16 * 20][1] = 8;
    const auto edges = groove.decode();
    ASSERT_EQ(edges.size(), 2);
    EXPECT_EQ(edges[0].step, 16 * 20);
    EXPECT_EQ(edges[1].step, 32 * 20);
}

TEST(PhraseBoundaryTest, UsesCalibratedSoftEdgesAndVocalCoverageInContextModels) {
    Groove groove(32);
    for (int i = 16 * 20; i < 32 * 20; ++i) {
        groove.frames[i][10] = 6;
    }
    for (int i = 0; i < 16 * 20; ++i) {
        groove.frames[i][10] = -6;
    }
    const auto edges = groove.decode();
    ASSERT_EQ(edges.size(), 1);
    EXPECT_EQ(edges.front().seconds, 32);
    std::vector<PhraseModel::Output> frames(160);
    frames[50][0] = 2;
    frames[50][1] = -16;
    EXPECT_TRUE(PhraseBoundary::decode(frames, 0.7f).empty());
    const auto soft = PhraseBoundary::decode(frames, 0.7f, {}, {}, PhraseModel::Layout::Context);
    ASSERT_EQ(soft.size(), 1);
    EXPECT_EQ(soft[0].step, 50);
}

TEST(PhraseBoundaryTest, RejectsInvalidScoresAndThresholdsWithoutPartialResults) {
    std::vector<PhraseModel::Output> frames(110);
    frames[40][0] = frames[40][1] = 8;
    ASSERT_EQ(PhraseBoundary::decode(frames, 0.5f).size(), 1);
    EXPECT_TRUE(PhraseBoundary::decode(frames, 0).empty());
    EXPECT_TRUE(PhraseBoundary::decode(frames, 1).empty());
    EXPECT_TRUE(PhraseBoundary::decode(frames, util_float_nan()).empty());
    frames.back()[9] = util_float_infinity();
    EXPECT_TRUE(PhraseBoundary::decode(frames, 0.4f).empty());
}
} // namespace
