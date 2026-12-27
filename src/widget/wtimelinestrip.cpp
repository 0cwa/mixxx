#include "widget/wtimelinestrip.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

using Timeline = mixxx::MusicalTimeline;

WTimelineStrip::WTimelineStrip(QWidget* parent)
        : QWidget(parent) {
    setObjectName("timelineStrip");
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(360, 116);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setAccessibleName(tr("Timeline waveform"));
    setToolTip(tr(
            "Click to place the edit cursor. Drag an edge to move it. "
            "Use the arrow keys to nudge and the wheel to zoom."));
}

void WTimelineStrip::setWaveform(std::vector<float> peaks) {
    m_peaks = std::move(peaks);
    update();
}

void WTimelineStrip::setLayoutData(mixxx::TimelineLayout view) {
    cancelDrag();
    m_view = std::move(view);
    center();
    update();
}

void WTimelineStrip::setCursorFrame(Frame frame, const QUuid& selected) {
    m_cursor = frame;
    m_selected = selected;
    if (frame.value() < m_start || frame.value() >= m_start + span()) {
        center();
    }
    update();
}

void WTimelineStrip::setZoom(int power) {
    cancelDrag();
    m_zoom = std::clamp(power, 0, 7);
    center();
    update();
}

double WTimelineStrip::span() const {
    return m_view.timeline ? m_view.timeline->identity().end.value() / (1 << m_zoom) : 1;
}

void WTimelineStrip::center() {
    if (m_view.timeline) {
        m_start = std::clamp(m_cursor.value() - span() / 2,
                0.0,
                m_view.timeline->identity().end.value() - span());
    }
}

WTimelineStrip::Frame WTimelineStrip::at(int x) const {
    const auto end = m_view.timeline->identity().end.value();
    const auto offset = std::clamp(x, 0, width() - 1) * span() / std::max(1, width() - 1);
    return Frame(std::min(std::nextafter(end, 0.0), m_start + offset));
}

double WTimelineStrip::xFor(Frame frame) const {
    return (frame.value() - m_start) * (width() - 1) / span();
}

void WTimelineStrip::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(20, 28, 38));
    if (!m_view.timeline) {
        return;
    }
    const auto end = m_view.timeline->identity().end.value();
    const auto middle = height() / 2;
    const auto amplitude = std::max(4, middle - 26);
    painter.setPen(QColor(94, 130, 160));
    if (!m_peaks.empty()) {
        const auto scale = m_peaks.size() / end;
        for (int x = 0; x < width(); ++x) {
            const auto first = std::min(m_peaks.size() - 1,
                    static_cast<size_t>(at(x).value() * scale));
            const auto last = std::min(m_peaks.size(),
                    static_cast<size_t>(at(x + 1).value() * scale) + 1);
            const auto value = *std::max_element(m_peaks.begin() + first, m_peaks.begin() + last);
            const auto dy = std::max(1, qRound(std::min(1.0f, value) * amplitude));
            painter.drawLine(x, middle - dy, x, middle + dy);
        }
    }
    int previous = -8;
    painter.setPen(QColor(218, 231, 245, 100));
    auto pulse = std::lower_bound(m_view.pulses.begin(), m_view.pulses.end(), Frame(m_start));
    for (; pulse != m_view.pulses.end() && pulse->value() <= m_start + span(); ++pulse) {
        const auto x = qRound(xFor(*pulse));
        if (x >= previous + 8) {
            painter.drawLine(x, 21, x, 30);
            previous = x;
        }
    }
    int lastLabel = -1;
    for (const auto& bar : m_view.bars) {
        if (bar.start.value() < m_start || bar.start.value() >= m_start + span()) {
            continue;
        }
        const auto x = qRound(xFor(bar.start));
        const auto text = bar.number                      ? QString::number(bar.number)
                : bar.kind == Timeline::Bar::Kind::Pickup ? tr("Pickup")
                                                          : tr("Unknown");
        const int right = x + fontMetrics().horizontalAdvance(text) + 10;
        painter.setPen(QColor(117, 219, 212));
        if (x >= lastLabel || bar.number <= 1) {
            painter.drawLine(x, 0, x, 24);
        }
        if (x < lastLabel || right > width() ||
                (bar.number == 0 && right > xFor(bar.end))) {
            continue;
        }
        painter.drawText(x + 4, 16, text);
        lastLabel = right;
    }
    int lastRole = -1;
    for (const auto& point : m_view.timeline->points()) {
        const auto x = qRound(xFor(point.frame));
        if (x < 0 || x >= width()) {
            continue;
        }
        const bool cut = point.kind == Timeline::Kind::PlayableCut;
        const QColor color = cut ? QColor(255, 192, 84) : QColor(114, 198, 250);
        painter.setPen(QPen(color,
                point.id == m_selected ? 4 : 2,
                point.source == Timeline::Source::Generated ? Qt::DashLine
                                                            : Qt::SolidLine));
        painter.drawLine(x, cut ? 22 : middle, x, cut ? middle : height() - 1);
        if (!cut && x >= lastRole) {
            const auto role = fontMetrics().elidedText(point.role, Qt::ElideRight, 130);
            painter.drawText(x + 5, height() - 6, role);
            lastRole = x + fontMetrics().horizontalAdvance(role) + 14;
        }
    }
    const auto x = qRound(xFor(m_preview.isValid() ? m_preview : m_cursor));
    painter.setPen(QPen(Qt::white, 1, Qt::DashLine));
    painter.drawLine(x, 0, x, height() - 1);
    if (hasFocus()) {
        painter.setPen(QPen(palette().highlight().color(), 2));
        painter.drawRect(rect().adjusted(1, 1, -1, -1));
    }
}

