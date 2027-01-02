#include "waveform/renderers/waveformmarkset.h"

#include <gtest/gtest.h>

#include <QDomDocument>

#include "control/controlobject.h"
#include "control/controlproxy.h"
#include "test/mixxxtest.h"
#include "track/track.h"
#include "util/color/predefinedcolorpalettes.h"

namespace {

const QString kGroup = QStringLiteral("[Channel1]");
constexpr int kDimBrightThreshold = 127;

class WaveformMarkSetTest : public MixxxTest {
  protected:
    void setupMarks() {
        QDomDocument doc;
        ASSERT_TRUE(doc.setContent(QStringLiteral(
                "<Visual>"
                "<Mark><Control>cue_point</Control><Color>#FFFFFF</Color>"
                "<TextColor>#000000</TextColor></Mark>"
                "<MemoryCueMark>"
                "<VisibilityControl>[Skin],show_memory_cues</VisibilityControl>"
                "</MemoryCueMark>"
                "</Visual>")));
        SkinContext context(config(), QString());
        m_marks.setup(kGroup, doc.documentElement(), context, WaveformSignalColors());
        m_marks.setBreadth(100);
    }

    CuePointer addMemoryCue(double start,
            mixxx::audio::FramePos end = mixxx::audio::kInvalidFramePos) {
        return m_pTrack->createAndAddCue(mixxx::CueType::Memory,
                Cue::kNoHotCue,
                mixxx::audio::FramePos(start),
                end);
    }

    QList<WaveformMarkPointer> update() {
        m_marks.updateMemoryCues(m_pTrack->getCuePoints(), kDimBrightThreshold);
        m_marks.update();
        return QList<WaveformMarkPointer>(m_marks.begin(), m_marks.end());
    }

    ControlObject m_cuePoint{ConfigKey(kGroup, "cue_point")};
    ControlObject m_visible{ConfigKey("[Skin]", "show_memory_cues"), true, false, false, 1};
    TrackPointer m_pTrack = Track::newTemporary();
    WaveformMarkSet m_marks;
};

TEST_F(WaveformMarkSetTest, MemoryCuesFollowTheTrack) {
    m_cuePoint.set(200);
    setupMarks();
    const auto pSecond = addMemoryCue(300);
    // The same position as the main cue, which is usual for imported tracks
    const auto pFirst = addMemoryCue(100);
    // A loop and a cue that start at the same position
    const auto pLoop = addMemoryCue(300, mixxx::audio::FramePos(400));
    pLoop->setLabel(QStringLiteral("Drums"));

    auto marks = update();
    ASSERT_EQ(4, marks.size());
    EXPECT_EQ(nullptr, marks[0]->getMemoryCue());
    EXPECT_EQ(pFirst, marks[1]->getMemoryCue());
    EXPECT_EQ(pSecond, marks[2]->getMemoryCue());
    EXPECT_EQ(pLoop, marks[3]->getMemoryCue());

    EXPECT_FALSE(marks[2]->isLoop());
    EXPECT_EQ(Cue::kNoPosition, marks[2]->getSampleEndPosition());
    EXPECT_TRUE(marks[2]->isShowUntilNext());
    EXPECT_TRUE(marks[3]->isLoop());
    EXPECT_EQ(800, marks[3]->getSampleEndPosition());
    EXPECT_EQ(QStringLiteral("Drums"), marks[3]->m_text);

    // Marks of unchanged cues are kept, because renderers refer to them
    const auto pRemovedMark = marks[2];
    pFirst->setStartPosition(mixxx::audio::FramePos(500));
    m_pTrack->removeCue(pSecond);
    const auto newMarks = update();
    ASSERT_EQ(3, newMarks.size());
    EXPECT_EQ(marks[3], newMarks[1]);
    EXPECT_EQ(marks[1], newMarks[2]);
    EXPECT_EQ(1000, newMarks[2]->getSamplePosition());
    EXPECT_EQ(QList<WaveformMarkPointer>{pRemovedMark}, m_marks.takeRemovedMarks());
    EXPECT_TRUE(m_marks.takeRemovedMarks().isEmpty());
}

TEST_F(WaveformMarkSetTest, MemoryCuesCanBeHidden) {
    m_cuePoint.set(200);
    setupMarks();
    addMemoryCue(300);
    EXPECT_EQ(2, update().size());
    m_visible.set(0);
    EXPECT_EQ(1, update().size());
}

} // namespace
