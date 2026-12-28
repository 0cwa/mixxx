#include <gtest/gtest.h>

#include <QDialog>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <memory>
#include <vector>

#include "control/controlobject.h"
#include "coreservices.h"
#include "library/dlgmusicaltimeline.h"
#include "library/library.h"
#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "qml/qmllibraryproxy.h"
#include "qml/qmltrackproxy.h"
#include "qml/qmlwaveformoverview.h"
#include "test/mixxxtest.h"
#include "track/beats.h"
#include "track/track.h"
#include "util/cmdlineargs.h"
#include "util/versionstore.h"
#include "widget/woverview.h"
#include "widget/wtrackmenu.h"

namespace {

class RejectFileDialogs final : public QObject {
  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            if (auto* dialog = qobject_cast<QFileDialog*>(watched)) {
                QTimer::singleShot(0, dialog, &QDialog::reject);
            }
        }
        return false;
    }
};

void writeTestProfile(const QString& settingsPath) {
    auto settings = UserSettingsPointer(new UserSettings(settingsPath + "mixxx.cfg"));
    settings->setValue(ConfigKey("[Config]", "Version"), VersionStore::FUTURE_UNSTABLE);
    settings->save();

    QFile soundConfig(settingsPath + "soundconfig.xml");
    ASSERT_TRUE(soundConfig.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ASSERT_GT(soundConfig.write("<SoundManagerConfig api=\"None\"/>\n"), 0);
}

class QmlLibraryProxyTest : public MixxxTest {
  protected:
    void SetUp() override {
        m_previousArgs = CmdlineArgs::Instance();
        ASSERT_TRUE(m_profile.isValid());

        const QString settingsPath = m_profile.path() + QLatin1Char('/');
        writeTestProfile(settingsPath);

        CmdlineArgs::Instance().setSettingsPath(settingsPath);
        CmdlineArgs args;
        args.setSettingsPath(settingsPath);

        m_rejectFileDialogs = std::make_unique<RejectFileDialogs>();
        application()->installEventFilter(m_rejectFileDialogs.get());
        m_coreServices = std::make_shared<mixxx::CoreServices>(args, application());
        m_coreServices->initialize();
        application()->removeEventFilter(m_rejectFileDialogs.get());

        m_proxy = std::make_unique<mixxx::qml::QmlLibraryProxy>();
    }

    void TearDown() override {
        m_proxy.reset();
        m_coreServices.reset();
        if (m_rejectFileDialogs) {
            application()->removeEventFilter(m_rejectFileDialogs.get());
            m_rejectFileDialogs.reset();
        }
        CmdlineArgs::Instance() = m_previousArgs;
    }

    PlayerManager* playerManager() const {
        return m_coreServices->getPlayerManager().get();
    }

    void setDeckControl(const QString& key, double value) {
        const ConfigKey configKey(QStringLiteral("[Channel1]"), key);
        if (!ControlObject::exists(configKey)) {
            m_testControls.emplace_back(std::make_unique<ControlObject>(configKey));
        }
        ControlObject::set(configKey, value);
    }

    std::unique_ptr<mixxx::qml::QmlLibraryProxy> m_proxy;

  private:
    QTemporaryDir m_profile;
    CmdlineArgs m_previousArgs;
    std::unique_ptr<RejectFileDialogs> m_rejectFileDialogs;
    std::shared_ptr<mixxx::CoreServices> m_coreServices;
    std::vector<std::unique_ptr<ControlObject>> m_testControls;
};

TEST_F(QmlLibraryProxyTest, LegacyAndQmlOverviewUseTheSameFrameAndRespectVisibility) {
    using Timeline = mixxx::MusicalTimeline;
    auto* manager = m_proxy->get()->trackCollectionManager();
    const auto path = getTestDataDir().filePath(QStringLiteral("overview.wav"));
    ASSERT_TRUE(QFile::copy(getTestDir().filePath(QStringLiteral("sine-30.wav")), path));
    auto track = manager->getOrAddTrack(TrackRef::fromFilePath(path));
    ASSERT_TRUE(track && track->getId().isValid());
    auto& dao = manager->internalCollection()->getTrackDAO();
    auto editor = dao.openTimeline(track.get(), mixxx::TimelineSource::read(path));
    ASSERT_TRUE(editor.snapshot());
    const auto end = editor.snapshot()->identity().end;
    ASSERT_TRUE(editor.edit(0,
            {QUuid::createUuid(),
                    end * 0.25,
                    Timeline::Kind::SectionEdge,
                    Timeline::Source::Manual,
                    "Break"}));
    ASSERT_TRUE(editor.edit(1,
            {QUuid::createUuid(),
                    end * 0.75,
                    Timeline::Kind::PlayableCut,
                    Timeline::Source::Manual,
                    {}}));
    ASSERT_EQ(manager->saveTrack(track, &editor), TrackCollectionManager::SaveTrackResult::Saved);
    const QString group("[Channel1]");
    auto* visible = ControlObject::getControl(group, "timeline_visible");
    auto* id = ControlObject::getControl(group, "timeline_track_id");
    ASSERT_TRUE(visible && id);
    mixxx::qml::QmlTrackProxy proxy(track);
    WOverview legacy(group, playerManager(), config());
    legacy.initWithTrack(track);
    mixxx::qml::QmlWaveformOverview qml;
    qml.setGroup(group);
    qml.setTrack(&proxy);
    id->setAndConfirm(track->getId().toVariant().toDouble());
    for (const auto width : {801, 181, 801}) {
        legacy.resize(width, 80);
        qml.setWidth(width);
        qml.setHeight(80);
        const auto paint = [&](bool quick) {
            QImage image(width, 80, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            if (quick) {
                QPainter painter(&image);
                qml.paint(&painter);
            } else {
                legacy.render(&image);
            }
            return image;
        };
        for (const auto quick : {false, true}) {
            visible->setAndConfirm(0);
            const auto hidden = paint(quick);
            visible->setAndConfirm(1);
            const auto shown = paint(quick);
            const auto section = (width - 1) / 4;
            const auto cut = 3 * section;
            EXPECT_GT(shown.pixelColor(section, 60).blue(), 210);
            EXPECT_GT(shown.pixelColor(cut, 12).red(), 210);
            EXPECT_NE(shown.pixel(section, 60), hidden.pixel(section, 60));
            EXPECT_NE(shown.pixel(cut, 12), hidden.pixel(cut, 12));
            EXPECT_EQ(shown.pixel(section, 35), hidden.pixel(section, 35));
            EXPECT_EQ(shown.pixel(cut + 2, 12), hidden.pixel(cut + 2, 12));
            visible->setAndConfirm(0);
            EXPECT_EQ(paint(quick), hidden);
        }
    }
    id->setAndConfirm(0);
}

TEST_F(QmlLibraryProxyTest, PrepareAndReopenFromBothLibrarySurfaces) {
    auto* library = m_proxy->get();
    ASSERT_TRUE(library);
    auto* manager = library->trackCollectionManager();
    const auto path = getTestDataDir().filePath(QStringLiteral("prepared.wav"));
    ASSERT_TRUE(QFile::copy(getTestDir().filePath(QStringLiteral("sine-30.wav")), path));
    auto track = manager->getOrAddTrack(TrackRef::fromFilePath(path));
    ASSERT_TRUE(track && track->getId().isValid());
    auto& dao = manager->internalCollection()->getTrackDAO();
    mixxx::qml::QmlTrackProxy trackProxy(track);
    QWidget parent;
    WTrackMenu menu(&parent, config(), library, WTrackMenu::Feature::Properties);
    menu.loadTrack(track, QStringLiteral("[Channel1]"));
    menu.updateMenus();
    auto* prepare = menu.findChild<QAction*>("prepareTimeline");
    auto* show = menu.findChild<QAction*>("showTimeline");
    auto* hide = menu.findChild<QAction*>("hideTimeline");
    ASSERT_TRUE(prepare && show && hide && prepare->isEnabled());
    show->trigger();
    EXPECT_EQ(dao.timelineVisible(track->getId()), true);
    m_proxy->setTimelineVisible(&trackProxy, false);
    EXPECT_EQ(dao.timelineVisible(track->getId()), false);
    const auto playing = ControlObject::get(ConfigKey("[Channel1]", "play"));
    const auto position = ControlObject::get(ConfigKey("[Channel1]", "playposition"));
    QWindow window;
    window.show();
    auto open = [&](bool qml) -> DlgMusicalTimeline* {
        if (qml) {
            m_proxy->prepareTimeline(&trackProxy, &window);
        } else {
            prepare->trigger();
        }
        const auto widgets = QApplication::topLevelWidgets();
        for (auto* widget : widgets) {
            auto* dialog = qobject_cast<DlgMusicalTimeline*>(widget);
            if (dialog && dialog->isVisible()) {
                auto* frame = dialog->findChild<QDoubleSpinBox*>("frame");
                if (frame && QTest::qWaitFor([frame] { return frame->isEnabled(); }, 5000)) {
                    return dialog;
                }
            }
        }
        return nullptr;
    };
    for (bool qml : {false, true}) {
        auto* dialog = open(qml);
        ASSERT_TRUE(dialog);
        auto* role = dialog->findChild<QLineEdit*>("role");
        auto* frame = dialog->findChild<QDoubleSpinBox*>("frame");
        auto* list = dialog->findChild<QTreeWidget*>("events");
        ASSERT_TRUE(role && frame && list);
        EXPECT_EQ(list->topLevelItemCount(), qml ? 1 : 0);
        role->setText(QStringLiteral("Groove"));
        frame->setValue(qml ? 25000.25 : 12000.25);
        QTest::mouseClick(dialog->findChild<QPushButton*>("split"), Qt::LeftButton);
        QTest::mouseClick(dialog->findChild<QPushButton*>("later"), Qt::LeftButton);
        EXPECT_EQ(frame->value(), qml ? 25001.25 : 12001.25);
        QPointer<DlgMusicalTimeline> pending = dialog;
        QTest::mouseClick(dialog->findChild<QPushButton*>("saveTimeline"), Qt::LeftButton);
        ASSERT_TRUE(QTest::qWaitFor([&] { return pending.isNull(); }, 5000));
    }
    auto* dialog = open(false);
    ASSERT_TRUE(dialog);
    auto* list = dialog->findChild<QTreeWidget*>("events");
    ASSERT_EQ(list->topLevelItemCount(), 2);
    EXPECT_EQ(list->topLevelItem(0)->text(3), "Groove");
    EXPECT_EQ(list->topLevelItem(1)->text(3), "Groove");
    ASSERT_TRUE(track->getMusicalTimeline());
    ASSERT_EQ(track->getMusicalTimeline()->points().size(), 2u);
    EXPECT_EQ(track->getMusicalTimeline()->points()[0].frame, mixxx::audio::FramePos(12001.25));
    EXPECT_EQ(track->getMusicalTimeline()->points()[1].frame, mixxx::audio::FramePos(25001.25));
    dialog->close();
    QPointer<DlgMusicalTimeline> transient = open(true);
    ASSERT_TRUE(transient);
    EXPECT_EQ(transient->windowHandle()->transientParent(), &window);
    auto* events = transient->findChild<QTreeWidget*>("events");
    events->setCurrentItem(events->topLevelItem(0));
    QTest::mouseClick(transient->findChild<QPushButton*>("remove"), Qt::LeftButton);
    QPointer<QMessageBox> prompt = transient->findChild<QMessageBox*>();
    ASSERT_TRUE(prompt && prompt->isVisible());
    window.close();
    ASSERT_TRUE(QTest::qWaitFor([&] { return transient.isNull() && prompt.isNull(); }, 5000));
    m_proxy->setTimelineVisible(&trackProxy, true);
    EXPECT_EQ(dao.timelineVisible(track->getId()), true);
    hide->trigger();
    EXPECT_EQ(dao.timelineVisible(track->getId()), false);
    EXPECT_EQ(ControlObject::get(ConfigKey("[Channel1]", "play")), playing);
    EXPECT_EQ(ControlObject::get(ConfigKey("[Channel1]", "playposition")), position);
}

TEST_F(QmlLibraryProxyTest, DeckHotcueJumpDirectionMatchesLegacyRules) {
    constexpr auto kSampleRate = mixxx::audio::SampleRate(8000);
    constexpr auto kCuePosition = mixxx::audio::FramePos(10000);
    const QString group = QStringLiteral("[Channel1]");

    auto pTrack = Track::newTemporary();
    pTrack->setAudioProperties(
            mixxx::audio::ChannelCount(2),
            kSampleRate,
            mixxx::audio::Bitrate(),
            mixxx::Duration::fromSeconds(60));
    ASSERT_TRUE(pTrack->trySetBeats(mixxx::Beats::fromConstTempo(
            kSampleRate,
            mixxx::audio::kStartFramePos,
            mixxx::Bpm(48.0))));

    ASSERT_TRUE(pTrack->createAndAddCue(
            mixxx::CueType::HotCue,
            0,
            kCuePosition,
            mixxx::audio::kInvalidFramePos));
    ASSERT_TRUE(pTrack->createAndAddCue(
            mixxx::CueType::Loop,
            1,
            mixxx::audio::FramePos(20000),
            mixxx::audio::FramePos(22000)));
    ASSERT_TRUE(pTrack->createAndAddCue(
            mixxx::CueType::Jump,
            2,
            mixxx::audio::FramePos(22000),
            mixxx::audio::FramePos(20000)));
    ASSERT_TRUE(pTrack->createAndAddCue(
            mixxx::CueType::Jump,
            3,
            mixxx::audio::FramePos(20000),
            mixxx::audio::FramePos(22000)));

    mixxx::qml::QmlTrackProxy trackProxy(pTrack);
    setDeckControl(QStringLiteral("track_samples"), 40000.0);
    setDeckControl(QStringLiteral("quantize"), 0.0);

    setDeckControl(QStringLiteral("playposition"), 0.25);
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Forward,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 1));

    setDeckControl(QStringLiteral("playposition"), 0.75);
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Backward,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 1));

    setDeckControl(QStringLiteral("playposition"), 0.5025);
    setDeckControl(QStringLiteral("quantize"), 1.0);
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Impossible,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 1));

    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Forward,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 2));
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Forward,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 3));
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Backward,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 4));
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Impossible,
            m_proxy->deckHotcueJumpDirection(&trackProxy, group, 0));
    EXPECT_EQ(mixxx::qml::QmlLibraryProxy::JumpDirection::Impossible,
            m_proxy->deckHotcueJumpDirection(nullptr, group, 1));
}

} // namespace
