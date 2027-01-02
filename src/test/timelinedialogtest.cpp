#include <QCheckBox>
#include <QComboBox>
#include <QDataStream>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QSqlQuery>
#include <QTest>
#include <QTreeWidget>
#include <algorithm>
#include <cmath>
#include <numbers>

#include "control/controlpushbutton.h"
#include "controllers/keyboard/keyboardeventfilter.h"
#include "library/dlgmusicaltimeline.h"
#include "test/librarytest.h"
#include "track/track.h"

namespace {
using Frame = mixxx::audio::FramePos;
using Timeline = mixxx::MusicalTimeline;

class TimelineDialogTest : public LibraryTest {
  protected:
    void SetUp() override {
        path = getTestDataDir().filePath(QStringLiteral("fixture.wav"));
        ASSERT_TRUE(QFile::copy(getTestDir().filePath(QStringLiteral("sine-30.wav")), path));
        track = getOrAddTrackByLocation(path);
        ASSERT_TRUE(track && track->getId().isValid());
        ASSERT_TRUE(track->trySetBeats(mixxx::Beats::fromConstTempo(
                track->getSampleRate(), Frame(0), mixxx::Bpm(120))));
        track->setMainCuePosition(Frame(1337));
        track->setBpmLocked(true);
        ASSERT_EQ(trackCollectionManager()->saveTrack(track),
                TrackCollectionManager::SaveTrackResult::Saved);
        ASSERT_NO_FATAL_FAILURE(open());
    }

    void openArrangement() {
        dialog.reset();
        track.reset();
        path = getTestDataDir().filePath(QStringLiteral("arrangement.wav"));
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        QDataStream out(&file);
        out.setByteOrder(QDataStream::LittleEndian);
        constexpr int kRate = 22050;
        constexpr int kLength = kRate * 80 * 2;
        constexpr double kTau = 2 * std::numbers::pi;
        out.writeRawData("RIFF", 4);
        out << quint32(kLength + 36);
        out.writeRawData("WAVEfmt ", 8);
        out << quint32(16) << quint16(1) << quint16(1) << quint32(kRate)
            << quint32(kRate * 2) << quint16(2) << quint16(16);
        out.writeRawData("data", 4);
        out << quint32(kLength);
        for (const int interval : {0, 5, 7, 0}) {
            const auto root = 55.0 * std::exp2(interval / 12.0);
            QByteArray bar;
            QDataStream pcm(&bar, QIODevice::WriteOnly);
            pcm.setByteOrder(QDataStream::LittleEndian);
            for (int beat = 0; beat < 4; ++beat) {
                for (int i = 0; i < kRate / 2; ++i) {
                    const double time = double(i) / kRate;
                    const auto kick = (beat ? 0.16 : 0.25) * std::exp(-30 * time) *
                            std::sin(kTau * (48 * time + 2 * (1 - std::exp(-40 * time))));
                    const auto bass = 0.16 * std::exp(-4 * time) * std::sin(kTau * root * time);
                    double chord = 0;
                    for (int offset : {12, 16, 19}) {
                        chord += std::sin(kTau * root * std::exp2(offset / 12.0) * time);
                    }
                    chord *= (interval ? 0.07 : 0.0245) *
                            (1 - std::exp(-70 * time)) * std::exp(-2 * time);
                    const auto hat = 0.075 * std::exp(-90 * time) * std::sin(kTau * 3389 * time);
                    const auto fade = std::min({1.0, i / 32.0, (kRate / 2 - 1 - i) / 32.0});
                    pcm << static_cast<qint16>(32767 * fade * (kick + bass + chord + hat));
                }
            }
            const auto section = bar.repeated(interval == 5 ? 16 : 8);
            ASSERT_EQ(file.write(section), section.size());
        }
        file.close();
        track = getOrAddTrackByLocation(path);
        ASSERT_TRUE(track && track->getId().isValid());
        ASSERT_TRUE(track->trySetBeats(mixxx::Beats::fromConstTempo(
                track->getSampleRate(), Frame(0), mixxx::Bpm(120))));
        track->setMainCuePosition(Frame(1337));
        track->setBpmLocked(true);
        ASSERT_EQ(trackCollectionManager()->saveTrack(track),
                TrackCollectionManager::SaveTrackResult::Saved);
        ASSERT_NO_FATAL_FAILURE(open());
    }

