#include "waveform/timelinelayout.h"

#include <QPainter>
#include <algorithm>
#include <utility>

namespace mixxx {

TimelineLayout::TimelineLayout(Snapshot snapshot, const BeatsPointer& grid)
        : timeline(std::move(snapshot)) {
    if (!timeline) {
        return;
    }
    const auto& identity = timeline->identity();
    if (grid && grid->getSampleRate() == identity.rate) {
        constexpr size_t kMaxPulses = 1000000;
        auto beat = grid->iteratorFrom(audio::kStartFramePos);
        for (; beat != grid->cend() && beat->isValid() && *beat <= identity.end; ++beat) {
            if (pulses.size() >= kMaxPulses || (!pulses.empty() && pulses.back() >= *beat)) {
                pulses.clear();
                break;
            }
            if (*beat >= audio::kStartFramePos) {
                pulses.push_back(*beat);
            }
        }
    }
    bars = timeline->bars(pulses);
}

TimelineLayout::Frame TimelineLayout::snap(Frame position, Snap mode) const {
    if (!timeline || !position.isValid() ||
            position < audio::kStartFramePos || position >= timeline->identity().end) {
        return {};
    }
    if (mode == Snap::Free) {
        return position;
    }
    Frame closest;
    auto consider = [&](Frame frame) {
        if (frame < timeline->identity().end &&
                (!closest.isValid() || std::abs(frame - position) < std::abs(closest - position))) {
            closest = frame;
        }
    };
    if (mode == Snap::Beat) {
        const auto next = std::lower_bound(pulses.begin(), pulses.end(), position);
        if (next != pulses.begin()) {
            consider(*std::prev(next));
        }
        if (next != pulses.end()) {
            consider(*next);
        }
    } else {
        for (const auto& bar : bars) {
            if (bar.number != 0) {
                consider(bar.start);
            }
        }
    }
    return closest;
}

QPointF TimelineLayout::summaryOffset(
        QSizeF extent, Qt::Orientation orientation, double firstFrame) const {
    if (!timeline || firstFrame == 0) {
        return {};
    }
    // The stored waveform covers the decoder's range. The playhead,
    // cue points and timeline markers all use deck frame zero instead.
    const auto offset = firstFrame / timeline->identity().end.value();
    return orientation == Qt::Vertical ? QPointF(0, extent.height() * offset)
                                       : QPointF(extent.width() * offset, 0);
}

void TimelineLayout::paintOverview(QPainter* painter,
        QSizeF extent,
        Qt::Orientation orientation,
        int selected) const {
    if (!timeline || extent.isEmpty()) {
        return;
    }
    painter->save();
    if (orientation == Qt::Vertical) {
        painter->setTransform(QTransform(0, 1, 1, 0, 0, 0), true);
        extent.transpose();
    }
    const auto last = std::max(0.0, extent.width() - 1);
    const auto scale = last / timeline->identity().end.value();
    const auto height = extent.height();
    auto tick = [&](double x, double top, double bottom, QColor color, double width) {
        x = std::clamp(x, 0.0, std::max(0.0, extent.width() - width));
        painter->fillRect(QRectF(x, top, width, bottom - top), color);
    };
    double previous = -8;
    for (const auto& bar : bars) {
        if (!bar.number) {
            continue;
        }
        const auto x = bar.start.value() * scale;
        if (bar.number == 1 || x >= previous + 4) {
            tick(x, height * 0.80, height, QColor(117, 219, 212, 210), bar.number == 1 ? 2 : 1);
            previous = x;
        }
    }
    int section = 0;
    for (const auto& point : timeline->points()) {
        const auto x = point.frame.value() * scale;
        const auto alpha = point.source == MusicalTimeline::Source::Generated ? 130 : 240;
        if (point.kind == MusicalTimeline::Kind::SectionEdge) {
            const bool focus =
                    point.source != MusicalTimeline::Source::Generated &&
                    ++section == selected;
            tick(x,
                    height * 0.52,
                    height,
                    focus ? QColor(Qt::white) : QColor(114, 198, 250, alpha),
                    2);
            if (focus) {
                tick(x - 2, height * 0.85, height, QColor(114, 198, 250), 6);
            }
        } else {
            tick(x, 0, height * 0.34, QColor(255, 192, 84, alpha), 2);
        }
    }
    painter->restore();
}

} // namespace mixxx