void WTimelineStrip::mousePressEvent(QMouseEvent* event) {
    if (!m_view.timeline || event->button() != Qt::LeftButton) {
        return;
    }
    cancelDrag();
    m_pressX = event->pos().x();
    const auto kind = event->pos().y() < height() / 2
            ? Timeline::Kind::PlayableCut
            : Timeline::Kind::SectionEdge;
    double distance = 7;
    for (const auto& point : m_view.timeline->points()) {
        const auto d = std::abs(xFor(point.frame) - m_pressX);
        if (point.kind == kind && d < distance) {
            m_drag = point.id;
            distance = d;
        }
    }
    if (m_drag.isNull()) {
        positionRequested(at(m_pressX));
    } else {
        pointSelected(m_drag);
    }
}

void WTimelineStrip::mouseMoveEvent(QMouseEvent* event) {
    if (!m_drag.isNull() && (event->buttons() & Qt::LeftButton)) {
        m_preview = at(event->pos().x());
        update();
    }
}

void WTimelineStrip::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !m_drag.isNull()) {
        const auto x = event->pos().x();
        const bool moved = m_selected == m_drag && std::abs(x - m_pressX) >= 2 &&
                rect().contains(event->pos());
        cancelDrag();
        if (moved) {
            moveRequested(at(x));
        }
    }
}

void WTimelineStrip::cancelDrag() {
    m_preview = {};
    m_drag = {};
    update();
}

bool WTimelineStrip::event(QEvent* event) {
    if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate ||
            event->type() == QEvent::Hide) {
        cancelDrag();
    }
    return QWidget::event(event);
}

void WTimelineStrip::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
        nudgeRequested(event->key() == Qt::Key_Left ? -1.0 : 1.0);
    } else if (event->key() == Qt::Key_Escape && !m_drag.isNull()) {
        cancelDrag();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void WTimelineStrip::wheelEvent(QWheelEvent* event) {
    if (event->angleDelta().y()) {
        zoomRequested(m_zoom + (event->angleDelta().y() > 0 ? 1 : -1));
        event->accept();
    }
}