    void detect() {
        ASSERT_NO_FATAL_FAILURE(click("detectPhrases"));
        ASSERT_TRUE(QTest::qWaitFor([this] { return frame->isEnabled(); }, 10000))
                << status->text().toStdString();
    }

    void open() {
        dialog = std::make_unique<DlgMusicalTimeline>(trackCollectionManager(), track);
        dialog->show();
        dialog->activateWindow();
        strip = dialog->findChild<QWidget*>("timelineStrip");
        list = dialog->findChild<QTreeWidget*>("events");
        frame = dialog->findChild<QDoubleSpinBox*>("frame");
        snap = dialog->findChild<QComboBox*>("snap");
        role = dialog->findChild<QLineEdit*>("role");
        status = dialog->findChild<QLabel*>("timelineStatus");
        ASSERT_TRUE(frame && list && strip && snap && role && status);
        ASSERT_TRUE(QTest::qWaitFor([this] { return frame->isEnabled(); }, 5000))
                << status->text().toStdString();
    }

    void click(const char* name) {
        auto* button = dialog->findChild<QPushButton*>(name);
        ASSERT_TRUE(button && button->isVisible() && button->isEnabled()) << name;
        QTest::mouseClick(button, Qt::LeftButton);
    }

    void confirm(QMessageBox::StandardButton choice, const char* action = "remove") {
        ASSERT_NO_FATAL_FAILURE(click(action));
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        ASSERT_TRUE(box && box->button(choice));
        QTest::mouseClick(box->button(choice), Qt::LeftButton);
    }

    void save() {
        QSignalSpy finished(dialog.get(), &QDialog::accepted);
        ASSERT_NO_FATAL_FAILURE(click("saveTimeline"));
        ASSERT_TRUE(!finished.empty() || finished.wait(5000)) << status->text().toStdString();
        EXPECT_EQ(finished.size(), 1);
    }

    void reload() {
        const auto id = track->getId();
        dialog.reset();
        track.reset();
        ASSERT_TRUE(GlobalTrackCacheLocker().isEmpty());
        track = trackCollectionManager()->getTrackById(id);
        ASSERT_TRUE(track);
        ASSERT_NO_FATAL_FAILURE(open());
    }

    void exec(const QString& sql) {
        QSqlQuery query(dbConnection());
        ASSERT_TRUE(query.exec(sql));
    }

