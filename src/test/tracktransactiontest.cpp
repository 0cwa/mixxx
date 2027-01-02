#include <QSignalSpy>
#include <QSqlError>
#include <QSqlQuery>

#include "test/librarytest.h"
#include "track/track.h"
#include "waveform/waveform.h"

namespace {

using mixxx::audio::FramePos;

class TrackTransactionTest : public LibraryTest {
  protected:
    void SetUp() override {
        m_track = getOrAddTrackByLocation(getTestDir().filePath("sine-30.wav"));
        ASSERT_TRUE(m_track);
        m_track->setTitle("original");
        ASSERT_TRUE(save());
        m_track->setTitle("changed");
    }

    CuePointer add(int slot) {
        auto cue = m_track->createAndAddCue(
                mixxx::CueType::HotCue, slot, FramePos(1000 + slot), FramePos());
        cue->setLabel(QString::number(slot));
        return cue;
    }

    void exec(const QString& sql) {
        QSqlQuery query(dbConnection());
        ASSERT_TRUE(query.exec(sql)) << query.lastError().text().toStdString();
    }

    QVariant scalar(const QString& sql) {
        QSqlQuery query(dbConnection());
        if (!query.exec(sql) || !query.next()) {
            ADD_FAILURE() << query.lastError().text().toStdString();
            return {};
        }
        return query.value(0);
    }

    bool save() {
        return internalCollection()->getTrackDAO().saveTrack(m_track.get());
    }

    TrackPointer m_track;
};

TEST_F(TrackTransactionTest, FailedSecondCueRollsBackTitleAndFirstInsertThenRetries) {
    auto first = add(0);
    auto second = add(1);
    QSignalSpy cleaned(m_track.get(), &Track::clean);
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER fail_second BEFORE INSERT ON cues "
            "WHEN new.hotcue=1 BEGIN SELECT RAISE(FAIL,'second cue'); END"));
    EXPECT_FALSE(save());
    EXPECT_EQ(cleaned.size(), 0);
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_TRUE(first->isDirty());
    EXPECT_TRUE(second->isDirty());
    EXPECT_FALSE(first->getId().isValid());
    EXPECT_FALSE(second->getId().isValid());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue>=0").toInt(), 0);

    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER fail_second"));
    ASSERT_TRUE(m_track->isDirty());
    ASSERT_TRUE(save());
    EXPECT_EQ(cleaned.size(), 1);
    EXPECT_FALSE(first->isDirty());
    EXPECT_FALSE(second->isDirty());
    EXPECT_TRUE(first->getId().isValid());
    EXPECT_TRUE(second->getId().isValid());
    EXPECT_NE(first->getId(), second->getId());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "changed");
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue>=0").toInt(), 2);
}

TEST_F(TrackTransactionTest, WaveformCacheFailureCannotSeparateCuesFromMetadata) {
    const auto cue = add(0);
    auto waveform = WaveformPointer::create(44100, 44100, 1000, 8, 0);
    auto summary = WaveformPointer::create(44100, 44100, 1000, 8, 0);
    waveform->setSaveState(Waveform::SaveState::SavePending);
    summary->setSaveState(Waveform::SaveState::SavePending);
    m_track->setWaveform(waveform);
    m_track->setWaveformSummary(summary);
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER fail_analysis BEFORE INSERT ON track_analysis "
            "BEGIN SELECT RAISE(ROLLBACK,'waveform cache'); END"));

    EXPECT_TRUE(save());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "changed");
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue=0").toInt(), 1);
    EXPECT_FALSE(cue->isDirty());
    EXPECT_TRUE(cue->getId().isValid());
    EXPECT_EQ(scalar("SELECT count(*) FROM track_analysis").toInt(), 0);
}

TEST_F(TrackTransactionTest, IgnoredUpdateIsNotAcknowledged) {
    auto cue = add(0);
    ASSERT_TRUE(save());
    const auto previousId = cue->getId();
    cue->setLabel("revised");
    m_track->setTitle("retry");
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER ignore_update BEFORE UPDATE ON cues "
            "BEGIN SELECT RAISE(IGNORE); END"));
    EXPECT_FALSE(save());
    EXPECT_TRUE(cue->isDirty());
    EXPECT_EQ(cue->getId(), previousId);
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "changed");
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=0").toString(), "0");
    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER ignore_update"));
    ASSERT_TRUE(m_track->isDirty());
    ASSERT_TRUE(save());
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=0").toString(), "revised");
}

