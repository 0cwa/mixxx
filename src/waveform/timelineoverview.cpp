#include "waveform/timelineoverview.h"

#include <utility>

#include "mixer/playermanager.h"
#include "track/track.h"

namespace mixxx {

void TimelineOverview::setGroup(const QString& group, std::function<void()> changed) {
    m_changed = std::move(changed);
    const bool isDeck = PlayerManager::isDeckGroup(group);
    auto bind = [&](const QString& name) -> std::unique_ptr<ControlProxy> {
        if (!isDeck) {
            return {};
        }
        auto control = std::make_unique<ControlProxy>(
                group, name, this, ControlFlag::NoAssertIfMissing);
        if (!control->valid()) {
            return {};
        }
        control->connectValueChanged(this, &TimelineOverview::refresh);
        return control;
    };
    m_visible = bind(QStringLiteral("timeline_visible"));
    m_id = bind(QStringLiteral("timeline_track_id"));
    m_selected = bind(QStringLiteral("phrase_selected"));
    m_summaryStart = bind(QStringLiteral("timeline_waveform_start"));
    refresh();
}

void TimelineOverview::setTrack(const TrackPointer& track) {
    if (const auto previous = m_track.lock()) {
        disconnect(previous.get(), nullptr, this, nullptr);
    }
    m_track = track;
    if (track) {
        connect(track.get(), &Track::musicalTimelineChanged, this, &TimelineOverview::refresh);
    }
    refresh();
}

void TimelineOverview::refresh() {
    const auto track = m_track.lock();
    const bool visible = track && m_visible && m_visible->toBool() && m_id &&
            track->getId().isValid() && track->getId().toVariant().toDouble() == m_id->get();
    const auto state = visible ? track->getMusicalTimeline() : nullptr;
    const auto selected = state && m_selected ? static_cast<int>(m_selected->get()) : 0;
    const auto firstFrame = state && m_summaryStart ? m_summaryStart->get() : 0;
    if (state == m_layout.timeline && selected == m_focus && firstFrame == m_firstFrame) {
        return;
    }
    if (state != m_layout.timeline) {
        m_layout = state ? TimelineLayout(state, track->getBeats()) : TimelineLayout();
    }
    m_focus = selected;
    m_firstFrame = firstFrame;
    if (m_changed) {
        m_changed();
    }
}

void TimelineOverview::paint(QPainter* painter, QSizeF extent, Qt::Orientation orientation) const {
    m_layout.paintOverview(painter, extent, orientation, m_focus);
}

} // namespace mixxx
