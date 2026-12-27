#pragma once

#include <QColor>
#include <QPointF>
#include <QSizeF>
#include <vector>

#include "track/beats.h"
#include "track/musicaltimeline.h"

class QPainter;

namespace mixxx {

struct TimelineLayout final {
    using Frame = audio::FramePos;
    using Bar = MusicalTimeline::Bar;
    using Snapshot = MusicalTimeline::Snapshot;
    enum class Snap { Free,
        Beat,
        Bar };

    TimelineLayout() = default;
    TimelineLayout(Snapshot snapshot, const BeatsPointer& grid);
    Frame snap(Frame position, Snap mode) const;
    QPointF summaryOffset(QSizeF extent, Qt::Orientation orientation, double firstFrame) const;
    void paintOverview(QPainter* painter,
            QSizeF extent,
            Qt::Orientation orientation,
            int selected = 0) const;

    Snapshot timeline;
    std::vector<Frame> pulses;
    std::vector<Bar> bars;
};

} // namespace mixxx