    QString path;
    TrackPointer track;
    std::unique_ptr<DlgMusicalTimeline> dialog;
    QTreeWidget* list{nullptr};
    QWidget* strip{nullptr};
    QDoubleSpinBox* frame{nullptr};
    QComboBox* snap{nullptr};
    QLineEdit* role{nullptr};
    QLabel* status{nullptr};
};

TEST_F(TimelineDialogTest, SplitNudgeMergeUndoAndReopenPreserveTheLockedGridAndCue) {
    ASSERT_TRUE(track->getMusicalTimeline());
    const auto original = track->getMusicalTimeline();
    const auto rate = track->getSampleRate().value();
    snap->setCurrentIndex(1);
    frame->setValue(rate - 3);
    dialog->findChild<QSpinBox*>("firstBar")->setValue(2);
    ASSERT_NO_FATAL_FAILURE(click("origin"));
    ASSERT_EQ(list->topLevelItemCount(), 1);
    EXPECT_EQ(frame->value(), rate);
    EXPECT_EQ(list->topLevelItem(0)->text(1), "1");
    snap->setCurrentIndex(0);
    frame->setValue(2 * rate + 0.125);
    role->setFocus();
    QTest::keyClicks(role, "Groove");
    ASSERT_NO_FATAL_FAILURE(click("split"));
    frame->setValue(9 * rate);
    ASSERT_NO_FATAL_FAILURE(click("split"));
    ASSERT_EQ(list->topLevelItemCount(), 3);
    ASSERT_NO_FATAL_FAILURE(click("split"));
    EXPECT_EQ(list->topLevelItemCount(), 3);
    EXPECT_EQ(list->topLevelItem(1)->text(3), "Groove");
    EXPECT_EQ(list->topLevelItem(2)->text(3), "Groove");
    strip->setFocus();
    QTest::keyClick(strip, Qt::Key_Right);
    EXPECT_EQ(frame->value(), 9 * rate + 1);
    ASSERT_NO_FATAL_FAILURE(confirm(QMessageBox::No));
    EXPECT_EQ(list->topLevelItemCount(), 3);
    ASSERT_NO_FATAL_FAILURE(confirm(QMessageBox::Yes));
    ASSERT_EQ(list->topLevelItemCount(), 2);
    ASSERT_NO_FATAL_FAILURE(click("undo"));
    ASSERT_EQ(list->topLevelItemCount(), 3);
    ASSERT_NO_FATAL_FAILURE(click("redo"));
    ASSERT_EQ(list->topLevelItemCount(), 2);
    ASSERT_NO_FATAL_FAILURE(click("undo"));
    ASSERT_EQ(list->topLevelItemCount(), 3);
    frame->setValue(12 * rate);
    ASSERT_NO_FATAL_FAILURE(click("cut"));
    ASSERT_EQ(list->topLevelItemCount(), 4);
    EXPECT_EQ(track->getMusicalTimeline(), original);
    const auto image = qEnvironmentVariable("MIXXX_TEST_TIMELINE_IMAGE");
    if (!image.isEmpty()) {
        ASSERT_TRUE(dialog->grab().save(image));
    }
    ASSERT_NO_FATAL_FAILURE(save());
    ASSERT_NO_FATAL_FAILURE(reload());
    ASSERT_EQ(list->topLevelItemCount(), 4);
    const auto state = track->getMusicalTimeline();
    ASSERT_TRUE(state);
    ASSERT_EQ(state->meter().size(), 1u);
    EXPECT_EQ(state->meter()[0].origin, Frame(rate));
    EXPECT_EQ(state->meter()[0].firstBarPulses, 2u);
    ASSERT_EQ(state->points().size(), 3u);
    EXPECT_EQ(state->points()[0].frame, Frame(2 * rate + 0.125));
    EXPECT_EQ(state->points()[1].frame, Frame(9 * rate + 1));
    EXPECT_EQ(state->points()[2].frame, Frame(12 * rate));
    EXPECT_EQ(state->points()[2].kind, Timeline::Kind::PlayableCut);
    EXPECT_TRUE(state->dismissals().empty());
    EXPECT_TRUE(track->isBpmLocked());
    EXPECT_EQ(track->getMainCuePosition(), Frame(1337));
}

TEST_F(TimelineDialogTest, DragScreensNeighborsAndGrabLossThenCancelDiscardsEverything) {
    const auto root = track->getMusicalTimeline();
    const auto end = root->identity().end.value();
    frame->setValue(end / 4);
    ASSERT_NO_FATAL_FAILURE(click("split"));
    frame->setValue(end / 2);
    ASSERT_NO_FATAL_FAILURE(click("split"));
    const auto at = [this](double fraction) {
        return QPoint(qRound((strip->width() - 1) * fraction), strip->height() * 3 / 4);
    };
    auto drag = [&](double from, double to, bool lost) {
        QTest::mousePress(strip, Qt::LeftButton, Qt::NoModifier, at(from));
        QTest::mouseMove(strip, at(to));
        if (lost) {
            QEvent event(QEvent::UngrabMouse);
            QApplication::sendEvent(strip, &event);
        }
        QTest::mouseRelease(strip, Qt::LeftButton, Qt::NoModifier, at(to));
    };
    drag(0.25, 0.75, false);
    EXPECT_EQ(frame->value(), end / 4);
    drag(0.25, 0.35, true);
    EXPECT_EQ(frame->value(), end / 4);
    drag(0.25, -0.02, false);
    EXPECT_EQ(frame->value(), end / 4);
    drag(0.25, 0.35, false);
    EXPECT_NEAR(frame->value(), end * at(0.35).x() / (strip->width() - 1), 0.000001);
    ASSERT_EQ(list->topLevelItemCount(), 2);
    dialog->findChild<QSlider*>("zoom")->setValue(4);
    strip->setFocus();
    QTest::keyClick(strip, Qt::Key_Z, Qt::ControlModifier);
    ASSERT_TRUE(QTest::qWaitFor([&] { return frame->value() == end / 4; }, 1000));
    ASSERT_NO_FATAL_FAILURE(click("cancelTimeline"));
    EXPECT_FALSE(dialog->isVisible());
    EXPECT_EQ(track->getMusicalTimeline(), root);
    ASSERT_NO_FATAL_FAILURE(reload());
    EXPECT_EQ(list->topLevelItemCount(), 0);
    EXPECT_EQ(track->getMainCuePosition(), Frame(1337));
}

TEST_F(TimelineDialogTest, DeckShortcutsDoNotConsumeEditorKeys) {
    ControlPushButton play(ConfigKey("[Channel1]", "play"));
    ControlPushButton back(ConfigKey("[PreviewDeck1]", "back"));
    KeyboardEventFilter shortcuts(config(), QLocale(QStringLiteral("en_US")));
    shortcuts.setEnabled(true);
    application()->installEventFilter(&shortcuts);
    frame->setValue(12000);
    ASSERT_NO_FATAL_FAILURE(click("cut"));
    strip->setFocus();
    ASSERT_TRUE(QTest::qWaitFor([this] { return strip->hasFocus(); }));
    QSignalSpy played(&play, &ControlObject::valueChanged);
    QSignalSpy moved(&back, &ControlObject::valueChanged);
    QTest::keyClick(strip, Qt::Key_D);
    QTest::keyClick(strip, Qt::Key_Left, Qt::AltModifier);
    EXPECT_EQ(frame->value(), 11999);
    EXPECT_TRUE(played.isEmpty());
    EXPECT_TRUE(moved.isEmpty());
}

TEST_F(TimelineDialogTest, GridReplacementOffersToReloadBeforeSnappingOrSaving) {
    frame->setValue(12345);
    ASSERT_NO_FATAL_FAILURE(click("cut"));
    ASSERT_NO_FATAL_FAILURE(click("remove"));
    auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    ASSERT_TRUE(question);
    track->setBpmLocked(false);
    ASSERT_TRUE(track->trySetBeats(mixxx::Beats::fromConstTempo(
            track->getSampleRate(), Frame(2345), mixxx::Bpm(120))));
    const auto warning = status->text();
    QTest::mouseClick(question->button(QMessageBox::Yes), Qt::LeftButton);
    EXPECT_EQ(status->text(), warning);
    EXPECT_FALSE(frame->isEnabled());
    EXPECT_FALSE(dialog->findChild<QPushButton*>("saveTimeline")->isEnabled());
    EXPECT_TRUE(status->font().bold());
    for (auto choice : {QMessageBox::Cancel, QMessageBox::Discard}) {
        EXPECT_EQ(list->topLevelItemCount(), 1);
        ASSERT_NO_FATAL_FAILURE(confirm(choice, "reloadTimeline"));
    }
    ASSERT_TRUE(QTest::qWaitFor([this] { return frame->isEnabled(); }, 5000))
            << status->text().toStdString();
    EXPECT_EQ(list->topLevelItemCount(), 0);
    snap->setCurrentIndex(1);
    frame->setValue(2346);
    ASSERT_NO_FATAL_FAILURE(click("cut"));
    EXPECT_EQ(frame->value(), 2345);
    ASSERT_NO_FATAL_FAILURE(save());
    ASSERT_EQ(track->getMusicalTimeline()->points().size(), 1u);
    EXPECT_EQ(track->getMusicalTimeline()->points()[0].frame, Frame(2345));
}

TEST_F(TimelineDialogTest, RefusedWriteKeepsTheDraftForRetry) {
    ASSERT_NO_FATAL_FAILURE(click("cut"));
    ASSERT_NO_FATAL_FAILURE(exec(
            "CREATE TEMP TRIGGER refuse_edit BEFORE INSERT ON track_structure "
            "BEGIN SELECT RAISE(IGNORE); END"));
    ASSERT_NO_FATAL_FAILURE(click("saveTimeline"));
    ASSERT_TRUE(QTest::qWaitFor([this] { return frame->isEnabled(); }, 5000));
    EXPECT_TRUE(dialog->isVisible());
    EXPECT_TRUE(track->getMusicalTimeline()->points().empty());
    EXPECT_EQ(list->topLevelItemCount(), 1);
    ASSERT_NO_FATAL_FAILURE(exec("DROP TRIGGER refuse_edit"));
    QSignalSpy accepted(dialog.get(), &QDialog::accepted);
    strip->setFocus();
    QTest::keyClick(strip, Qt::Key_S, Qt::ControlModifier);
    ASSERT_TRUE(!accepted.empty() || accepted.wait(5000)) << status->text().toStdString();
    ASSERT_NO_FATAL_FAILURE(reload());
    EXPECT_EQ(list->topLevelItemCount(), 1);
}

TEST_F(TimelineDialogTest, ChangedSourceCannotCommitOrDismissTheDraft) {
    ASSERT_NO_FATAL_FAILURE(click("cut"));
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadWrite));
    ASSERT_TRUE(file.seek(file.size() / 2));
    const auto offset = file.pos();
    const auto sample = file.read(1);
    ASSERT_EQ(sample.size(), 1);
    ASSERT_TRUE(file.seek(offset));
    ASSERT_EQ(file.write(QByteArray(1, static_cast<char>(sample[0] ^ 0x7f))), 1);
    file.close();
    ASSERT_NO_FATAL_FAILURE(click("saveTimeline"));
    ASSERT_TRUE(QTest::qWaitFor([this] { return frame->isEnabled(); }, 5000));
    EXPECT_TRUE(dialog->isVisible());
    EXPECT_TRUE(track->getMusicalTimeline()->points().empty());
    EXPECT_EQ(list->topLevelItemCount(), 1);
    QSqlQuery query(dbConnection());
    ASSERT_TRUE(query.exec("SELECT count(*) FROM track_structure"));
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0).toInt(), 0);
}

