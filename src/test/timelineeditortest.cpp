#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QTimer>

#include "database/schemamanager.h"
#include "library/coverartcache.h"
#include "library/dateformatbroadcaster.h"
#include "library/library_prefs.h"
#include "library/timelineeditor.h"
#include "library/timelinereader.h"
#include "test/helpers/log_test.h"
#include "test/librarytest.h"
#include "track/track.h"
#include "waveform/timelineoverview.h"

namespace {

using mixxx::audio::FramePos;
using Timeline = mixxx::MusicalTimeline;
using Editor = mixxx::TimelineEditor;
using Source = mixxx::TimelineSource;
using Save = TrackCollectionManager::SaveTrackResult;

Timeline::Point cut(double frame) {
    return {QUuid::createUuid(),
            FramePos(frame),
            Timeline::Kind::PlayableCut,
            Timeline::Source::Manual,
            QStringLiteral("Break")};
}

class TimelineEditorTest : public LibraryTest {
  protected:
    void SetUp() override {
        m_path = getTestDataDir().filePath(QStringLiteral("local.wav"));
        ASSERT_TRUE(QFile::copy(getTestDir().filePath(QStringLiteral("sine-30.wav")), m_path));
        m_track = getOrAddTrackByLocation(m_path);
        ASSERT_TRUE(m_track);
        ASSERT_TRUE(m_track->getId().isValid());
        m_source = Source::read(m_path);
        ASSERT_TRUE(m_source.isCurrent(m_path));
        m_track->setTitle(QStringLiteral("original"));
        ASSERT_EQ(trackCollectionManager()->saveTrack(m_track), Save::Saved);
    }

    Editor open() const {
        return internalCollection()->getTrackDAO().openTimeline(m_track.get(), m_source);
    }

    Save save(Editor& editor) const {
        return trackCollectionManager()->saveTrack(m_track, &editor);
    }

    void exec(const QString& sql) {
        QSqlQuery query(dbConnection());
        ASSERT_TRUE(query.exec(sql)) << query.lastError().text().toStdString();
    }

    QVariant scalar(const QString& sql) const {
        QSqlQuery query(dbConnection());
        if (!query.exec(sql) || !query.next()) {
            ADD_FAILURE() << query.lastError().text().toStdString();
            return {};
        }
        return query.value(0);
    }

    void reload() {
        const auto id = m_track->getId();
        m_track.reset();
        ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());
        m_track = trackCollectionManager()->getTrackById(id);
        ASSERT_TRUE(m_track);
    }

    QString m_path;
    TrackPointer m_track;
    Source m_source;
};

TEST_F(TimelineEditorTest, OnlyCommittedSnapshotsReachReadersAndSurviveReload) {
    auto editor = open();
    ASSERT_EQ(editor.status(), Editor::Status::Ready);
    ASSERT_EQ(editor.snapshot(), m_track->getMusicalTimeline());
    const auto original = editor.snapshot();
    const auto first = cut(11025.25);
    QSignalSpy changes(m_track.get(), &Track::musicalTimelineChanged);
    ASSERT_TRUE(editor.edit(0, first));
    EXPECT_FALSE(editor.edit(0, cut(20)));
    EXPECT_FALSE(editor.undo(0));
    EXPECT_TRUE(editor.modified());
    EXPECT_EQ(m_track->getMusicalTimeline(), original);
    EXPECT_TRUE(changes.empty());
    EXPECT_EQ(scalar("SELECT count(*) FROM track_structure").toInt(), 0);
    ASSERT_EQ(save(editor), Save::Saved);
    EXPECT_FALSE(editor.modified());
    EXPECT_EQ(m_track->getMusicalTimeline(), editor.snapshot());
    EXPECT_EQ(changes.size(), 1);
    EXPECT_FALSE(m_track->isDirty());
    EXPECT_TRUE(original->points().empty());
    ASSERT_TRUE(editor.undo(1));
    ASSERT_EQ(save(editor), Save::Saved);
    EXPECT_TRUE(m_track->getMusicalTimeline()->points().empty());
    ASSERT_TRUE(editor.redo(2));
    ASSERT_EQ(save(editor), Save::Saved);
    ASSERT_NO_FATAL_FAILURE(reload());
    auto reopened = open();
    ASSERT_TRUE(reopened.snapshot());
    EXPECT_EQ(reopened.snapshot()->editRevision(), 3);
    EXPECT_EQ(reopened.snapshot()->points(), std::vector<Timeline::Point>{first});
    EXPECT_FALSE(reopened.canUndo());
    EXPECT_FALSE(reopened.canRedo());
}

TEST_F(TimelineEditorTest, RefusedTimelineInsertRollsBackTitleAndHotcueThenRetries) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(120)));
    m_track->setTitle("second");
    auto cue = m_track->createAndAddCue(mixxx::CueType::HotCue, 0, FramePos(888), FramePos());
    cue->setLabel("keep me");
    QSignalSpy changes(m_track.get(), &Track::musicalTimelineChanged);
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER refuse BEFORE INSERT ON track_structure "
            "BEGIN SELECT RAISE(IGNORE); END"));
    EXPECT_EQ(save(editor), Save::Failed);
    EXPECT_TRUE(editor.modified());
    EXPECT_TRUE(changes.empty());
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_TRUE(cue->isDirty());
    EXPECT_FALSE(cue->getId().isValid());
    EXPECT_EQ(scalar("SELECT count(*) FROM track_structure").toInt(), 0);
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
    EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue=0").toInt(), 0);
    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER refuse"));
    ASSERT_EQ(save(editor), Save::Saved);
    ASSERT_EQ(changes.size(), 1);
    ASSERT_TRUE(cue->getId().isValid());
    EXPECT_FALSE(cue->isDirty());
    EXPECT_FALSE(editor.modified());
    cue.reset();
    ASSERT_NO_FATAL_FAILURE(reload());
    ASSERT_TRUE(open().snapshot());
    EXPECT_EQ(open().snapshot()->editRevision(), 1);
    EXPECT_EQ(m_track->getTitle(), "second");
    ASSERT_TRUE(m_track->findHotcueByIndex(0));
    EXPECT_EQ(m_track->findHotcueByIndex(0)->getLabel(), "keep me");
}

