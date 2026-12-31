#include <gtest/gtest.h>

#include <QFile>
#include <QSignalSpy>
#include <QTest>
#include <gsl/pointers>

#include "control/controlindicatortimer.h"
#include "database/mixxxdb.h"
#include "effects/effectsmanager.h"
#include "engine/channels/enginedeck.h"
#include "engine/enginebuffer.h"
#include "engine/enginemixer.h"
#include "library/coverartcache.h"
#include "library/library.h"
#include "library/timelineeditor.h"
#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "mixer/basetrackplayer.h"
#include "mixer/deck.h"
#include "mixer/playerinfo.h"
#include "mixer/playermanager.h"
#include "sources/soundsourceproxy.h"
#include "test/mixxxdbtest.h"
#include "test/soundsourceproviderregistration.h"
#include "track/track.h"
#include "util/cmdlineargs.h"
#ifdef __RUBBERBAND__
#include "engine/bufferscalers/rubberbandworkerpool.h"
#endif

namespace {

const QString kTrackLocationTest1 = QStringLiteral("id3-test-data/cover-test-øé~ł€˚-png.mp3");
const QString kTrackLocationTest2 = QStringLiteral("id3-test-data/cover-test-øé~ł€˚-vbr.mp3");

void deleteTrack(Track* pTrack) {
    // Delete track objects directly in unit tests with
    // no main event loop
    delete pTrack;
};

void waitForTrackToBeLoaded(Deck* pDeck) {
    while (!pDeck->getEngineDeck()->getEngineBuffer()->isTrackLoaded()) {
        QTest::qSleep(100); // millis
    }
}

} // namespace

// We can't inherit from LibraryTest because that creates a key_notation control object that is also
// created by the Library object itself. The duplicated CO creation causes a debug assert.
class PlayerManagerTest : public MixxxDbTest, SoundSourceProviderRegistration {
  public:
    PlayerManagerTest()
            : MixxxDbTest(true) {
    }

    void SetUp() override {
        // This setup mirrors coreservices -- it would be nice if we could use coreservices instead
        // but it does a lot of local disk / settings setup.
        auto pChannelHandleFactory = std::make_shared<ChannelHandleFactory>();
        m_pEffectsManager = std::make_shared<EffectsManager>(m_pConfig, pChannelHandleFactory);
        m_pEngine = std::make_shared<EngineMixer>(
                m_pConfig,
                "[Master]",
                m_pEffectsManager.get(),
                pChannelHandleFactory,
                true);
        m_pSoundManager = std::make_shared<SoundManager>(m_pConfig, m_pEngine.get());
        m_pControlIndicatorTimer = std::make_shared<mixxx::ControlIndicatorTimer>(nullptr);
        m_pEngine->registerNonEngineChannelSoundIO(gsl::make_not_null(m_pSoundManager.get()));

        CoverArtCache::createInstance();

        m_pPlayerManager = std::make_shared<PlayerManager>(m_pConfig,
                m_pSoundManager.get(),
                m_pEffectsManager.get(),
                m_pEngine.get());

        m_pPlayerManager->addConfiguredDecks();
        m_pPlayerManager->addSampler();
        PlayerInfo::create();
        m_pEffectsManager->setup();

        const auto dbConnection = mixxx::DbConnectionPooled(dbConnectionPooler());
        if (!MixxxDb::initDatabaseSchema(dbConnection)) {
            exit(1);
        }
        m_pTrackCollectionManager = std::make_unique<TrackCollectionManager>(
                nullptr,
                m_pConfig,
                dbConnectionPooler(),
                deleteTrack);

        m_pRecordingManager = std::make_shared<RecordingManager>(m_pConfig, m_pEngine.get());
        m_pLibrary = std::make_shared<Library>(
                nullptr,
                m_pConfig,
                dbConnectionPooler(),
                m_pTrackCollectionManager.get(),
                m_pPlayerManager.get(),
                m_pRecordingManager.get());

        m_pPlayerManager->bindToLibrary(m_pLibrary.get());
#ifdef __RUBBERBAND__
        RubberBandWorkerPool::createInstance();
#endif
    }

    void TearDown() override {
        CoverArtCache::destroy();
#ifdef __RUBBERBAND__
        RubberBandWorkerPool::destroy();
#endif
    }

    ~PlayerManagerTest() {
        m_pSoundManager.reset();
        m_pPlayerManager.reset();
        PlayerInfo::destroy();
        m_pLibrary.reset();
        m_pRecordingManager.reset();
        m_pEngine.reset();
        m_pEffectsManager.reset();
        m_pTrackCollectionManager.reset();
        m_pControlIndicatorTimer.reset();
    }