TEST_F(TimelineDialogTest, ShortPickupLeavesRoomForBarOneAndEnterDoesNotCommit) {
    const auto rate = track->getSampleRate().value();
    frame->setFocus();
    frame->selectAll();
    QTest::keyClicks(frame, QString::number(rate / 2));
    QTest::keyClick(frame, Qt::Key_Return);
    EXPECT_EQ(frame->value(), rate / 2);
    ASSERT_NO_FATAL_FAILURE(click("origin"));
    QImage stripImage(strip->size(), QImage::Format_ARGB32);
    stripImage.fill(Qt::transparent);
    strip->render(&stripImage);
    const auto firstBar = qRound((strip->width() - 1) / 60.0);
    ASSERT_GT(firstBar, 8);
    int before = 0;
    int barOne = 0;
    const auto background = QColor(20, 28, 38);
    for (int y = 1; y < 18; ++y) {
        for (int x = 2; x < firstBar - 1; ++x) {
            before += stripImage.pixelColor(x, y) != background;
        }
        for (int x = firstBar + 3; x < firstBar + 13; ++x) {
            barOne += stripImage.pixelColor(x, y) != background;
        }
    }
    EXPECT_EQ(before, 0);
    EXPECT_GT(barOne, 0);
    role->setFocus();
    QTest::keyClicks(role, "Break");
    QTest::keyClick(role, Qt::Key_Return);
    EXPECT_TRUE(dialog->isVisible());
    EXPECT_TRUE(frame->isEnabled());
    EXPECT_TRUE(track->getMusicalTimeline()->meter().empty());
}