TEST_F(TrackTransactionTest, FailedCommitKeepsNewCuePending) {
    auto cue = add(0);
    const auto path = getTestDataDir().filePath("commit-probe.sqlite");
    QSqlQuery attach(dbConnection());
    ASSERT_TRUE(attach.prepare("ATTACH DATABASE ? AS probe"));
    attach.addBindValue(path);
    ASSERT_TRUE(attach.exec());
    ASSERT_NO_FATAL_FAILURE(exec("PRAGMA busy_timeout=1"));
    ASSERT_NO_FATAL_FAILURE(exec("PRAGMA probe.journal_mode=DELETE"));
    ASSERT_NO_FATAL_FAILURE(exec("CREATE TABLE probe.commit_log(id INTEGER)"));
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER fail_commit AFTER INSERT ON cues "
            "BEGIN INSERT INTO commit_log VALUES (1); END"));
    auto reader = QSqlDatabase::addDatabase("QSQLITE", "blocking-reader");
    reader.setDatabaseName(path);
    ASSERT_TRUE(reader.open());
    ASSERT_TRUE(reader.transaction());
    {
        QSqlQuery hold(reader);
        ASSERT_TRUE(hold.exec("SELECT * FROM commit_log"));
    }
    auto db = dbConnection();
    ASSERT_TRUE(db.transaction());
    ASSERT_NO_FATAL_FAILURE(exec("INSERT INTO probe.commit_log VALUES (1)"));
    ASSERT_FALSE(db.commit());
    ASSERT_TRUE(db.rollback());
    EXPECT_FALSE(save());
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_TRUE(cue->isDirty());
    EXPECT_FALSE(cue->getId().isValid());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue>=0").toInt(), 0);
    ASSERT_TRUE(reader.rollback());
    reader = {};
    QSqlDatabase::removeDatabase("blocking-reader");
    EXPECT_EQ(scalar("SELECT count(*) FROM probe.commit_log").toInt(), 0);
    ASSERT_TRUE(m_track->isDirty());
    ASSERT_TRUE(save());
    EXPECT_TRUE(cue->getId().isValid());
    EXPECT_FALSE(cue->isDirty());
    EXPECT_EQ(scalar("SELECT count(*) FROM probe.commit_log").toInt(), 1);
}

TEST_F(TrackTransactionTest, FailedBeginLeavesCallerTransactionAlone) {
    auto db = dbConnection();
    ASSERT_TRUE(db.transaction());
    ASSERT_NO_FATAL_FAILURE(exec("UPDATE library SET title='outer'"));
    EXPECT_FALSE(save());
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "outer");
    EXPECT_TRUE(db.rollback());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
}

TEST_F(TrackTransactionTest, IgnoredDeleteCannotLeaveGhostHotcue) {
    auto cue = add(0);
    ASSERT_TRUE(save());
    m_track->removeCue(cue);
    m_track->setTitle("remove");
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER ignore_delete BEFORE DELETE ON cues "
            "BEGIN SELECT RAISE(IGNORE); END"));
    EXPECT_FALSE(save());
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "changed");
    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER ignore_delete"));
    ASSERT_TRUE(m_track->isDirty());
    ASSERT_TRUE(save());
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue=0").toInt(), 0);
}

TEST_F(TrackTransactionTest, ReadOnlyRetryRetainsCueAndTitle) {
    auto cue = add(0);
    ASSERT_NO_FATAL_FAILURE(exec("PRAGMA query_only=ON"));
    EXPECT_FALSE(save());
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_TRUE(cue->isDirty());
    EXPECT_FALSE(cue->getId().isValid());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
    ASSERT_NO_FATAL_FAILURE(exec("PRAGMA query_only=OFF"));
    ASSERT_TRUE(save());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "changed");
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue=0").toInt(), 1);
}

TEST_F(TrackTransactionTest, EditBetweenInsertAndCommitKeepsNewLabelPending) {
    auto cue = add(0);
    auto db = dbConnection();
    CueDAO writer;
    writer.initialize(db);
    CueDAO::PendingSaves changes;
    ASSERT_TRUE(db.transaction());
    ASSERT_TRUE(writer.saveTrackCues(m_track->getId(), m_track->getCuePoints(), &changes));
    EXPECT_FALSE(cue->getId().isValid());
    cue->setLabel("later");
    ASSERT_TRUE(db.commit());
    changes.acknowledgeCommit();
    EXPECT_TRUE(cue->getId().isValid());
    EXPECT_TRUE(cue->isDirty());
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=0").toString(), "0");
    ASSERT_TRUE(save());
    EXPECT_FALSE(cue->isDirty());
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue=0").toInt(), 1);
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=0").toString(), "later");
}

TEST_F(TrackTransactionTest, SwappedHotcuesKeepLabelsAndIds) {
    auto first = add(0);
    auto second = add(1);
    ASSERT_TRUE(save());
    const auto id = first->getId();
    m_track->swapHotcues(0, 1);
    ASSERT_TRUE(m_track->isDirty());
    ASSERT_TRUE(save());
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=0").toString(), "1");
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=1").toString(), "0");
    EXPECT_EQ(DbId(scalar("SELECT id FROM cues WHERE hotcue=1")), id);
    EXPECT_EQ(DbId(scalar("SELECT id FROM cues WHERE hotcue=0")), second->getId());
}

} // namespace