  protected:
    TrackPointer getOrAddTrackByLocation(
            const QString& trackLocation) const {
        return m_pTrackCollectionManager->getOrAddTrack(
                TrackRef::fromFilePath(trackLocation));
    }

    std::shared_ptr<EffectsManager> m_pEffectsManager;
    std::shared_ptr<mixxx::ControlIndicatorTimer> m_pControlIndicatorTimer;
    std::shared_ptr<EngineMixer> m_pEngine;
    std::shared_ptr<SoundManager> m_pSoundManager;
    std::shared_ptr<PlayerManager> m_pPlayerManager;
    std::unique_ptr<TrackCollectionManager> m_pTrackCollectionManager;
    std::shared_ptr<RecordingManager> m_pRecordingManager;
    std::shared_ptr<Library> m_pLibrary;
};

TEST_F(PlayerManagerTest, TimelineSelectionIsDeckLocalAndNeverSeeksOrPlays) {
    using Frame = mixxx::audio::FramePos;
    using Timeline = mixxx::MusicalTimeline;
    auto* deck = m_pPlayerManager->getDeck(0);
    auto* other = m_pPlayerManager->getDeck(1);
    const auto path = getTestDataDir().filePath(QStringLiteral("prepared.wav"));
    ASSERT_TRUE(QFile::copy(getTestDir().filePath(QStringLiteral("sine-30.wav")), path));
    auto track = getOrAddTrackByLocation(path);
    ASSERT_TRUE(track && track->getId().isValid());
    ASSERT_TRUE(track->trySetBeats(mixxx::Beats::fromConstTempo(
            track->getSampleRate(), Frame(0), mixxx::Bpm(120))));
    track->setBpmLocked(true);
    track->setMainCuePosition(Frame(0));
    auto& dao = m_pTrackCollectionManager->internalCollection()->getTrackDAO();
    auto source = mixxx::TimelineSource::read(path);
    auto editor = dao.openTimeline(track.get(), source);
    ASSERT_TRUE(editor.snapshot());
    const auto end = editor.snapshot()->identity().end;
    const auto first = QUuid::createUuid();
    const auto second = QUuid::createUuid();
    ASSERT_TRUE(editor.setMeter(0, {{Frame(0), 4, 4, {1, 1, 1, 1}}}));
    ASSERT_TRUE(editor.edit(1,
            {first,
                    end * 0.25,
                    Timeline::Kind::SectionEdge,
                    Timeline::Source::Manual,
                    "Groove"}));
    ASSERT_TRUE(editor.edit(2,
            {second,
                    end * 0.5,
                    Timeline::Kind::SectionEdge,
                    Timeline::Source::Manual,
                    "Groove"}));
    ASSERT_TRUE(editor.edit(3,
            {QUuid::createUuid(),
                    end * 0.375,
                    Timeline::Kind::PlayableCut,
                    Timeline::Source::Manual,
                    {}}));
    ASSERT_EQ(m_pTrackCollectionManager->saveTrack(track, &editor),
            TrackCollectionManager::SaveTrackResult::Saved);
    const auto get = [deck](const QString& name) {
        return ControlObject::get(ConfigKey(deck->getGroup(), name));
    };
    const auto set = [deck](const QString& name, double value) {
        ControlObject::set(ConfigKey(deck->getGroup(), name), value);
    };
    deck->slotLoadTrack(track,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    m_pEngine->process(1024);
    ASSERT_TRUE(QTest::qWaitFor(
            [&] {
                return deck->getEngineDeck()
                        ->getEngineBuffer()
                        ->isTrackLoaded();
            },
            5000));
    EXPECT_EQ(get("timeline_visible"), 0);
    EXPECT_EQ(get("phrase_valid"), 0);
    ASSERT_TRUE(dao.setTimelineVisible({track->getId()}, true));
    ASSERT_TRUE(QTest::qWaitFor([&] { return get("timeline_visible") == 1; }, 5000));
    EXPECT_EQ(get("timeline_track_id"), track->getId().toVariant().toDouble());
    EXPECT_EQ(get("phrase_count"), 2);
    EXPECT_EQ(get("phrase_valid"), 1);
    EXPECT_EQ(get("phrase_selected"), 0);
    for (int i = 0; i < 32; ++i) {
        m_pEngine->process(1024);
    }
    EXPECT_NEAR(get("playposition"), 0.0, 0.00001);
    EXPECT_EQ(get("bar_phase_valid"), 1);
    EXPECT_EQ(get("bar_number"), 1);
    set("playposition", 0.25);
    for (int i = 0; i < 32; ++i) {
        m_pEngine->process(1024);
    }
    EXPECT_NEAR(get("playposition"), 0.25, 0.00001);
    EXPECT_EQ(get("bar_number"), 4);
    EXPECT_EQ(ControlObject::get(ConfigKey(other->getGroup(), "timeline_visible")), 0);
    const auto play = get("play");
    const auto position = get("playposition");
    auto* playControl = ControlObject::getControl(deck->getGroup(), "play");
    auto* positionControl = ControlObject::getControl(deck->getGroup(), "playposition");
    QSignalSpy played(playControl, &ControlObject::valueChanged);
    QSignalSpy moved(positionControl, &ControlObject::valueChanged);
    set("phrase_select_next", 1);
    set("phrase_select_next", 0.5);
    EXPECT_EQ(get("phrase_selected"), 1);
    EXPECT_DOUBLE_EQ(get("phrase_selected_position"), 0.25);
    set("phrase_select_next", 0);
    set("phrase_select_next", 1);
    set("phrase_select_next", 0);
    EXPECT_EQ(get("phrase_selected"), 2);
    EXPECT_DOUBLE_EQ(get("phrase_selected_position"), 0.5);
    set("phrase_select_next", 1);
    set("phrase_select_next", 0);
    EXPECT_EQ(get("phrase_selected"), 2);
    set("phrase_select_prev", 1);
    set("phrase_select_prev", 0);
    EXPECT_EQ(get("phrase_selected"), 1);
    EXPECT_EQ(get("play"), play);
    EXPECT_EQ(get("playposition"), position);
    EXPECT_TRUE(played.isEmpty());
    EXPECT_TRUE(moved.isEmpty());
    EXPECT_EQ(track->getMainCuePosition(), Frame(0));

    auto current = dao.openTimeline(track.get(), source);
    ASSERT_TRUE(current.snapshot());
    ASSERT_TRUE(current.move(4, first, end * 0.125, "Groove"));
    ASSERT_EQ(m_pTrackCollectionManager->saveTrack(track, &current),
            TrackCollectionManager::SaveTrackResult::Saved);
    EXPECT_EQ(get("phrase_selected"), 1);
    EXPECT_DOUBLE_EQ(get("phrase_selected_position"), 0.125);
    ASSERT_TRUE(current.remove(5, first));
    ASSERT_EQ(m_pTrackCollectionManager->saveTrack(track, &current),
            TrackCollectionManager::SaveTrackResult::Saved);
    EXPECT_EQ(get("phrase_count"), 1);
    EXPECT_EQ(get("phrase_selected"), 0);
    EXPECT_EQ(get("phrase_selected_position"), 0);
    set("phrase_select_prev", 1);
    set("phrase_select_prev", 0);
    EXPECT_EQ(get("phrase_selected"), 1);
    EXPECT_DOUBLE_EQ(get("phrase_selected_position"), 0.5);
    set("phrase_selected", 20);
    set("bar_number", 100);
    EXPECT_EQ(get("phrase_selected"), 1);
    EXPECT_EQ(get("bar_number"), 4);
    EXPECT_TRUE(played.isEmpty());
    EXPECT_TRUE(moved.isEmpty());
    ASSERT_TRUE(dao.setTimelineVisible({track->getId()}, false));
    EXPECT_EQ(get("timeline_visible"), 0);
    EXPECT_EQ(get("timeline_track_id"), 0);
    EXPECT_EQ(get("phrase_count"), 0);
    EXPECT_EQ(get("phrase_selected"), 0);
    EXPECT_EQ(get("phrase_selected_position"), 0);
    EXPECT_EQ(get("bar_phase_valid"), 0);
    EXPECT_EQ(get("bar_number"), 0);
    ASSERT_TRUE(dao.setTimelineVisible({track->getId()}, true));
    ASSERT_TRUE(dao.setTimelineVisible({track->getId()}, false));
    QTest::qWait(100);
    EXPECT_EQ(get("timeline_visible"), 0);
    EXPECT_EQ(get("phrase_valid"), 0);
}

TEST_F(PlayerManagerTest, RapidReplacementAndEjectCannotPublishAnOldTimeline) {
    auto* deck = m_pPlayerManager->getDeck(0);
    auto& dao = m_pTrackCollectionManager->internalCollection()->getTrackDAO();
    auto prepared = getOrAddTrackByLocation(getTestDir().filePath(QStringLiteral("sine-30.wav")));
    auto other = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest1));
    ASSERT_TRUE(prepared && other);
    const auto visible = [deck] {
        return ControlObject::get(ConfigKey(deck->getGroup(), "timeline_visible")) > 0;
    };
    auto load = [&](const TrackPointer& track) {
        QSignalSpy loaded(deck, &BaseTrackPlayer::newTrackLoaded);
        deck->slotLoadTrack(track,
#ifdef __STEM__
                mixxx::StemChannelSelection(),
#endif
                false);
        // The test has no real audio callback. Keep driving the engine while
        // waiting for the reader and queued player notification.
        ASSERT_TRUE(QTest::qWaitFor([&] {
            m_pEngine->process(1024);
            return !loaded.isEmpty();
        },
                5000));
        ASSERT_EQ(loaded.constFirst().constFirst().value<TrackPointer>(), track);
        ASSERT_EQ(deck->getLoadedTrack(), track);
        for (int i = 0; i < 8; ++i) {
            QTest::qWait(5);
            m_pEngine->process(1024);
        }
    };
    ASSERT_NO_FATAL_FAILURE(load(prepared));
    // Start the background read and replace the deck before its queued
    // completion has a chance to publish the prepared track.
    ASSERT_TRUE(dao.setTimelineVisible({prepared->getId()}, true));
    ASSERT_FALSE(visible());
    ASSERT_NO_FATAL_FAILURE(load(other));
    EXPECT_FALSE(visible());
    ASSERT_TRUE(QTest::qWaitFor([&] { return deck->getLoadedTrack() == other; }, 5000));
    EXPECT_FALSE(visible());
    ASSERT_TRUE(dao.setTimelineVisible({prepared->getId()}, false));
    ASSERT_NO_FATAL_FAILURE(load(prepared));
    QTest::qWait(kUnreplaceDelay + 1);
    m_pEngine->process(1024);
    ASSERT_TRUE(dao.setTimelineVisible({prepared->getId()}, true));
    ASSERT_FALSE(visible());
    deck->slotEjectTrack(1.0);
    ASSERT_TRUE(QTest::qWaitFor([&] {
        m_pEngine->process(1024);
        return !deck->getLoadedTrack();
    },
            5000));
    EXPECT_FALSE(visible());
    EXPECT_EQ(ControlObject::get(ConfigKey(deck->getGroup(), "phrase_selected")), 0);
    EXPECT_EQ(ControlObject::get(ConfigKey(deck->getGroup(), "bar_phase_valid")), 0);
}