TEST_F(TimelineEditorTest, ConflictingWriterCannotReplaceACommittedDecision) {
    auto winner = open();
    auto stale = open();
    ASSERT_TRUE(winner.edit(0, cut(120)));
    ASSERT_TRUE(stale.edit(0, cut(240)));
    ASSERT_EQ(save(winner), Save::Saved);
    EXPECT_EQ(save(stale), Save::Failed);
    EXPECT_TRUE(stale.modified());
    EXPECT_EQ(m_track->getMusicalTimeline(), winner.snapshot());
    auto pending = open();
    ASSERT_TRUE(pending.edit(1, cut(360)));
    auto alternate = Timeline::create(winner.snapshot()->identity())->edit(0, cut(777));
    ASSERT_TRUE(alternate);
    QSqlQuery replace(dbConnection());
    ASSERT_TRUE(replace.prepare("UPDATE track_structure SET payload=?"));
    replace.addBindValue(alternate->serialize());
    ASSERT_TRUE(replace.exec());
    m_track->setTitle("local");
    ASSERT_EQ(save(pending), Save::Failed) << "stale-payload-rejected";
    EXPECT_TRUE(m_track->isDirty());
    EXPECT_TRUE(pending.modified());
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
    auto fresh = open();
    ASSERT_TRUE(fresh.snapshot());
    EXPECT_EQ(fresh.snapshot()->points(), alternate->points());
}

TEST_F(TimelineEditorTest, PostWriteMismatchRollsBackTheWholeEdit) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(110)));
    ASSERT_EQ(save(editor), Save::Saved);
    auto saved = editor.snapshot();
    ASSERT_TRUE(editor.edit(1, cut(220)));
    m_track->setTitle("local");
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER replace_row AFTER UPDATE ON track_structure "
            "BEGIN UPDATE track_structure SET format_version=990; END"));
    ASSERT_EQ(save(editor), Save::Failed) << "post-write-verified";
    EXPECT_TRUE(editor.modified());
    EXPECT_EQ(m_track->getMusicalTimeline(), saved);
    EXPECT_EQ(scalar("SELECT title FROM library").toString(), "original");
    EXPECT_EQ(scalar("SELECT revision FROM track_structure").toInt(), 1);
    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER replace_row"));
    ASSERT_EQ(save(editor), Save::Saved);
}

TEST_F(TimelineEditorTest, UnknownAndCorruptRowsAreReadOnly) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(11)));
    ASSERT_EQ(save(editor), Save::Saved);
    const auto oldPayload = scalar("SELECT payload FROM track_structure").toByteArray();
    ASSERT_NO_FATAL_FAILURE(exec("UPDATE track_structure SET format_version=999"));
    auto protectedRow = open();
    EXPECT_EQ(protectedRow.status(), Editor::Status::Unsupported);
    EXPECT_FALSE(protectedRow.snapshot());
    EXPECT_FALSE(m_track->getMusicalTimeline());
    EXPECT_FALSE(protectedRow.edit(0, cut(5)));
    EXPECT_EQ(save(protectedRow), Save::Failed);
    m_track->setTitle("ordinary edit");
    EXPECT_EQ(trackCollectionManager()->saveTrack(m_track), Save::Saved);
    EXPECT_EQ(scalar("SELECT payload FROM track_structure").toByteArray(), oldPayload);
    EXPECT_EQ(scalar("SELECT format_version FROM track_structure").toInt(), 999);
    ASSERT_NO_FATAL_FAILURE(exec("UPDATE track_structure SET format_version=1, payload=X'00'"));
    EXPECT_EQ(open().status(), Editor::Status::Invalid);
    EXPECT_EQ(scalar("SELECT hex(payload) FROM track_structure").toString(), "00");
}

TEST_F(TimelineEditorTest, RestoredGridInvalidatesDraftAndPreservesAudioFramesAndLock) {
    const auto rate = m_track->getSampleRate();
    ASSERT_TRUE(rate.isValid());
    const auto beats = mixxx::Beats::fromConstTempo(rate, FramePos(70), mixxx::Bpm(125));
    ASSERT_TRUE(m_track->trySetBeats(beats));
    auto editor = open();
    const auto first = cut(11025.5);
    ASSERT_TRUE(editor.edit(0, first));
    ASSERT_EQ(save(editor), Save::Saved);
    const auto identity = editor.snapshot()->identity();
    ASSERT_TRUE(editor.edit(1, cut(400)));
    ASSERT_TRUE(m_track->trySetBeats(mixxx::Beats::fromConstTempo(
            rate, FramePos(170), mixxx::Bpm(130))));
    EXPECT_FALSE(m_track->getMusicalTimeline());
    ASSERT_TRUE(m_track->trySetBeats(beats));
    m_track->setBpmLocked(true);
    EXPECT_EQ(save(editor), Save::Failed);
    auto rebound = open();
    ASSERT_TRUE(rebound.snapshot());
    EXPECT_EQ(rebound.snapshot()->identity().gridDigest, identity.gridDigest);
    EXPECT_GT(rebound.snapshot()->identity().gridGeneration, identity.gridGeneration);
    EXPECT_EQ(rebound.snapshot()->points(), std::vector<Timeline::Point>{first});
    ASSERT_TRUE(rebound.edit(1, cut(2020)));
    ASSERT_EQ(save(rebound), Save::Saved);
    ASSERT_NO_FATAL_FAILURE(reload());
    EXPECT_TRUE(m_track->isBpmLocked());
    ASSERT_TRUE(m_track->getBeats());
    EXPECT_EQ(*m_track->getBeats(), *beats);
    auto reopened = open();
    ASSERT_TRUE(reopened.snapshot());
    EXPECT_EQ(reopened.snapshot()->identity().gridDigest, identity.gridDigest);
    EXPECT_EQ(reopened.snapshot()->points(), rebound.snapshot()->points());
}

