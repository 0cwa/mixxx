#pragma once

#include <QWidget>
#include <functional>
#include <vector>

#include "waveform/timelinelayout.h"

class WTimelineStrip final : public QWidget {
  public:
    using Frame = mixxx::audio::FramePos;

    explicit WTimelineStrip(QWidget* parent);
    void setWaveform(std::vector<float> peaks);
    void setLayoutData(mixxx::TimelineLayout view);
    void setCursorFrame(Frame frame, const QUuid& selected);
    void setZoom(int power);
    const mixxx::TimelineLayout& view() const {
        return m_view;
    }
    std::function<void(Frame)> positionRequested;
    std::function<void(const QUuid&)> pointSelected;
    std::function<void(Frame)> moveRequested;
    std::function<void(double)> nudgeRequested;
    std::function<void(int)> zoomRequested;

  protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool event(QEvent* event) override;

  private:
    Frame at(int x) const;
    double xFor(Frame frame) const;
    double span() const;
    void center();
    void cancelDrag();

    mixxx::TimelineLayout m_view;
    std::vector<float> m_peaks;
    Frame m_cursor{0};
    Frame m_preview;
    QUuid m_selected;
    QUuid m_drag;
    int m_pressX{0};
    int m_zoom{0};
    double m_start{0};
};
