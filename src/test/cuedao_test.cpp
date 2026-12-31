#include "library/dao/cuedao.h"

#include <gtest/gtest.h>

#include <QSqlQuery>

#include "test/mixxxdbtest.h"
#include "track/cue.h"
#include "util/color/predefinedcolorpalettes.h"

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

    bool saveCues(const QList<CuePointer>& cues) {
        auto db = dbConnection();
        CueDAO::PendingSaves changes;
        if (!db.transaction()) {
            return false;
        }
        if (!m_cueDao.saveTrackCues(m_trackId, cues, &changes) || !db.commit()) {
            db.rollback();
            return false;
        }
        changes.acknowledgeCommit();
        return true;
    }

    const TrackId m_trackId;
    CueDAO m_cueDao;
};

TEST_F(CueDAOTest, MemoryCues) {
    const auto pCue = newMemoryCue(1000, 0, RgbColor(0x123456));
    pCue->setLabel(QStringLiteral("Drop"));
    const auto pLoop = newMemoryCue(1000, 3000, RgbColor(0x123456));
    pLoop->setActiveLoop(true);
    ASSERT_TRUE(saveCues({pCue, pLoop}));
    EXPECT_TRUE(pCue->getId().isValid());
    EXPECT_TRUE(pLoop->getId().isValid());
    EXPECT_FALSE(pCue->isDirty());
    EXPECT_FALSE(pLoop->isDirty());

    const auto cues = m_cueDao.getCuesForTrack(m_trackId);
    ASSERT_EQ(cues.size(), 2);
    EXPECT_EQ(cues[0]->getType(), CueType::Memory);
    EXPECT_EQ(cues[0]->getHotCue(), Cue::kNoHotCue);
    EXPECT_EQ(cues[0]->getLabel(), "Drop");
    EXPECT_FALSE(cues[0]->getEndPosition().isValid());
    EXPECT_FALSE(cues[0]->isActiveLoop());
    EXPECT_EQ(cues[1]->getEndPosition(), audio::FramePos(3000));
    EXPECT_TRUE(cues[1]->isActiveLoop());

    // Update an existing row
    cues[1]->setActiveLoop(false);
    EXPECT_TRUE(cues[1]->isDirty());
    ASSERT_TRUE(saveCues(cues));
    const auto updatedCues = m_cueDao.getCuesForTrack(m_trackId);
    ASSERT_EQ(updatedCues.size(), 2);
    EXPECT_FALSE(updatedCues[1]->isActiveLoop());
}

TEST_F(CueDAOTest, RepairMemoryCues) {
    const auto pLabeled = newMemoryCue(1000, 0, RgbColor(0));
    pLabeled->setLabel(QStringLiteral("Drop"));
    ASSERT_TRUE(saveCues(
            {newMemoryCue(1000, 0, RgbColor(0)),
                    newMemoryCue(1000, 0, RgbColor(0)),
                    pLabeled,
                    newMemoryCue(2000, 0, RgbColor(0))}));

    auto cues = m_cueDao.getCuesForTrack(m_trackId);
    // A repeated cue is kept if it has been edited
    ASSERT_EQ(cues.size(), 3);
    EXPECT_EQ(cues[0]->getColor(), PredefinedColorPalettes::kDefaultMemoryCueColor);
    EXPECT_EQ(cues[1]->getLabel(), "Drop");

    ASSERT_TRUE(saveCues(cues));
    QSqlQuery query("SELECT COUNT(*) FROM cues", dbConnection());
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 3);
}

} // namespace