TEST_F(PlayerManagerTest, EjectAfterPrefetchDiscardsPendingChunks) {
    auto* deck = m_pPlayerManager->getDeck(0);
    auto track = getOrAddTrackByLocation(getTestDir().filePath(QStringLiteral("sine-30.wav")));
    ASSERT_TRUE(track);
    auto* buffer = deck->getEngineDeck()->getEngineBuffer();
    QSignalSpy loaded(deck, &BaseTrackPlayer::newTrackLoaded);
    deck->slotLoadTrack(track,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    ASSERT_TRUE(QTest::qWaitFor([&] {
        m_pEngine->process(1024);
        return !loaded.isEmpty();
    },
            5000));
    ASSERT_EQ(loaded.constFirst().constFirst().value<TrackPointer>(), track);
    ASSERT_EQ(deck->getLoadedTrack(), track);
    m_pEngine->process(1024);
    QTest::qWait(50);
    buffer->ejectTrack();
    ASSERT_TRUE(QTest::qWaitFor([&] {
        m_pEngine->process(1024);
        return !deck->getLoadedTrack();
    },
            5000));
    EXPECT_FALSE(buffer->isTrackLoaded());
    EXPECT_EQ(ControlObject::get(ConfigKey(deck->getGroup(), "play")), 0);
}

TEST_F(PlayerManagerTest, UnEjectTest) {
    // Ejecting an empty deck with no previously-recorded ejected track has no effect.
    auto deck1 = m_pPlayerManager->getDeck(0);
    deck1->slotEjectTrack(1.0);
    ASSERT_EQ(nullptr, deck1->getLoadedTrack());

    // Load a track and eject it
    TrackPointer pTrack1 = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest1));
    ASSERT_NE(nullptr, pTrack1);
    TrackId testId1 = pTrack1->getId();
    ASSERT_TRUE(testId1.isValid());
    deck1->slotLoadTrack(pTrack1,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    ASSERT_NE(nullptr, deck1->getLoadedTrack());

    m_pEngine->process(1024);
    waitForTrackToBeLoaded(deck1);
    // make sure eject does not trigger 'unreplace':
    // sleep for longer than 500 ms 'unreplace' period so this is not registered as double-click
    QTest::qSleep(kUnreplaceDelay); // millis
    deck1->slotEjectTrack(1.0);

    // Load another track.
    TrackPointer pTrack2 = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest2));
    ASSERT_NE(nullptr, pTrack2);
    deck1->slotLoadTrack(pTrack2,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);

    // Ejecting in an empty deck loads the last-ejected track.
    auto deck2 = m_pPlayerManager->getDeck(1);
    ASSERT_EQ(nullptr, deck2->getLoadedTrack());
    // make sure eject does not trigger 'unreplace'
    QTest::qSleep(kUnreplaceDelay); // millis
    deck2->slotEjectTrack(2.0);
    ASSERT_NE(nullptr, deck2->getLoadedTrack());
    ASSERT_EQ(testId1, deck2->getLoadedTrack()->getId());
}