TEST_F(TimelineDialogTest, CompoundGroupingResetAndClearAreIndependentOfCueMarkers) {
    const auto rate = track->getSampleRate().value();
    auto* meter = dialog->findChild<QComboBox*>("meter");
    auto* restart = dialog->findChild<QCheckBox*>("restart");
    ASSERT_TRUE(meter && restart);
    frame->setValue(rate);
    meter->setCurrentIndex(2);
    ASSERT_NO_FATAL_FAILURE(click("origin"));
    frame->setValue(7 * rate);
    meter->setCurrentIndex(3);
    restart->setChecked(true);
    ASSERT_NO_FATAL_FAILURE(click("origin"));
    EXPECT_EQ(list->topLevelItemCount(), 2);
    EXPECT_EQ(list->currentItem()->text(1), "1");
    ASSERT_NO_FATAL_FAILURE(click("clearOrigin"));
    EXPECT_EQ(list->topLevelItemCount(), 1);
    ASSERT_NO_FATAL_FAILURE(click("undo"));
    ASSERT_NO_FATAL_FAILURE(save());
    ASSERT_NO_FATAL_FAILURE(reload());
    const auto& sections = track->getMusicalTimeline()->meter();
    ASSERT_EQ(sections.size(), 2u);
    EXPECT_EQ(sections[0].groups, (std::vector<uint32_t>{3, 3}));
    EXPECT_EQ(sections[1].groups, (std::vector<uint32_t>{2, 2, 3}));
    EXPECT_TRUE(sections[1].restartNumbering);
    EXPECT_EQ(track->getMainCuePosition(), Frame(1337));
}