TEST_F(TimelineEditorTest, ReplacementAtSamePathAndLengthQuarantinesOldEdits) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(2100)));
    ASSERT_EQ(save(editor), Save::Saved);
    const auto bytes = scalar("SELECT payload FROM track_structure").toByteArray();
    ASSERT_TRUE(editor.edit(1, cut(777)));
    QFile file(m_path);
    ASSERT_TRUE(file.open(QIODevice::ReadWrite));
    const auto size = file.size();
    ASSERT_TRUE(file.seek(size / 2));
    const auto sample = file.read(1);
    ASSERT_EQ(sample.size(), 1);
    ASSERT_TRUE(file.seek(size / 2));
    ASSERT_EQ(file.write(QByteArray(1, static_cast<char>(sample[0] ^ 0x7f))), 1);
    file.close();
    ASSERT_EQ(file.size(), size);
    m_source = Source::read(m_path);
    ASSERT_TRUE(m_source.isCurrent(m_path));
    EXPECT_FALSE(editor.matches(m_source));
    EXPECT_EQ(save(editor), Save::Failed);
    ASSERT_EQ(open().status(), Editor::Status::Replaced) << "replaced-audio-quarantined";
    EXPECT_FALSE(m_track->getMusicalTimeline());
    EXPECT_EQ(scalar("SELECT payload FROM track_structure").toByteArray(), bytes);
}

TEST_F(TimelineEditorTest, RelocationRetainsDecisionsAndPurgeRemovesThem) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(44100)));
    ASSERT_EQ(save(editor), Save::Saved);
    const auto id = m_track->getId();
    m_track.reset();
    ASSERT_TRUE(internalCollection()->getTrackDAO().setTimelineVisible({id}, true));
    const auto location = getTestDataDir().filePath("moved/local.wav");
    ASSERT_TRUE(getTestDataDir().mkdir("moved"));
    ASSERT_TRUE(QFile::rename(m_path, location));
    ASSERT_NO_FATAL_FAILURE(exec("UPDATE track_locations SET fs_deleted=1"));
    ASSERT_TRUE(getOrAddTrackByLocation(location));
    QList<RelocatedTrack> changes;
    bool cancel = false;
    ASSERT_TRUE(internalCollection()->getTrackDAO().detectMovedTracks(
            &changes, {location}, &cancel));
    ASSERT_EQ(changes.size(), 1);
    EXPECT_EQ(changes.front().updatedTrackRef().getId(), id);
    m_track = trackCollectionManager()->getTrackById(id);
    ASSERT_TRUE(m_track);
    m_source = Source::read(location);
    auto moved = open();
    ASSERT_TRUE(moved.snapshot());
    EXPECT_EQ(moved.snapshot()->points(), editor.snapshot()->points());
    EXPECT_EQ(internalCollection()->getTrackDAO().timelineVisible(id), true);
    m_track.reset();
    trackCollectionManager()->purgeTracks({TrackRef::fromFilePath(location, id)});
    EXPECT_EQ(scalar("SELECT count(*) FROM track_structure").toInt(), 0);
    EXPECT_EQ(scalar("SELECT count(*) FROM library").toInt(), 0);
    EXPECT_EQ(scalar("SELECT count(*) FROM track_structure_visible").toInt(), 0);
}

TEST_F(TimelineEditorTest, RollbackKeepsLoadedTrackAndTimelineInCache) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(44100)));
    const auto cue = m_track->createAndAddCue(
            mixxx::CueType::HotCue, 0, FramePos(1000), FramePos());
    ASSERT_EQ(save(editor), Save::Saved);
    const auto id = m_track->getId();
    const auto cueId = cue->getId();
    ASSERT_TRUE(cueId.isValid());
    for (const auto& table : {QStringLiteral("track_structure"), QStringLiteral("cues")}) {
        SCOPED_TRACE(table.toStdString());
        ASSERT_NO_FATAL_FAILURE(exec(QStringLiteral(
                "CREATE TEMP TRIGGER refuse_purge BEFORE DELETE ON %1 "
                "BEGIN SELECT RAISE(ABORT, 'prevent purge'); END")
                        .arg(table)));
        trackCollectionManager()->purgeTracks({TrackRef::fromFilePath(m_path, id)});
        ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER refuse_purge"));
        ASSERT_EQ(m_track->getId(), id);
        EXPECT_EQ(cue->getId(), cueId);
        EXPECT_EQ(m_track->getMusicalTimeline(), editor.snapshot());
        EXPECT_EQ(trackCollectionManager()->getTrackById(id), m_track);
        EXPECT_EQ(scalar("SELECT count(*) FROM track_structure").toInt(), 1);
        EXPECT_EQ(scalar("SELECT count(*) FROM cues WHERE hotcue=0").toInt(), 1);
    }
}

TEST_F(TimelineEditorTest, LoadedTrackCanBeAddedAgainAfterPurgingItsTimeline) {
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(44100)));
    auto cue = m_track->createAndAddCue(
            mixxx::CueType::HotCue, 0, FramePos(1000), FramePos());
    cue->setLabel(QStringLiteral("start"));
    ASSERT_EQ(save(editor), Save::Saved);
    ASSERT_TRUE(cue->getId().isValid());
    ASSERT_TRUE(m_track->getMusicalTimeline());

    // Keep a reference as a loaded deck would.
    QSignalSpy changes(m_track.get(), &Track::musicalTimelineChanged);
    trackCollectionManager()->purgeTracks({TrackRef::fromFilePath(m_path, m_track->getId())});
    EXPECT_FALSE(m_track->getId().isValid());
    EXPECT_FALSE(m_track->getMusicalTimeline());
    EXPECT_FALSE(cue->getId().isValid());
    QCoreApplication::sendPostedEvents(m_track.get(), QEvent::MetaCall);
    EXPECT_EQ(changes.size(), 1);
    ASSERT_EQ(getOrAddTrackByLocation(m_path), m_track);
    EXPECT_TRUE(m_track->getId().isValid());
    EXPECT_TRUE(cue->getId().isValid());
    EXPECT_EQ(scalar("SELECT label FROM cues WHERE hotcue=0").toString(), "start");
    EXPECT_EQ(scalar("SELECT count(*) FROM track_structure").toInt(), 0);
    ASSERT_TRUE(editor.edit(editor.snapshot()->editRevision(), cut(88200)));
    EXPECT_EQ(save(editor), Save::Failed);
}

