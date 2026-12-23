#include "library/dao/cuedao.h"

#include <gtest/gtest.h>

#include "test/mixxxdbtest.h"
#include "track/cue.h"

using namespace mixxx;

namespace {

class CueDAOTest : public MixxxDbTest {
  protected:
    CueDAOTest()
            : MixxxDbTest(true),
              m_trackId(QVariant(1)) {
        EXPECT_TRUE(MixxxDb::initDatabaseSchema(dbConnection()));
        m_cueDao.initialize(dbConnection());
    }

    static CuePointer newMemoryCue(double start, double end, RgbColor color) {
        return CuePointer(new Cue(CueType::Memory,
                Cue::kNoHotCue,
                audio::FramePos(start),
                end > 0 ? audio::FramePos(end) : audio::kInvalidFramePos,
                color));
    }

    const TrackId m_trackId;
    CueDAO m_cueDao;
};

TEST_F(CueDAOTest, MemoryCues) {
    const auto pCue = newMemoryCue(1000, 0, RgbColor(0x123456));
    pCue->setLabel(QStringLiteral("Drop"));
    const auto pLoop = newMemoryCue(1000, 3000, RgbColor(0x123456));
    m_cueDao.saveTrackCues(m_trackId, {pCue, pLoop});

    const auto cues = m_cueDao.getCuesForTrack(m_trackId);
    ASSERT_EQ(cues.size(), 2);
    EXPECT_EQ(cues[0]->getType(), CueType::Memory);
    EXPECT_EQ(cues[0]->getHotCue(), Cue::kNoHotCue);
    EXPECT_EQ(cues[0]->getLabel(), "Drop");
    EXPECT_FALSE(cues[0]->getEndPosition().isValid());
    EXPECT_EQ(cues[1]->getEndPosition(), audio::FramePos(3000));
}

} // namespace