TEST_F(TimelineDialogTest, OfflineDetectorNeverAppliesUnreviewedSectionsOrMovesTheGrid) {
    auto* detectButton = dialog->findChild<QPushButton*>("detectPhrases");
    ASSERT_TRUE(detectButton);
    if (!mixxx::PhraseModel::embedded().valid()) {
        EXPECT_FALSE(detectButton->isVisible());
        ASSERT_NO_FATAL_FAILURE(click("split"));
        ASSERT_NO_FATAL_FAILURE(save());
        EXPECT_EQ(track->getMusicalTimeline()->points().size(), 1);
        return;
    }
    ASSERT_NO_FATAL_FAILURE(openArrangement());
    const auto original = track->getMusicalTimeline();
    const auto beats = track->getBeats();
    const int rate = track->getSampleRate().value();
    ASSERT_NO_FATAL_FAILURE(detect());
    ASSERT_FALSE(status->font().bold()) << status->text().toStdString();
    EXPECT_EQ(track->getMusicalTimeline(), original);
    EXPECT_FALSE(dialog->findChild<QPushButton*>("saveTimeline")->isEnabled());
    EXPECT_FALSE(dialog->findChild<QPushButton*>("applyPoint")->isEnabled());
    EXPECT_FALSE(dialog->findChild<QPushButton*>("remove")->isEnabled());
    if (mixxx::PhraseModel::embedded().layout() == mixxx::PhraseModel::Layout::Context) {
        // A local checkpoint need not predict the bundled model's cuts or
        // meter. Only an explicitly accepted change may reach the library.
        if (list->topLevelItemCount() > 0) {
            const auto position = frame->value();
            ASSERT_NO_FATAL_FAILURE(click("acceptSuggestion"));
            EXPECT_EQ(track->getMusicalTimeline(), original);
            ASSERT_NO_FATAL_FAILURE(save());
            const auto state = track->getMusicalTimeline();
            ASSERT_TRUE(state);
            ASSERT_EQ(state->points().size(), 1);
            EXPECT_EQ(state->points().front().source, Timeline::Source::Accepted);
            EXPECT_NEAR(state->points().front().frame.value(), position, 1.0);
            EXPECT_TRUE(state->meter().empty());
        } else {
            EXPECT_FALSE(dialog->findChild<QPushButton*>("acceptSuggestion")->isVisible());
        }
        EXPECT_EQ(track->getBeats(), beats);
        EXPECT_TRUE(track->isBpmLocked());
        EXPECT_EQ(track->getMainCuePosition(), Frame(1337));
        return;
    }
    ASSERT_EQ(list->topLevelItemCount(), 3) << status->text().toStdString();
    EXPECT_NEAR(frame->value(), 16.0 * rate, 0.15 * rate);
    auto* pattern = dialog->findChild<QPushButton*>("usePattern");
    ASSERT_TRUE(pattern && pattern->isVisible());
    EXPECT_TRUE(QTest::qWaitFor(
            [pattern] {
                return pattern->width() >= pattern->sizeHint().width();
            },
            1000));
    const auto screenshot = qEnvironmentVariable("MIXXX_TEST_PHRASE_IMAGE");
    if (!screenshot.isEmpty()) {
        ASSERT_TRUE(dialog->grab().save(screenshot));
    }
    role->setText(QStringLiteral("My drop"));
    ASSERT_NO_FATAL_FAILURE(click("acceptSuggestion"));
    EXPECT_NEAR(frame->value(), 48.0 * rate, 0.15 * rate);
    ASSERT_NO_FATAL_FAILURE(click("dismissSuggestion"));
    ASSERT_EQ(list->topLevelItemCount(), 2);
    ASSERT_NO_FATAL_FAILURE(click("undo"));
    EXPECT_EQ(list->topLevelItemCount(), 3);
    ASSERT_NO_FATAL_FAILURE(click("redo"));
    EXPECT_EQ(list->topLevelItemCount(), 2);
    ASSERT_NO_FATAL_FAILURE(click("usePattern"));
    EXPECT_FALSE(dialog->findChild<QPushButton*>("usePattern")->isVisible());
    EXPECT_EQ(track->getBeats(), beats);
    EXPECT_EQ(track->getMusicalTimeline(), original);
    ASSERT_NO_FATAL_FAILURE(save());
    ASSERT_NO_FATAL_FAILURE(reload());
    const auto state = track->getMusicalTimeline();
    ASSERT_TRUE(state);
    ASSERT_EQ(state->meter().size(), 1);
    EXPECT_EQ(state->meter()[0].pulses, 4);
    EXPECT_EQ(state->meter()[0].denominator, 0);
    EXPECT_TRUE(state->meter()[0].groups.empty());
    EXPECT_EQ(state->meter()[0].origin, Frame(0));
    ASSERT_EQ(state->points().size(), 1);
    EXPECT_EQ(state->points()[0].source, Timeline::Source::Accepted);
    EXPECT_EQ(state->points()[0].role, QStringLiteral("My drop"));
    ASSERT_EQ(state->dismissals().size(), 1);
    EXPECT_TRUE(track->isBpmLocked());
    EXPECT_EQ(track->getMainCuePosition(), Frame(1337));
    ASSERT_NO_FATAL_FAILURE(detect());
    ASSERT_EQ(list->topLevelItemCount(), 3);
    EXPECT_NEAR(frame->value(), 64.0 * rate, 0.15 * rate);
    EXPECT_FALSE(dialog->findChild<QPushButton*>("usePattern")->isVisible());
    ASSERT_NO_FATAL_FAILURE(click("detectPhrases"));
    ASSERT_EQ(list->topLevelItemCount(), 2);
    EXPECT_FALSE(dialog->findChild<QPushButton*>("saveTimeline")->isEnabled());
}

