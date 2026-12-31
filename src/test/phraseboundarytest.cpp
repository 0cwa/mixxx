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
    for (int i = 51; i < 110; ++i) {
        frames[i][6] = 6;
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