TEST_F(TimelineEditorTest, ScannerCannotDiscardDuplicateWithFutureDecisions) {
    const auto other = getTestDataDir().filePath("other/local.wav");
    ASSERT_TRUE(getTestDataDir().mkdir("other"));
    ASSERT_TRUE(QFile::copy(m_path, other));
    ASSERT_NO_FATAL_FAILURE(exec("UPDATE track_locations SET fs_deleted=1"));
    auto duplicate = getOrAddTrackByLocation(other);
    ASSERT_TRUE(duplicate);
    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.prepare(
            "INSERT INTO track_structure(track_id,format_version,revision,payload) "
            "VALUES (?,99,5,X'FF')"));
    query.addBindValue(duplicate->getId().toVariant());
    ASSERT_TRUE(query.exec());
    QList<RelocatedTrack> changes;
    bool cancel = false;
    ASSERT_TRUE(internalCollection()->getTrackDAO().detectMovedTracks(&changes, {other}, &cancel));
    EXPECT_TRUE(changes.empty());
    EXPECT_EQ(scalar("SELECT count(*) FROM library").toInt(), 2);
    EXPECT_EQ(scalar("SELECT hex(payload) FROM track_structure").toString(), "FF");
}

TEST_F(TimelineEditorTest, MeterEditsDoNotMoveIntroOutroOrUnlockTheGrid) {
    auto grid = mixxx::Beats::fromConstTempo(
            m_track->getSampleRate(), FramePos(0), mixxx::Bpm(120));
    ASSERT_TRUE(m_track->trySetBeats(grid));
    m_track->setBpmLocked(true);
    m_track->setMainCuePosition(FramePos(512));
    ASSERT_TRUE(m_track->createAndAddCue(
            mixxx::CueType::Intro, Cue::kNoHotCue, FramePos(22050), FramePos()));
    ASSERT_TRUE(m_track->createAndAddCue(
            mixxx::CueType::Outro, Cue::kNoHotCue, FramePos(), FramePos(1102500)));
    auto editor = open();
    const std::vector<Timeline::MeterSection> sections{
            {FramePos(88200), 4, 4, {1, 1, 1, 1}}, {FramePos(176400), 4, 4, {1, 1, 1, 1}, 2}};
    ASSERT_TRUE(editor.setMeter(0, sections));
    ASSERT_TRUE(editor.undo(1));
    ASSERT_TRUE(editor.snapshot()->meter().empty());
    ASSERT_TRUE(editor.redo(2));
    ASSERT_EQ(save(editor), Save::Saved);
    ASSERT_NO_FATAL_FAILURE(reload());
    auto reopened = open();
    ASSERT_TRUE(reopened.snapshot());
    EXPECT_EQ(reopened.snapshot()->meter(), sections);
    EXPECT_EQ(reopened.snapshot()->editRevision(), 3);
    EXPECT_TRUE(m_track->isBpmLocked());
    ASSERT_TRUE(m_track->getBeats());
    EXPECT_EQ(*m_track->getBeats(), *grid);
    EXPECT_EQ(m_track->getMainCuePosition(), FramePos(512));
    const auto intro = m_track->findCueByType(mixxx::CueType::Intro);
    const auto outro = m_track->findCueByType(mixxx::CueType::Outro);
    ASSERT_TRUE(intro && outro);
    EXPECT_EQ(intro->getPosition(), FramePos(22050));
    EXPECT_EQ(outro->getEndPosition(), FramePos(1102500));
}

TEST_F(TimelineEditorTest, BulkVisibilityIsIndependentIdempotentAndAtomic) {
    auto& dao = internalCollection()->getTrackDAO();
    auto other = getOrAddTrackByLocation(getTestDir().filePath("sine-30.wav"));
    ASSERT_TRUE(other && other->getId().isValid());
    const auto id = m_track->getId();
    const auto second = other->getId();
    EXPECT_EQ(dao.timelineVisible(id), false);
    EXPECT_EQ(dao.timelineVisible(second), false);
    EXPECT_FALSE(dao.timelineVisible(TrackId()).has_value());
    auto editor = open();
    ASSERT_TRUE(editor.edit(0, cut(111.25)));
    ASSERT_EQ(save(editor), Save::Saved);
    const auto payload = scalar("SELECT payload FROM track_structure").toByteArray();
    QSignalSpy changes(&dao, &TrackDAO::timelineVisibilityChanged);
    EXPECT_FALSE(dao.setTimelineVisible({id, TrackId()}, true));
    EXPECT_EQ(dao.timelineVisible(id), false);
    EXPECT_TRUE(changes.empty());
    ASSERT_TRUE(dao.setTimelineVisible({id, second, id}, true));
    EXPECT_EQ(dao.timelineVisible(id), true);
    EXPECT_EQ(dao.timelineVisible(second), true);
    ASSERT_EQ(changes.size(), 1);
    ASSERT_TRUE(dao.setTimelineVisible({id, second}, true));
    EXPECT_EQ(changes.size(), 1);
    ASSERT_NO_FATAL_FAILURE(exec(QString(
            "CREATE TEMP TRIGGER ignore_visibility "
            "BEFORE DELETE ON track_structure_visible "
            "WHEN old.track_id=%1 BEGIN SELECT RAISE(IGNORE); END")
                    .arg(second.toString())));
    EXPECT_FALSE(dao.setTimelineVisible({id, second}, false));
    EXPECT_EQ(changes.size(), 1);
    EXPECT_EQ(dao.timelineVisible(id), true);
    EXPECT_EQ(dao.timelineVisible(second), true);
    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER ignore_visibility"));
    ASSERT_TRUE(dao.setTimelineVisible({second, id}, false));
    EXPECT_EQ(changes.size(), 2);
    EXPECT_EQ(dao.timelineVisible(id), false);
    EXPECT_EQ(dao.timelineVisible(second), false);
    EXPECT_FALSE(m_track->isDirty());
    EXPECT_EQ(scalar("SELECT payload FROM track_structure").toByteArray(), payload);
    EXPECT_EQ(scalar("SELECT revision FROM track_structure").toInt(), 1);
}

