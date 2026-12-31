#include "track/cue.h"

#include <gtest/gtest.h>

#include "engine/engine.h"
#include "test/mixxxtest.h"
#include "track/track.h"
#include "util/color/color.h"
#include "util/color/predefinedcolorpalettes.h"

namespace mixxx {

TEST(CueTest, NewCueIsDirty) {
    const auto cue = Cue(
            mixxx::CueType::HotCue,
            1,
            mixxx::audio::kStartFramePos,
            mixxx::audio::kInvalidFramePos,
            mixxx::PredefinedColorPalettes::kDefaultCueColor);
    EXPECT_TRUE(cue.isDirty());
}

TEST(CueTest, DefaultCueInfoToCueRoundtrip) {
    const CueInfo cueInfo1;
    const Cue cueObject(
            cueInfo1,
            audio::SampleRate(44100),
            true);
    auto cueInfo2 = cueObject.getCueInfo(
            audio::SampleRate(44100));
    cueInfo2.setColor(std::nullopt);
    EXPECT_EQ(cueInfo1, cueInfo2);
}

TEST(CueTest, ConvertCueInfoToCueRoundtrip) {
    // Due to rounding errors this test may fail if the
    // cue position/sample conversions don't always result
    // in integer numbers.
    const auto cueInfo1 = CueInfo(
            CueType::HotCue,
            std::make_optional(1.0 * 44100 * mixxx::kEngineChannelOutputCount),
            std::nullopt,
            std::make_optional(3),
            QStringLiteral("label"),
            RgbColor::optional(0xABCDEF));
    const Cue cueObject(
            cueInfo1,
            audio::SampleRate(44100),
            true);
    EXPECT_TRUE(cueObject.isDirty());
    const auto cueInfo2 = cueObject.getCueInfo(
            audio::SampleRate(44100));
    EXPECT_EQ(cueInfo1, cueInfo2);
}

TEST(CueTest, MemoryCueRoundtrip) {
    // Either a position or a loop, and never with a hot cue index
    for (const auto& endMillis : {std::optional<double>{}, std::make_optional(3000.0)}) {
        const auto cueInfo = CueInfo(
                CueType::Memory,
                std::make_optional(1000.0),
                endMillis,
                std::nullopt,
                QStringLiteral("label"),
                RgbColor::optional(0xABCDEF));
        const Cue cue(cueInfo, audio::SampleRate(44100), true);
        EXPECT_EQ(cue.getHotCue(), Cue::kNoHotCue);
        EXPECT_EQ(cueInfo, cue.getCueInfo(audio::SampleRate(44100)));
    }
}

TEST(CueTest, CopyMemoryCuesToFreeHotcues) {
    const auto frame = [](double value) { return mixxx::audio::FramePos(value); };
    const auto kNone = mixxx::audio::kInvalidFramePos;
    const auto pTrack = Track::newTemporary();
    const auto addMemoryCue = [&](mixxx::audio::FramePos start,
                                      mixxx::audio::FramePos end,
                                      mixxx::RgbColor color) {
        return pTrack->createAndAddCue(
                mixxx::CueType::Memory, Cue::kNoHotCue, start, end, color);
    };
    const mixxx::RgbColor green(0x00FF00);
    addMemoryCue(frame(300), frame(400), green)->setLabel(QStringLiteral("Drums"));
    addMemoryCue(frame(200), kNone, mixxx::PredefinedColorPalettes::kDefaultMemoryCueColor);
    addMemoryCue(frame(100), kNone, green);
    // Occupies the second hotcue, at the position of a memory cue
    pTrack->createAndAddCue(mixxx::CueType::HotCue, 1, frame(100), kNone);

    pTrack->copyMemoryCuesToHotcues();
    // Doing it again changes nothing
    pTrack->copyMemoryCuesToHotcues();

    EXPECT_EQ(3 + 3, pTrack->getCuePoints().size());
    const auto pFirst = pTrack->findHotcueByIndex(0);
    ASSERT_TRUE(pFirst);
    EXPECT_EQ(mixxx::CueType::HotCue, pFirst->getType());
    EXPECT_EQ(frame(200), pFirst->getPosition());
    EXPECT_EQ(mixxx::PredefinedColorPalettes::kDefaultCueColor, pFirst->getColor());
    const auto pThird = pTrack->findHotcueByIndex(2);
    ASSERT_TRUE(pThird);
    EXPECT_EQ(mixxx::CueType::Loop, pThird->getType());
    EXPECT_EQ(frame(300), pThird->getPosition());
    EXPECT_EQ(frame(400), pThird->getEndPosition());
    EXPECT_EQ(green, pThird->getColor());
    EXPECT_EQ(QStringLiteral("Drums"), pThird->getLabel());

    // The other direction finds the existing memory cue
    EXPECT_EQ(mixxx::CueType::Memory, pTrack->copyHotcueToMemoryCue(pThird)->getType());
    EXPECT_EQ(3 + 3, pTrack->getCuePoints().size());
}

} // namespace mixxx
