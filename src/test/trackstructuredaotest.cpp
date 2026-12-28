#include <gtest/gtest.h>

#include <QFile>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include "library/dao/trackstructuredao.h"

namespace mixxx {
namespace {

using ReadStatus = TrackStructureDao::ReadStatus;
using WriteStatus = TrackStructureDao::WriteStatus;

class TrackStructureDaoTest : public testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(m_dir.isValid());
        m_path = m_dir.filePath("library.sqlite");
        m_db = QSqlDatabase::addDatabase("QSQLITE", "trackstructure-write");
        ASSERT_NO_FATAL_FAILURE(open(m_db));
        ASSERT_NO_FATAL_FAILURE(
                exec("CREATE TABLE library (id INTEGER PRIMARY KEY, bpm_lock "
                     "INTEGER)"));
        ASSERT_NO_FATAL_FAILURE(exec("INSERT INTO library VALUES (1, 1)"));

        QFile schema(QStringLiteral(RESOURCE_FOLDER "/schema.xml"));
        ASSERT_TRUE(schema.open(QIODevice::ReadOnly));
        QXmlStreamReader reader(&schema);
        while (!reader.atEnd()) {
            if (reader.readNext() == QXmlStreamReader::StartElement &&
                    reader.name() == QStringLiteral("revision") &&
                    reader.attributes().value("version") == QStringLiteral("41")) {
                break;
            }
        }
        ASSERT_FALSE(reader.atEnd());
        while (reader.readNextStartElement()) {
            if (reader.name() == QStringLiteral("sql")) {
                const auto statements = reader.readElementText().split(';');
                for (const auto& statement : statements) {
                    if (!statement.trimmed().isEmpty()) {
                        ASSERT_NO_FATAL_FAILURE(exec(statement));
                    }
                }
                return;
            }
            reader.skipCurrentElement();
        }
        FAIL() << "Missing timeline schema SQL";
    }

    void TearDown() override {
        m_db = {};
        QSqlDatabase::removeDatabase("trackstructure-write");
        QSqlDatabase::removeDatabase("trackstructure-read");
    }

    void open(QSqlDatabase& db) const {
        db.setDatabaseName(m_path);
        ASSERT_TRUE(db.open()) << db.lastError().text().toStdString();
        QSqlQuery query(db);
        ASSERT_TRUE(query.exec("PRAGMA foreign_keys=ON"));
    }

    void exec(const QString& sql) const {
        QSqlQuery query(m_db);
        ASSERT_TRUE(query.exec(sql)) << query.lastError().text().toStdString();
    }

    const TrackId m_track{QVariant(1)};
    MusicalTimeline::Snapshot initial(const QByteArray& fingerprint = "audio") const {
        return MusicalTimeline::create({m_track,
                fingerprint,
                audio::SampleRate(48000),
                audio::FramePos(9000),
                "grid",
                1});
    }

    QTemporaryDir m_dir;
    QString m_path;
    QSqlDatabase m_db;
};

TEST_F(TrackStructureDaoTest, CopiesDecisionsAcrossConnectionsAndRejectsStaleWrite) {
    const auto start = initial();
    const MusicalTimeline::Point cue{QUuid::createUuid(),
            audio::FramePos(450),
            MusicalTimeline::Kind::PlayableCut,
            MusicalTimeline::Source::Manual,
            {}};
    const auto first = start->edit(0, cue);
    ASSERT_TRUE(first);
    {
        TrackStructureDao writer(m_db);
        auto absent = writer.load(m_track);
        ASSERT_EQ(absent.status(), ReadStatus::Missing);
        ASSERT_EQ(writer.save(absent, *first), WriteStatus::Written);
        EXPECT_EQ(writer.save(absent, *first), WriteStatus::Conflict);
    }
    m_db.close();
    auto other = QSqlDatabase::addDatabase("QSQLITE", "trackstructure-read");
    ASSERT_NO_FATAL_FAILURE(open(other));
    TrackStructureDao reader(other);
    const auto previous = reader.load(m_track);
    ASSERT_EQ(previous.status(), ReadStatus::Found);
    ASSERT_EQ(previous.snapshot()->points(), (std::vector<MusicalTimeline::Point>{cue}));

    auto moved = cue;
    moved.frame = audio::FramePos(500);
    const auto next = previous.snapshot()->edit(1, moved);
    ASSERT_TRUE(next);
    ASSERT_EQ(reader.save(previous, *next), WriteStatus::Written);
    EXPECT_EQ(reader.save(previous, *next), WriteStatus::Conflict);
    const auto fresh = reader.load(m_track);
    ASSERT_EQ(fresh.status(), ReadStatus::Found);
    EXPECT_EQ(fresh.snapshot()->points(), (std::vector<MusicalTimeline::Point>{moved}));
    const auto newAudio = initial("replacement")->edit(0, moved)->edit(1, moved)->edit(2, moved);
    EXPECT_EQ(reader.save(fresh, *newAudio), WriteStatus::Conflict);
}

TEST_F(TrackStructureDaoTest, LeavesUnknownRowsIntactAndRollsBackCallerTransaction) {
    TrackStructureDao dao(m_db);
    ASSERT_TRUE(m_db.transaction());
    ASSERT_EQ(dao.save(dao.load(m_track), *initial()), WriteStatus::Written);
    ASSERT_TRUE(m_db.rollback());
    EXPECT_EQ(dao.load(m_track).status(), ReadStatus::Missing);
    ASSERT_NO_FATAL_FAILURE(exec("INSERT INTO track_structure VALUES (1, 2, 0, x'001122')"));
    auto unknown = dao.load(m_track);
    ASSERT_EQ(unknown.status(), ReadStatus::Unsupported);
    EXPECT_EQ(dao.save(unknown, *initial()), WriteStatus::Conflict);
    QSqlQuery query(m_db);
    ASSERT_TRUE(query.exec("SELECT format_version, hex(payload) FROM track_structure"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 2);
    EXPECT_EQ(query.value(1).toString(), "001122");
    query.finish();
    ASSERT_NO_FATAL_FAILURE(exec("DELETE FROM library WHERE id = 1"));
    EXPECT_EQ(dao.load(m_track).status(), ReadStatus::Missing);
    EXPECT_EQ(dao.save(dao.load(m_track), *initial()), WriteStatus::Conflict);
}

} // namespace
} // namespace mixxx