TEST_F(TimelineEditorTest, SameRoleEdgesCanMoveFreelyWithoutCrossingOrMovingCuts) {
    auto editor = open();
    const auto a = QUuid::createUuid();
    const auto b = QUuid::createUuid();
    const auto c = QUuid::createUuid();
    const auto edge = Timeline::Kind::SectionEdge;
    const auto manual = Timeline::Source::Manual;
    ASSERT_TRUE(editor.edit(0, {a, FramePos(100), edge, manual, "Groove"}));
    ASSERT_TRUE(editor.edit(1, {b, FramePos(300), edge, manual, "Groove"}));
    ASSERT_TRUE(editor.edit(2, {c, FramePos(200), Timeline::Kind::PlayableCut, manual, {}}));
    EXPECT_FALSE(editor.move(2, a, FramePos(201), "Groove"));
    EXPECT_FALSE(editor.move(3, a, FramePos(300), "Groove"));
    EXPECT_FALSE(editor.move(3, b, FramePos(50), "Build"));
    EXPECT_FALSE(editor.move(3, a, FramePos(301), "Groove"));
    ASSERT_TRUE(editor.move(3, a, FramePos(251.25), "Groove"));
    const auto moved = editor.snapshot();
    ASSERT_EQ(moved->points().size(), 3u);
    EXPECT_EQ(moved->points()[0].id, c);
    EXPECT_EQ(moved->points()[0].frame, FramePos(200));
    EXPECT_EQ(moved->points()[1].id, a);
    EXPECT_EQ(moved->points()[1].frame, FramePos(251.25));
    EXPECT_EQ(moved->points()[2].id, b);
    ASSERT_TRUE(editor.remove(4, b));
    ASSERT_EQ(editor.snapshot()->points().size(), 2u);
    ASSERT_EQ(editor.snapshot()->dismissals().size(), 1u);
    EXPECT_GT(editor.snapshot()->dismissals().front().start, FramePos(251.25));
    ASSERT_TRUE(editor.undo(5));
    EXPECT_TRUE(editor.snapshot()->dismissals().empty());
    EXPECT_EQ(editor.snapshot()->points(), moved->points());
    ASSERT_EQ(save(editor), Save::Saved);
    ASSERT_NO_FATAL_FAILURE(reload());
    const auto reopened = open();
    ASSERT_EQ(reopened.status(), Editor::Status::Ready);
    ASSERT_TRUE(reopened.snapshot());
    EXPECT_EQ(reopened.snapshot()->points(), moved->points());
}

TEST_F(TimelineEditorTest, RemovingAnEdgeAtZeroProtectsOnlyItsOwnIntentAndInterval) {
    auto editor = open();
    auto first = cut(0);
    auto second = cut(8);
    auto other = cut(0);
    other.kind = Timeline::Kind::SectionEdge;
    ASSERT_TRUE(editor.edit(0, first));
    ASSERT_TRUE(editor.edit(1, second));
    ASSERT_TRUE(editor.edit(2, other));
    ASSERT_TRUE(editor.remove(3, first.id));
    const auto state = editor.snapshot();
    ASSERT_EQ(state->dismissals().size(), 1u);
    EXPECT_EQ(state->dismissals().front().start, FramePos(0));
    EXPECT_EQ(state->dismissals().front().end, FramePos(4));
    EXPECT_EQ(state->points().front(), other);
    EXPECT_EQ(state->points().back(), second);
    EXPECT_FALSE(editor.remove(4, first.id));
    auto restored = cut(3.9);
    restored.source = Timeline::Source::Imported;
    EXPECT_FALSE(editor.edit(4, restored));
    restored.frame = FramePos(4);
    EXPECT_TRUE(editor.edit(4, restored));
}

TEST_F(TimelineEditorTest, SuggestionsStayPrivateAndReviewIsUndoableAcrossRescans) {
    auto editor = open();
    const auto original = editor.snapshot();
    const auto rate = original->identity().rate.value();
    auto edge = [](double at) {
        return Timeline::Point{QUuid::createUuid(),
                FramePos(at),
                Timeline::Kind::SectionEdge,
                Timeline::Source::Generated,
                QStringLiteral("Breakdown")};
    };
    auto first = edge(2.0 * rate);
    auto next = edge(3.0 * rate);
    auto nearbyEdge = edge(2.1 * rate);
    ASSERT_EQ(editor.preview({first, next})->points().size(), 2);
    EXPECT_FALSE(editor.modified());
    EXPECT_FALSE(editor.canUndo());
    EXPECT_EQ(m_track->getMusicalTimeline(), original);
    ASSERT_TRUE(editor.review(0, first, Editor::Decision::Accept));
    EXPECT_FALSE(editor.review(0, next, Editor::Decision::Dismiss));
    EXPECT_FALSE(editor.review(1, first, Editor::Decision::Dismiss));
    EXPECT_FALSE(editor.review(1, nearbyEdge, Editor::Decision::Accept));
    ASSERT_EQ(editor.snapshot()->points().size(), 1);
    EXPECT_EQ(editor.snapshot()->points().front().source, Timeline::Source::Accepted);
    ASSERT_TRUE(editor.review(1, next, Editor::Decision::Dismiss));
    EXPECT_FALSE(editor.review(2, next, Editor::Decision::Accept));
    EXPECT_EQ(editor.snapshot()->points().size(), 1);
    EXPECT_EQ(editor.snapshot()->dismissals().size(), 1);
    ASSERT_TRUE(editor.undo(2));
    EXPECT_EQ(editor.preview({first, nearbyEdge, next})->points().size(), 2);
    ASSERT_TRUE(editor.redo(3));
    EXPECT_EQ(editor.preview({first, nearbyEdge, next})->points().size(), 1);
    ASSERT_TRUE(editor.move(4, first.id, FramePos(1.0 * rate), QStringLiteral("New role")));
    EXPECT_EQ(editor.preview({first, next})->points().size(), 1);
    ASSERT_EQ(save(editor), Save::Saved);
    reload();
    auto fresh = open();
    auto shifted = edge(3.1 * rate);
    const auto repeated = fresh.preview({first, shifted, next});
    ASSERT_TRUE(repeated);
    ASSERT_EQ(repeated->points().size(), 1);
    EXPECT_EQ(repeated->points().front().role, QStringLiteral("New role"));
    EXPECT_EQ(repeated->points().front().source, Timeline::Source::Manual);
    EXPECT_FALSE(fresh.modified());
}