TEST_F(TimelineDialogTest, StoppedAnalysisAndChangedAudioLeaveManualEditsPrivate) {
    const auto original = track->getMusicalTimeline();
    frame->setValue(120.0);
    ASSERT_NO_FATAL_FAILURE(click("split"));
    if (mixxx::PhraseModel::embedded().valid()) {
        ASSERT_NO_FATAL_FAILURE(click("detectPhrases"));
        ASSERT_NO_FATAL_FAILURE(click("detectPhrases"));
        EXPECT_TRUE(frame->isEnabled());
        if (mixxx::PhraseModel::embedded().layout() == mixxx::PhraseModel::Layout::Classic) {
            // The bundled model abstains on a steady tone.
            ASSERT_NO_FATAL_FAILURE(detect());
            EXPECT_EQ(list->topLevelItemCount(), 1);
        }
        ASSERT_NO_FATAL_FAILURE(click("detectPhrases"));
        QFile changed(path);
        ASSERT_TRUE(changed.open(QIODevice::Append));
        ASSERT_EQ(changed.write("x"), 1);
        changed.close();
        ASSERT_TRUE(QTest::qWaitFor([this] { return frame->isEnabled(); }, 10000));
        EXPECT_TRUE(status->font().bold());
        EXPECT_EQ(list->topLevelItemCount(), 1);
    }
    EXPECT_TRUE(dialog->findChild<QPushButton*>("saveTimeline")->isEnabled());
    ASSERT_NO_FATAL_FAILURE(click("cancelTimeline"));
    EXPECT_EQ(track->getMusicalTimeline(), original);
}

