#include <gtest/gtest.h>

#include <limits>

#include "analyzer/phraseboundary.h"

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

TEST(PhraseBoundaryTest, RejectsInvalidScoresAndThresholdsWithoutPartialResults) {
    std::vector<PhraseModel::Output> frames(110);
    frames[40][0] = frames[40][1] = 8;
    ASSERT_EQ(PhraseBoundary::decode(frames, 0.5f).size(), 1);
    EXPECT_TRUE(PhraseBoundary::decode(frames, 0).empty());
    EXPECT_TRUE(PhraseBoundary::decode(frames, 1).empty());
    EXPECT_TRUE(PhraseBoundary::decode(frames, std::numeric_limits<float>::quiet_NaN()).empty());
    frames.back()[9] = std::numeric_limits<float>::infinity();
    EXPECT_TRUE(PhraseBoundary::decode(frames, 0.4f).empty());
}
} // namespace