TEST_F(TimelineEditorTest, SuggestionsCannotReplaceManualEdgesOrAlterPlayableCuts) {
    auto editor = open();
    auto cue = cut(10);
    auto manual = cut(120);
    manual.kind = Timeline::Kind::SectionEdge;
    ASSERT_TRUE(editor.edit(0, cue));
    ASSERT_TRUE(editor.edit(1, manual));
    const auto before = editor.snapshot();
    auto candidate = manual;
    candidate.source = Timeline::Source::Generated;
    candidate.frame = FramePos(500);
    EXPECT_FALSE(editor.review(2, candidate, Editor::Decision::Accept));
    candidate.id = QUuid::createUuid();
    EXPECT_FALSE(editor.review(2, candidate, Editor::Decision::Dismiss));
    EXPECT_FALSE(editor.review(2, cue, Editor::Decision::Accept));
    EXPECT_FALSE(editor.review(2, manual, Editor::Decision::Accept));
    EXPECT_EQ(editor.snapshot(), before);
    ASSERT_EQ(editor.preview({candidate})->points().size(), 2);
    EXPECT_EQ(editor.snapshot()->points().front(), cue);
    EXPECT_EQ(editor.snapshot()->points().back(), manual);
}

TEST_F(TimelineEditorTest, ReviewedBarOriginsTakePriorityOverInferredMeter) {
    using Grid = mixxx::TimelineReader::Grid;
    auto editor = open();
    ASSERT_TRUE(editor.snapshot());
    const auto rate = editor.snapshot()->identity().rate.value();
    std::vector<FramePos> beats;
    for (int i = 0; i < 16; ++i) {
        beats.emplace_back(i * rate / 2.0);
    }
    const Grid unmarked(*editor.snapshot(), beats);
    EXPECT_EQ(unmarked.unit, Grid::Unit::Pulse);
    EXPECT_EQ(unmarked.seconds.size(), beats.size());
    Timeline::MeterSection section{beats[2], 4, 4, {1, 1, 1, 1}};
    ASSERT_TRUE(editor.setMeter(0, {section}));
    const Grid marked(*editor.snapshot(), beats);
    EXPECT_EQ(marked.unit, Grid::Unit::FourBeatBar);
    EXPECT_EQ(marked.seconds, (std::vector<double>{1, 3, 5, 7}));
    section.firstBarPulses = 2;
    ASSERT_TRUE(editor.setMeter(1, {section}));
    const Grid pickup(*editor.snapshot(), beats);
    EXPECT_EQ(pickup.unit, Grid::Unit::Bar);
    EXPECT_EQ(pickup.seconds, (std::vector<double>{1, 2, 4, 6}));
}

TEST_F(TimelineEditorTest, SupersededAudioReadCannotPublishAndPeaksKeepTheSourceIdentity) {
    mixxx::TimelineReader reader;
    QEventLoop wait;
    bool stale = false;
    bool current = false;
    reader.start(
            &wait, m_path, mixxx::TimelineReader::Request::Phrases, [&](auto) {
                stale = true;
            });
    reader.start(&wait, m_path, mixxx::TimelineReader::Request::Waveform, [&](auto result) {
        EXPECT_EQ(result.source, m_source);
        EXPECT_TRUE(result.source.isCurrent(m_path));
        EXPECT_FALSE(result.peaks.empty());
        EXPECT_TRUE(result.boundaries.empty());
        EXPECT_FALSE(result.meter);
        EXPECT_LE(result.peaks.size(), 16384u);
        EXPECT_TRUE(std::any_of(result.peaks.begin(),
                result.peaks.end(),
                [](float value) { return value > 0.1f; }));
        EXPECT_EQ(QThread::currentThread(), wait.thread());
        current = true;
        wait.quit();
    });
    QTimer::singleShot(5000, &wait, &QEventLoop::quit);
    wait.exec();
    EXPECT_FALSE(stale);
    EXPECT_TRUE(current);
    std::atomic_bool cancelled{true};
    std::vector<float> peaks;
    EXPECT_FALSE(Source::read(m_path, &peaks, &cancelled).isCurrent(m_path));
    EXPECT_TRUE(peaks.empty());
}

TEST_F(TimelineEditorTest, OverviewDisconnectsOutsideDeckGroupsWithoutMissingControls) {
    auto editor = open();
    ASSERT_TRUE(editor.snapshot());
    ASSERT_TRUE(editor.edit(0, cut(100)));
    ASSERT_EQ(save(editor), Save::Saved);
    const auto id = m_track->getId().toVariant().toDouble();
    const QString deck = QStringLiteral("[Channel2]");
    ControlObject visible(ConfigKey(deck, "timeline_visible"));
    ControlObject track(ConfigKey(deck, "timeline_track_id"));
    ControlObject focus(ConfigKey(deck, "phrase_selected"));
    track.set(id);
    visible.set(1);
    int paints = 0;
    mixxx::TimelineOverview view;
    auto bind = [&](const QString& group) {
        view.setGroup(group, [&] { ++paints; });
    };
    view.setTrack(m_track);
    bind(deck);
    EXPECT_EQ(paints, 1);
    {
        LogCaptureGuard logCapture;
        bind(QStringLiteral("[PreviewDeck1]"));
        bind(QStringLiteral("[Sampler16]"));
        bind(QString());
    }
    EXPECT_EQ(paints, 2);
    focus.set(1);
    EXPECT_EQ(paints, 2);
    const QString sampler = QStringLiteral("[Sampler1]");
    ControlObject otherVisible(ConfigKey(sampler, "timeline_visible"));
    ControlObject otherTrack(ConfigKey(sampler, "timeline_track_id"));
    ControlObject otherFocus(ConfigKey(sampler, "phrase_selected"));
    otherVisible.set(1);
    otherTrack.set(id);
    bind(sampler);
    EXPECT_EQ(paints, 2);
    bind(deck);
    EXPECT_EQ(paints, 3);
    otherFocus.set(2);
    EXPECT_EQ(paints, 3);
    focus.set(0);
    EXPECT_EQ(paints, 4);
}

