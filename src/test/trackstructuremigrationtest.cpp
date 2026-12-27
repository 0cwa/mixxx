#include <QSqlQuery>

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

} // namespace
} // namespace mixxx
