#include "mixer/timelinedeck.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include "library/dao/trackdao.h"
#include "mixer/basetrackplayer.h"
#include "track/track.h"
#include "util/fpclassify.h"

namespace mixxx {

TimelineDeck::TimelineDeck(BaseTrackPlayer* deck, TrackDAO* dao)
        : QObject(deck),
          m_deck(deck),
          m_dao(dao),
          m_visible(ConfigKey(deck->getGroup(), "timeline_visible")),
          m_visibleTrack(ConfigKey(deck->getGroup(), "timeline_track_id")),
          m_summaryStart(ConfigKey(deck->getGroup(), "timeline_waveform_start")),
          m_valid(ConfigKey(deck->getGroup(), "phrase_valid")),
          m_count(ConfigKey(deck->getGroup(), "phrase_count")),
          m_selected(ConfigKey(deck->getGroup(), "phrase_selected")),
          m_selectedPosition(ConfigKey(deck->getGroup(), "phrase_selected_position")),
          m_barValid(ConfigKey(deck->getGroup(), "bar_phase_valid")),
          m_bar(ConfigKey(deck->getGroup(), "bar_number")),
          m_previous(ConfigKey(deck->getGroup(), "phrase_select_prev")),
          m_next(ConfigKey(deck->getGroup(), "phrase_select_next")),
          m_position(deck->getGroup(), QStringLiteral("playposition"), this) {
    for (auto* control : {&m_visible,
                 &m_visibleTrack,
                 &m_summaryStart,
                 &m_valid,
                 &m_count,
                 &m_selected,
                 &m_selectedPosition,
                 &m_barValid,
                 &m_bar}) {
        control->setReadOnly();
    }
    connect(deck, &BaseTrackPlayer::loadingTrack, this, [this] { load(nullptr); });
    connect(deck, &BaseTrackPlayer::playerEmpty, this, [this] { load(nullptr); });
    connect(deck, &BaseTrackPlayer::newTrackLoaded, this, &TimelineDeck::load);
    connect(dao, &QObject::destroyed, this, [this] { load(nullptr); });
    connect(dao,
            &TrackDAO::timelineVisibilityChanged,
            this,
            [this](const QSet<TrackId>& ids, bool visible) {
                if (m_track && ids.contains(m_track->getId())) {
                    setVisible(visible);
                }
            });
    connect(&m_previous,
            &ControlObject::valueChanged,
            this,
            [this](double value) { select(-1, value); });
    connect(&m_next, &ControlObject::valueChanged, this, [this](double value) {
        select(1, value);
    });
    m_position.connectValueChanged(this, &TimelineDeck::updateBar);
    load(deck->getLoadedTrack());
}

void TimelineDeck::load(TrackPointer track) {
    if (m_track) {
        disconnect(m_track.get(), nullptr, this, nullptr);
    }
    setVisible(false);
    m_track = std::move(track);
    if (!m_track || !m_dao || !m_track->getId().isValid()) {
        return;
    }
    connect(m_track.get(), &Track::musicalTimelineChanged, this, &TimelineDeck::refresh);
    connect(m_track.get(), &Track::beatsUpdated, this, &TimelineDeck::open);
    if (m_dao->timelineVisible(m_track->getId()).value_or(false)) {
        setVisible(true);
    }
}

void TimelineDeck::setVisible(bool visible) {
    m_reader.cancel();
    m_enabled = visible;
    m_source = {};
    clear();
    if (visible && m_track) {
        const auto expected = TrackWeakPointer(m_track);
        m_reader.start(this,
                m_track->getLocation(),
                TimelineReader::Request::Fingerprint,
                [this, expected](TimelineReader::Result result) {
                    if (!m_track || expected.lock() != m_track ||
                            m_track != m_deck->getLoadedTrack()) {
                        return;
                    }
                    m_source = std::move(result.source);
                    open();
                });
    }
}

void TimelineDeck::open() {
    if (!m_enabled || !m_track || !m_dao || m_opening ||
            !m_source.isCurrent(m_track->getLocation())) {
        clear();
        return;
    }
    m_opening = true;
    const auto editor = m_dao->openTimeline(m_track.get(), m_source);
    m_opening = false;
    if (!editor.snapshot()) {
        clear();
        return;
    }
    refresh();
}

void TimelineDeck::clear() {
    m_visible.setAndConfirm(0);
    m_visibleTrack.setAndConfirm(0);
    m_summaryStart.setAndConfirm(0);
    m_layout = {};
    m_focus = {};
    m_sections.clear();
    feedback();
    updateBar(0);
}

void TimelineDeck::refresh() {
    if (m_opening) {
        return;
    }
    if (!m_enabled || !m_track || !m_source.isCurrent(m_track->getLocation())) {
        clear();
        return;
    }
    const auto snapshot = m_track->getMusicalTimeline();
    if (!snapshot) {
        clear();
        return;
    }
    if (snapshot == m_layout.timeline) {
        return;
    }
    m_layout = TimelineLayout(snapshot, m_track->getBeats());
    m_sections.clear();
    for (const auto& point : snapshot->points()) {
        if (point.kind == MusicalTimeline::Kind::SectionEdge &&
                point.source != MusicalTimeline::Source::Generated) {
            m_sections.push_back(point);
        }
    }
    feedback();
    updateBar(m_position.get());
    m_summaryStart.setAndConfirm(m_source.summaryStart());
    m_visibleTrack.setAndConfirm(m_track->getId().toVariant().toDouble());
    m_visible.setAndConfirm(1);
}

void TimelineDeck::updateBar(double position) {
    uint64_t number = 0;
    if (m_layout.timeline && util_isfinite(position) && position >= 0 && position < 1) {
        const auto frame = m_layout.timeline->identity().end * position;
        const auto& bars = m_layout.bars;
        auto at = std::upper_bound(bars.begin(),
                bars.end(),
                frame,
                [](audio::FramePos f, const auto& bar) {
                    return f < bar.start;
                });
        if (at != bars.begin()) {
            --at;
            if (frame < at->end) {
                number = at->number;
            }
        }
    }
    if (m_bar.get() != static_cast<double>(number)) {
        m_bar.setAndConfirm(static_cast<double>(number));
        m_barValid.setAndConfirm(number ? 1 : 0);
    }
}

void TimelineDeck::select(int direction, double value) {
    auto& held = direction > 0 ? m_nextDown : m_prevDown;
    const bool rising = !held && value > 0;
    held = value > 0;
    if (!rising || m_sections.empty()) {
        return;
    }
    auto it = std::find_if(m_sections.begin(),
            m_sections.end(),
            [this](const auto& section) { return section.id == m_focus; });
    if (it == m_sections.end()) {
        it = direction > 0 ? m_sections.begin() : std::prev(m_sections.end());
    } else if (direction > 0 && std::next(it) != m_sections.end()) {
        ++it;
    } else if (direction < 0 && it != m_sections.begin()) {
        --it;
    }
    m_focus = it->id;
    feedback();
}

void TimelineDeck::feedback() {
    const auto it = std::find_if(m_sections.begin(),
            m_sections.end(),
            [this](const auto& section) { return section.id == m_focus; });
    const auto found = it != m_sections.end();
    if (!found) {
        m_focus = {};
    }
    m_count.setAndConfirm(static_cast<double>(m_sections.size()));
    m_selectedPosition.setAndConfirm(found ? it->frame.value() /
                            m_layout.timeline->identity().end.value()
                                           : 0);
    m_selected.setAndConfirm(found ? static_cast<double>(it - m_sections.begin() + 1) : 0);
    m_valid.setAndConfirm(!m_sections.empty() ? 1 : 0);
}

} // namespace mixxx