// Loading a new track in a deck causes the old one to be ejected.
// That old track can be unejected into a different deck.
TEST_F(PlayerManagerTest, UnEjectReplaceTrackTest) {
    auto deck1 = m_pPlayerManager->getDeck(0);
    // Load a track and the load another one
    TrackPointer pTrack1 = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest1));
    ASSERT_NE(nullptr, pTrack1);
    TrackId testId1 = pTrack1->getId();
    ASSERT_TRUE(testId1.isValid());
    deck1->slotLoadTrack(pTrack1,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    ASSERT_NE(nullptr, deck1->getLoadedTrack());

    m_pEngine->process(1024);
    waitForTrackToBeLoaded(deck1);

    // Load another track, replacing the first, causing it to be unloaded.
    TrackPointer pTrack2 = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest2));
    ASSERT_NE(nullptr, pTrack2);
    deck1->slotLoadTrack(pTrack2,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    m_pEngine->process(1024);
    waitForTrackToBeLoaded(deck1);

    // Ejecting in an empty deck loads the last-ejected track.
    auto deck2 = m_pPlayerManager->getDeck(1);
    ASSERT_EQ(nullptr, deck2->getLoadedTrack());
    // make sure eject does not trigger 'unreplace'
    QTest::qSleep(kUnreplaceDelay);
    deck2->slotEjectTrack(1.0);
    ASSERT_NE(nullptr, deck2->getLoadedTrack());
    ASSERT_EQ(testId1, deck2->getLoadedTrack()->getId());
}

