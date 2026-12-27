#pragma once

#include <QObject>
#include <functional>
#include <memory>

#include "control/controlproxy.h"
#include "track/track_decl.h"
#include "waveform/timelinelayout.h"

namespace mixxx {

class TimelineOverview final : public QObject {
  public:
    void setGroup(const QString& group, std::function<void()> changed);
    void setTrack(const TrackPointer& track);
    QPointF summaryOffset(QSizeF extent, Qt::Orientation orientation) const {
        return m_layout.summaryOffset(extent, orientation, m_firstFrame);
    }
    void paint(QPainter* painter, QSizeF extent, Qt::Orientation orientation) const;

  private:
    void refresh();
    std::function<void()> m_changed;
    TrackWeakPointer m_track;
    std::unique_ptr<ControlProxy> m_visible;
    std::unique_ptr<ControlProxy> m_id;
    std::unique_ptr<ControlProxy> m_selected;
    std::unique_ptr<ControlProxy> m_summaryStart;
    double m_firstFrame{0};
    TimelineLayout m_layout;
    int m_focus{0};
};

} // namespace mixxx