TEST_F(TimelineDialogTest, ReplacingTheGridInvalidatesPendingAndVisibleSuggestions) {
    if (!mixxx::PhraseModel::embedded().valid()) {
        EXPECT_FALSE(dialog->findChild<QPushButton*>("detectPhrases")->isVisible());
        return;
    }
    ASSERT_NO_FATAL_FAILURE(openArrangement());
    for (bool pending : {true, false}) {
        if (pending) {
            ASSERT_NO_FATAL_FAILURE(click("detectPhrases"));
        } else {
            ASSERT_NO_FATAL_FAILURE(detect());
            ASSERT_FALSE(status->font().bold()) << status->text().toStdString();
            if (mixxx::PhraseModel::embedded().layout() == mixxx::PhraseModel::Layout::Classic) {
                ASSERT_EQ(list->topLevelItemCount(), 3);
            }
        }
        track->setBpmLocked(false);
        ASSERT_TRUE(track->trySetBeats(mixxx::Beats::fromConstTempo(
                track->getSampleRate(), Frame(pending ? 1 : 2), mixxx::Bpm(120))));
        EXPECT_EQ(list->topLevelItemCount(), 0);
        EXPECT_FALSE(dialog->findChild<QPushButton*>("detectPhrases")->isEnabled());
        EXPECT_FALSE(dialog->findChild<QPushButton*>("saveTimeline")->isEnabled());
        EXPECT_FALSE(dialog->findChild<QPushButton*>("acceptSuggestion")->isVisible());
        ASSERT_NO_FATAL_FAILURE(click("cancelTimeline"));
        dialog.reset();
        ASSERT_NO_FATAL_FAILURE(open());
        EXPECT_EQ(list->topLevelItemCount(), 0);
    }
}

} // namespace