TEST_F(PlayerManagerTest, UnEjectInvalidTrackIdTest) {
    // Save an invalid trackid in playermanager.
    auto pTrack = Track::newDummy(
            getTestDir().filePath(kTrackLocationTest1), TrackId(QVariant(10)));
    ASSERT_NE(nullptr, pTrack);
    m_pPlayerManager->slotSaveEjectedTrack(pTrack);
    auto deck1 = m_pPlayerManager->getDeck(0);
    // Does nothing -- no crash.
    // make sure eject does not trigger 'unreplace'
    QTest::qSleep(kUnreplaceDelay);
    deck1->slotEjectTrack(1.0);
    ASSERT_EQ(nullptr, deck1->getLoadedTrack());
}

TEST_F(PlayerManagerTest, UnReplaceTest) {
    // Trigger eject twice within 500 ms to undo track replacement
    auto deck1 = m_pPlayerManager->getDeck(0);
    // Load a track
    TrackPointer pTrack1 = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest1));
    ASSERT_NE(nullptr, pTrack1);
    TrackId testId1 = pTrack1->getId();
    ASSERT_TRUE(testId1.isValid());
    deck1->slotLoadTrack(pTrack1,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    m_pEngine->process(1024);
    waitForTrackToBeLoaded(deck1);
    ASSERT_NE(nullptr, deck1->getLoadedTrack());

    // Load another track.
    TrackPointer pTrack2 = getOrAddTrackByLocation(getTestDir().filePath(kTrackLocationTest2));
    ASSERT_NE(nullptr, pTrack2);
    deck1->slotLoadTrack(pTrack2,
#ifdef __STEM__
            mixxx::StemChannelSelection(),
#endif
            false);
    m_pEngine->process(1024);
    waitForTrackToBeLoaded(deck1);
    ASSERT_NE(nullptr, deck1->getLoadedTrack());

    // Eject. Make sure eject does not trigger 'unreplace':
    // sleep for longer than 500 ms 'unreplace' period so this is not registered as double-click
    QTest::qSleep(kUnreplaceDelay); // millis
    deck1->slotEjectTrack(1.0);
    ASSERT_EQ(nullptr, deck1->getLoadedTrack());

    // Eject again, assume this is reached faster than 500 ms after first eject
    deck1->slotEjectTrack(1.0);
    // First track should be reloaded
    ASSERT_NE(nullptr, deck1->getLoadedTrack());
    ASSERT_EQ(testId1, deck1->getLoadedTrack()->getId());
}