TEST_F(TimelineEditorTest, OverviewRejectsOtherDeckDataAndUpdatesOnPublication) {
    const QString group("[Channel1]");
    ControlObject visible(ConfigKey(group, "timeline_visible"));
    ControlObject id(ConfigKey(group, "timeline_track_id"));
    ControlObject selected(ConfigKey(group, "phrase_selected"));
    auto editor = open();
    const auto end = editor.snapshot()->identity().end;
    const auto edge = QUuid::createUuid();
    ASSERT_TRUE(editor.edit(0,
            {edge,
                    end * 0.25,
                    Timeline::Kind::SectionEdge,
                    Timeline::Source::Manual,
                    "Drop"}));
    ASSERT_EQ(save(editor), Save::Saved);
    int paints = 0;
    mixxx::TimelineOverview view;
    view.setGroup(group, [&] { ++paints; });
    view.setTrack(m_track);
    auto render = [&view] {
        QImage canvas(401, 64, QImage::Format_ARGB32);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        view.paint(&painter, canvas.size(), Qt::Horizontal);
        painter.end();
        return canvas;
    };
    EXPECT_EQ(render().pixelColor(100, 40).alpha(), 0);
    visible.set(1);
    EXPECT_EQ(render().pixelColor(100, 40).alpha(), 0);
    id.set(m_track->getId().toVariant().toDouble());
    EXPECT_GT(render().pixelColor(100, 40).blue(), 220);
    selected.set(1);
    EXPECT_EQ(render().pixelColor(100, 40), QColor(Qt::white));
    ASSERT_TRUE(editor.move(1, edge, end * 0.5, "Drop"));
    EXPECT_EQ(render().pixelColor(100, 40), QColor(Qt::white));
    ASSERT_EQ(save(editor), Save::Saved);
    EXPECT_EQ(render().pixelColor(100, 40).alpha(), 0);
    EXPECT_EQ(render().pixelColor(200, 40), QColor(Qt::white));
    id.set(0);
    EXPECT_EQ(render().pixelColor(200, 40).alpha(), 0);
    id.set(m_track->getId().toVariant().toDouble());
    visible.set(0);
    EXPECT_EQ(render().pixelColor(200, 40).alpha(), 0);
    visible.set(1);
    view.setTrack({});
    EXPECT_EQ(render().pixelColor(200, 40).alpha(), 0);
    const auto prior = paints;
    selected.set(0);
    EXPECT_EQ(paints, prior);
    EXPECT_GE(paints, 7);
}

class TimelineRestartTest : public MixxxTest, SoundSourceProviderRegistration {
  protected:
    void exercise(const QString& path, const QString& id, QString* pWrittenId) {
        MixxxDb database(config(), false);
        mixxx::DbConnectionPooler pool(database.connectionPool());
        const auto connection = mixxx::DbConnectionPooled(pool);
        ASSERT_TRUE(MixxxDb::initDatabaseSchema(connection));
        CoverArtCache::createInstance();
        DateFormatChangedBroadcaster::createInstance();
        const auto cleanup = qScopeGuard([] {
            CoverArtCache::destroy();
            DateFormatChangedBroadcaster::destroy();
        });
        ControlObject notation(mixxx::library::prefs::kKeyNotationConfigKey);
        TrackCollectionManager manager(nullptr, config(), pool, [](Track* track) { delete track; });
        auto track = pWrittenId ? manager.getOrAddTrack(TrackRef::fromFilePath(path))
                                : manager.getTrackById(TrackId(QVariant(id.toInt())));
        ASSERT_TRUE(track);
        ASSERT_TRUE(track->getId().isValid());
        auto& dao = manager.internalCollection()->getTrackDAO();
        auto editor = dao.openTimeline(track.get(), Source::read(path));
        ASSERT_EQ(editor.status(), Editor::Status::Ready);
        if (pWrittenId) {
            *pWrittenId = track->getId().toString();
            ASSERT_TRUE(dao.setTimelineVisible({track->getId()}, true));
            track->setMainCuePosition(FramePos(2560));
            track->setBpmLocked(true);
            auto first = cut(11025.25);
            first.source = Timeline::Source::Accepted;
            ASSERT_TRUE(editor.edit(0, first));
            const auto second = cut(22050);
            ASSERT_TRUE(editor.edit(1, second));
            ASSERT_TRUE(editor.dismiss(2,
                    {second.id,
                            second.kind,
                            FramePos(22049),
                            FramePos(22051)}));
            ASSERT_EQ(manager.saveTrack(track, &editor), Save::Saved);
            QSqlQuery query(connection);
            ASSERT_TRUE(query.exec("DELETE FROM track_analysis"));
            ASSERT_TRUE(query.exec(
                    "CREATE TEMP TRIGGER fail_save BEFORE UPDATE ON track_structure "
                    "BEGIN SELECT RAISE(FAIL,'refused update'); END"));
            track->setMainCuePosition(FramePos(555));
            ASSERT_TRUE(editor.edit(3, cut(4000)));
            EXPECT_EQ(manager.saveTrack(track, &editor), Save::Failed);
            EXPECT_TRUE(editor.modified());
            EXPECT_TRUE(track->isDirty());
            track->markClean();
            return;
        }
        EXPECT_EQ(track->getLocation(), path);
        EXPECT_EQ(dao.timelineVisible(track->getId()), true);
        EXPECT_TRUE(track->isBpmLocked());
        EXPECT_EQ(track->getMainCuePosition(), FramePos(2560));
        const auto state = track->getMusicalTimeline();
        ASSERT_TRUE(state);
        EXPECT_EQ(state->editRevision(), 3);
        ASSERT_EQ(state->points().size(), 1u);
        EXPECT_EQ(state->points().front().source, Timeline::Source::Accepted);
        EXPECT_EQ(state->points().front().frame, FramePos(11025.25));
        ASSERT_EQ(state->dismissals().size(), 1u);
        auto imported = cut(22050);
        imported.source = Timeline::Source::Imported;
        EXPECT_FALSE(editor.edit(3, imported));
    }
};

