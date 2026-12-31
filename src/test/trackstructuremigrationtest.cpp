#include <QSqlQuery>

#include "database/schemamanager.h"
#include "library/dao/settingsdao.h"
#include "library/dao/trackstructuredao.h"
#include "test/mixxxdbtest.h"

namespace mixxx {
namespace {

class TrackStructureMigrationTest : public MixxxDbTest {};

TEST_F(TrackStructureMigrationTest, UpgradesSchema40AndRetainsLockedCue) {
    auto database = dbConnection();
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(database, 40));
    QSqlQuery query(database);
    ASSERT_TRUE(query.exec("INSERT INTO library (id, bpm_lock, cuepoint) VALUES (17, 1, 12345)"));
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(database));
    ASSERT_TRUE(query.exec("SELECT bpm_lock, cuepoint FROM library WHERE id = 17"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 1);
    EXPECT_EQ(query.value(1).toInt(), 12345);
    query.finish();

    const TrackId track(QVariant(17));
    const auto timeline = MusicalTimeline::create({track,
            "source-fingerprint",
            audio::SampleRate(48000),
            audio::FramePos(90000),
            "grid",
            1});
    ASSERT_TRUE(timeline);
    TrackStructureDao store(database);
    auto previous = store.load(track);
    ASSERT_EQ(previous.status(), TrackStructureDao::ReadStatus::Missing);
    ASSERT_EQ(store.save(previous, *timeline), TrackStructureDao::WriteStatus::Written);
    EXPECT_EQ(store.load(track).status(), TrackStructureDao::ReadStatus::Found);
}

enum class HistoricalSchema {
    ActiveLoops41,
    Timeline41,
    Timeline42,
    Combined43,
};

class HistoricalTimelineMigrationTest
        : public MixxxDbTest,
          public testing::WithParamInterface<HistoricalSchema> {};

TEST_P(HistoricalTimelineMigrationTest, ReconcilesBothFeatureHistories) {
    auto database = dbConnection();
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(database, 40));
    QSqlQuery query(database);
    ASSERT_TRUE(query.exec("INSERT INTO library (id, bpm_lock, cuepoint) VALUES (17, 1, 12345)"));
    ASSERT_TRUE(query.exec(
            "INSERT INTO cues (id, track_id, position, length) "
            "VALUES (9, 17, 400, 800)"));
    const auto history = GetParam();
    const bool hasActiveLoops = history == HistoricalSchema::ActiveLoops41 ||
            history == HistoricalSchema::Combined43;
    const bool hasTimeline = history != HistoricalSchema::ActiveLoops41;
    const bool hasVisibility = history == HistoricalSchema::Timeline42 ||
            history == HistoricalSchema::Combined43;
    const int version = history == HistoricalSchema::Combined43 ? 43
            : history == HistoricalSchema::Timeline42           ? 42
                                                                : 41;
    if (hasActiveLoops) {
        ASSERT_TRUE(query.exec(
                "ALTER TABLE cues ADD COLUMN active_loop INTEGER DEFAULT 0 NOT NULL"));
        ASSERT_TRUE(query.exec("UPDATE cues SET active_loop = 1 WHERE id = 9"));
    }
    const TrackId track(QVariant(17));
    const auto timeline = MusicalTimeline::create({track,
            "source-fingerprint",
            audio::SampleRate(48000),
            audio::FramePos(90000),
            "grid",
            1});
    ASSERT_TRUE(timeline);
    TrackStructureDao store(database);
    QByteArray originalPayload;
    if (hasTimeline) {
        ASSERT_TRUE(query.exec(
                "CREATE TABLE track_structure ("
                "track_id INTEGER PRIMARY KEY REFERENCES library(id) ON DELETE CASCADE,"
                "format_version INTEGER NOT NULL,"
                "revision INTEGER NOT NULL CHECK (revision >= 0),"
                "payload BLOB NOT NULL)"));
        ASSERT_EQ(store.save(store.load(track), *timeline),
                TrackStructureDao::WriteStatus::Written);
        ASSERT_TRUE(query.exec("SELECT payload FROM track_structure WHERE track_id = 17"));
        ASSERT_TRUE(query.next());
        originalPayload = query.value(0).toByteArray();
        ASSERT_FALSE(originalPayload.isEmpty());
        query.finish();
    }
    if (hasVisibility) {
        ASSERT_TRUE(query.exec(
                "CREATE TABLE track_structure_visible ("
                "track_id INTEGER PRIMARY KEY REFERENCES library(id) ON DELETE CASCADE)"));
        ASSERT_TRUE(query.exec("INSERT INTO track_structure_visible VALUES (17)"));
    }
    const SettingsDAO settings(database);
    ASSERT_TRUE(settings.setValue("mixxx.schema.version", version));
    ASSERT_TRUE(settings.setValue("mixxx.schema.last_used_version", version));
    ASSERT_TRUE(settings.setValue("mixxx.schema.min_compatible_version", 3));
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(database));
    EXPECT_EQ(SchemaManager(database).readCurrentVersion(), MixxxDb::kRequiredSchemaVersion);
    EXPECT_EQ(SchemaManager(database).readLastUsedVersion(), MixxxDb::kRequiredSchemaVersion);
    ASSERT_TRUE(query.exec("SELECT position, length, active_loop FROM cues WHERE id = 9"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 400);
    EXPECT_EQ(query.value(1).toInt(), 800);
    EXPECT_EQ(query.value(2).toInt(), hasActiveLoops ? 1 : 0);
    query.finish();
    if (hasTimeline) {
        ASSERT_EQ(store.load(track).status(), TrackStructureDao::ReadStatus::Found);
        ASSERT_TRUE(query.exec("SELECT payload FROM track_structure WHERE track_id = 17"));
        ASSERT_TRUE(query.next());
        EXPECT_EQ(query.value(0).toByteArray(), originalPayload);
        query.finish();
    } else {
        ASSERT_EQ(store.load(track).status(), TrackStructureDao::ReadStatus::Missing);
        ASSERT_EQ(store.save(store.load(track), *timeline),
                TrackStructureDao::WriteStatus::Written);
    }
    ASSERT_TRUE(query.exec("SELECT COUNT(*) FROM track_structure_visible WHERE track_id = 17"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), hasVisibility ? 1 : 0);
    query.finish();

    ASSERT_TRUE(query.exec("UPDATE cues SET active_loop = 1 WHERE id = 9"));
    ASSERT_TRUE(query.exec("INSERT OR IGNORE INTO track_structure_visible VALUES (17)"));
    ASSERT_TRUE(MixxxDb::initDatabaseSchema(database));
    ASSERT_TRUE(query.exec("SELECT active_loop FROM cues WHERE id = 9"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 1);
    query.finish();
    ASSERT_EQ(store.load(track).status(), TrackStructureDao::ReadStatus::Found);
    ASSERT_TRUE(query.exec("SELECT COUNT(*) FROM track_structure_visible WHERE track_id = 17"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 1);
}

INSTANTIATE_TEST_SUITE_P(BranchHistories,
        HistoricalTimelineMigrationTest,
        testing::Values(HistoricalSchema::ActiveLoops41,
                HistoricalSchema::Timeline41,
                HistoricalSchema::Timeline42,
                HistoricalSchema::Combined43));

} // namespace
} // namespace mixxx
