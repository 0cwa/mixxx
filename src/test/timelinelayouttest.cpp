#include <gtest/gtest.h>

#include <QImage>
#include <QPainter>

#include "waveform/timelinelayout.h"

namespace mixxx {
namespace {

using Timeline = MusicalTimeline;
using Snap = TimelineLayout::Snap;
using Frame = audio::FramePos;

TimelineLayout layout() {
    const auto rate = audio::SampleRate(48000);
    auto state = Timeline::create({TrackId(QVariant(3)), "audio", rate, Frame(192000), "grid", 1});
    state = state->setMeter(0, {{Frame(48000), 4, 4, {1, 1, 1, 1}}});
    state = state->edit(1,
            {QUuid::createUuid(),
                    Frame(96000),
                    Timeline::Kind::PlayableCut,
                    Timeline::Source::Manual,
                    {}});
    state = state->edit(2,
            {QUuid::createUuid(),
                    Frame(96000),
                    Timeline::Kind::SectionEdge,
                    Timeline::Source::Manual,
                    "Chorus"});
    return TimelineLayout(state, Beats::fromConstTempo(rate, Frame(0), Bpm(120)));
}

TEST(TimelineLayoutTest, SnapTiesPreferEarlierPulseAndNeverSelectTheExclusiveEnd) {
    const auto view = layout();
    EXPECT_EQ(view.snap(Frame(36000.25), Snap::Free), Frame(36000.25));
    EXPECT_EQ(view.snap(Frame(36000.25), Snap::Beat), Frame(48000));
    EXPECT_EQ(view.snap(Frame(36000), Snap::Beat), Frame(24000));
    EXPECT_EQ(view.snap(Frame(96000), Snap::Bar), Frame(48000));
    EXPECT_EQ(view.snap(Frame(96001), Snap::Bar), Frame(144000));
    EXPECT_EQ(view.snap(Frame(191999), Snap::Beat), Frame(168000));
    EXPECT_FALSE(view.snap(Frame(192000), Snap::Free).isValid());
    const TimelineLayout missing(view.timeline, {});
    EXPECT_FALSE(missing.snap(Frame(500), Snap::Beat).isValid());
    EXPECT_FALSE(missing.snap(Frame(500), Snap::Bar).isValid());
    EXPECT_EQ(missing.snap(Frame(500.5), Snap::Free), Frame(500.5));
}

TEST(TimelineLayoutTest, SummaryTransientAndCutShareTheDeckClock) {
    const auto view = layout();
    // The cut is at frame 96000. Render one summary pixel per 240 frames.
    for (auto orientation : {Qt::Horizontal, Qt::Vertical}) {
        const bool vertical = orientation == Qt::Vertical;
        for (int firstFrame : {-2160, 0, 2160}) {
            QImage image(vertical ? 80 : 800, vertical ? 800 : 80, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.save();
            painter.translate(view.summaryOffset(image.size(), orientation, firstFrame));
            const auto peak = (96000 - firstFrame) / 240;
            painter.fillRect(vertical ? QRect(0, peak, 80, 1) : QRect(peak, 0, 1, 80), Qt::green);
            painter.restore();
            view.paintOverview(&painter, image.size(), orientation);
            painter.end();
            const auto color = [&](int y) {
                return vertical ? image.pixelColor(y, 400) : image.pixelColor(400, y);
            };
            EXPECT_EQ(color(35), QColor(Qt::green));
            EXPECT_GT(color(7).red(), 230);
            EXPECT_GT(color(68).blue(), 220);
        }
    }
}

TEST(TimelineLayoutTest, PickupCutAndSectionStayAlignedAcrossResizeAndOrientation) {
    const auto view = layout();
    for (auto orientation : {Qt::Horizontal, Qt::Vertical}) {
        for (int length : {801, 181, 801}) {
            const bool vertical = orientation == Qt::Vertical;
            QImage image(vertical ? 80 : length, vertical ? length : 80, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            view.paintOverview(&painter, image.size(), orientation);
            painter.end();
            auto color = [&](int x, int y) {
                return vertical ? image.pixelColor(y, x) : image.pixelColor(x, y);
            };
            const int bar = (length - 1) / 4;
            const int cut = (length - 1) / 2;
            EXPECT_EQ(color(0, 76).alpha(), 0);
            EXPECT_GT(color(bar, 76).green(), 180);
            EXPECT_EQ(color(bar, 25).alpha(), 0);
            EXPECT_GT(color(cut, 7).red(), 230);
            EXPECT_GT(color(cut, 68).blue(), 220);
            EXPECT_EQ(color(cut, 34).alpha(), 0);
            EXPECT_EQ(color(cut - 2, 7).alpha(), 0);
            EXPECT_EQ(color(cut + 2, 7).alpha(), 0);
        }
    }
}

} // namespace
} // namespace mixxx