TEST_F(TimelineRestartTest, ReopenAfterFailedEditAndCacheRemoval) {
    const auto database = getTestDataDir().filePath("mixxxdb.sqlite");
    const auto saved = qEnvironmentVariable("MIXXX_TEST_EDIT_COPY");
    if (!saved.isEmpty()) {
        ASSERT_TRUE(QFile::copy(saved, database));
        exercise(qEnvironmentVariable("MIXXX_TEST_EDIT_AUDIO"),
                qEnvironmentVariable("MIXXX_TEST_EDIT_ID"),
                nullptr);
        return;
    }
    const auto path = getTestDataDir().filePath("reopen.wav");
    ASSERT_TRUE(QFile::copy(getTestDir().filePath("sine-30.wav"), path));
    QString id;
    ASSERT_NO_FATAL_FAILURE(exercise(path, {}, &id));
    ASSERT_FALSE(id.isEmpty());
    ASSERT_FALSE(QFileInfo::exists(database + "-wal"));
    const auto report = getTestDataDir().filePath("reopen.json");
    QProcess reader;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("MIXXX_TEST_EDIT_COPY", database);
    env.insert("MIXXX_TEST_EDIT_AUDIO", path);
    env.insert("MIXXX_TEST_EDIT_ID", id);
    env.remove("GTEST_OUTPUT");
    reader.setProcessEnvironment(env);
    reader.setProcessChannelMode(QProcess::MergedChannels);
    reader.start(QCoreApplication::applicationFilePath(),
            {"--gtest_filter=TimelineRestartTest.ReopenAfterFailedEditAndCacheRemoval",
                    "--gtest_output=json:" + report});
    ASSERT_TRUE(reader.waitForFinished(25000));
    const auto output = reader.readAll();
    ASSERT_EQ(reader.exitStatus(), QProcess::NormalExit) << output.constData();
    ASSERT_EQ(reader.exitCode(), 0) << output.constData();
    QFile results(report);
    ASSERT_TRUE(results.open(QIODevice::ReadOnly));
    const auto summary = QJsonDocument::fromJson(results.readAll()).object();
    EXPECT_EQ(summary.value("tests").toInt(-1), 1);
    EXPECT_EQ(summary.value("disabled").toInt(-1), 0);
    EXPECT_EQ(summary.value("failures").toInt(-1), 0);
    EXPECT_EQ(summary.value("skipped").toInt(), 0);
}

TEST_F(TimelineRestartTest, Schema40CompatibilityAndBackupRestoreLeaveDecisionsIntact) {
    const auto path = getTestDataDir().filePath("mixxxdb.sqlite");
    const QString backup = path + ".backup";
    const QString archive = path + ".archive";
    {
        MixxxDb database(config(), false);
        mixxx::DbConnectionPooler pool(database.connectionPool());
        const auto connection = mixxx::DbConnectionPooled(pool);
        ASSERT_TRUE(MixxxDb::initDatabaseSchema(connection, 40));
        QSqlQuery query(connection);
        ASSERT_TRUE(query.exec("INSERT INTO library(id,bpm_lock,cuepoint) VALUES (17,1,123)"));
    }
    ASSERT_FALSE(QFileInfo::exists(path + "-wal"));
    ASSERT_TRUE(QFile::copy(path, backup));
    {
        MixxxDb database(config(), false);
        mixxx::DbConnectionPooler pool(database.connectionPool());
        const auto connection = mixxx::DbConnectionPooled(pool);
        ASSERT_TRUE(MixxxDb::initDatabaseSchema(connection));
        QSqlQuery query(connection);
        ASSERT_TRUE(query.exec(
                "INSERT INTO track_structure(track_id,format_version,revision,payload) "
                "VALUES (17,999,1,X'FF')"));
        SchemaManager schema(connection);
        EXPECT_EQ(schema.upgradeToSchemaVersion(40, MixxxDb::kDefaultSchemaFile),
                SchemaManager::Result::NewerVersionBackwardsCompatible);
        EXPECT_EQ(schema.readCurrentVersion(), MixxxDb::kRequiredSchemaVersion);
        ASSERT_TRUE(MixxxDb::initDatabaseSchema(connection));
        ASSERT_TRUE(query.exec("SELECT hex(payload) FROM track_structure WHERE track_id=17"));
        ASSERT_TRUE(query.next());
        EXPECT_EQ(query.value(0).toString(), "FF");
    }
    ASSERT_FALSE(QFileInfo::exists(path + "-wal"));
    ASSERT_TRUE(QFile::rename(path, archive));
    ASSERT_TRUE(QFile::copy(backup, path));
    MixxxDb restored(config(), false);
    mixxx::DbConnectionPooler pool(restored.connectionPool());
    const auto connection = mixxx::DbConnectionPooled(pool);
    EXPECT_EQ(SchemaManager(connection).readCurrentVersion(), 40);
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(connection));
    QSqlQuery query(connection);
    ASSERT_TRUE(query.exec(
            "SELECT bpm_lock,cuepoint,(SELECT count(*) FROM track_structure) "
            "FROM library WHERE id=17"));
    ASSERT_TRUE(query.next());
    EXPECT_TRUE(query.value(0).toBool());
    EXPECT_EQ(query.value(1).toInt(), 123);
    EXPECT_EQ(query.value(2).toInt(), 0);
}

} // namespace
