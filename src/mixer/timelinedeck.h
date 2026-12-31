#pragma once

#include <QObject>
#include <QPointer>

#include "control/controlproxy.h"
#include "control/controlpushbutton.h"
#include "library/timelinereader.h"
#include "track/track_decl.h"
#include "waveform/timelinelayout.h"

class BaseTrackPlayer;
class TrackDAO;

namespace mixxx {

class TimelineDeck final : public QObject {
  public:
    TimelineDeck(BaseTrackPlayer* deck, TrackDAO* dao);

  private:
    void load(TrackPointer track);
    void setVisible(bool visible);
    void open();
    void refresh();
    void clear();
    void updateBar(double position);
    void select(int direction, double value);
    void feedback();

    BaseTrackPlayer* const m_deck;
    QPointer<TrackDAO> m_dao;
    TrackPointer m_track;
    TimelineReader m_reader;
    TimelineSource m_source;
    TimelineLayout m_layout;
    std::vector<MusicalTimeline::Point> m_sections;
    QUuid m_focus;
    bool m_enabled{false};
    bool m_opening{false};
    bool m_nextDown{false};
    bool m_prevDown{false};
    ControlObject m_visible;
    ControlObject m_visibleTrack;
    ControlObject m_summaryStart;
    ControlObject m_valid;
    ControlObject m_count;
    ControlObject m_selected;
    ControlObject m_selectedPosition;
    ControlObject m_barValid;
    ControlObject m_bar;
    ControlPushButton m_previous;
    ControlPushButton m_next;
    ControlProxy m_position;
};

} // namespace mixxx
