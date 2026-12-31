#pragma once

#include <QList>
#include <functional>
#include <optional>
#include <utility>

#include "skin/legacy/skincontext.h"
#include "waveformmark.h"

// This class helps share code between the WaveformRenderMark and WOverview
// constructors and allows to iterate over the orders marks that have to be
// rendered.
class WaveformMarkSet {
  public:
    struct DefaultMarkerStyle {
        QString positionControl;
        QString visibilityControl;
        QString textColor;
        QString markAlign;
        QString text;
        QString pixmapPath;
        QString endPixmapPath;
        QString iconPath;
        QString endIconPath;
        QColor color;
        float enabledOpacity;
        float disabledOpacity;
    };

    WaveformMarkSet();
    virtual ~WaveformMarkSet();

    void setup(const QString& group, const QDomNode& node,
               const SkinContext& context,
               const WaveformSignalColors& signalColors);

    template<typename Receiver, typename Slot>
    void connectVisibleChanged(Receiver receiver, Slot slot) const {
        for (const auto& pMark : std::as_const(m_marks)) {
            if (pMark->hasVisible()) {
                pMark->connectVisibleChanged(receiver, slot);
            }
        }
        if (m_pMemoryCueTemplate && m_pMemoryCueTemplate->hasVisible()) {
            m_pMemoryCueTemplate->connectVisibleChanged(receiver, slot);
        }
    }

    inline QList<WaveformMarkPointer>::const_iterator begin() const {
        return m_marksToRender.begin();
    }
    inline QList<WaveformMarkPointer>::const_iterator end() const {
        return m_marksToRender.end();
    }
    inline QList<WaveformMarkPointer>::const_iterator cbegin() const {
        return m_marksToRender.cbegin();
    }
    inline QList<WaveformMarkPointer>::const_iterator cend() const {
        return m_marksToRender.cend();
    }

    // hotCue must be valid (>= 0 and < kMaxNumberOfHotcues)
    WaveformMarkPointer getHotCueMark(int hotCue) const;
    WaveformMarkPointer getDefaultMark() const;
    WaveformMarkPointer findHoveredMark(QPoint point, Qt::Orientation orientation) const;

    void update();

    /// Creates, updates and removes marks so that there is one for each memory
    /// cue. Does nothing if the skin has no <MemoryCueMark>. Needs to be
    /// followed by update().
    void updateMemoryCues(const QList<CuePointer>& cues, int dimBrightThreshold);

    /// The marks removed by updateMemoryCues() since the last call. A renderer
    /// that refers to its marks has to give up those references first.
    QList<WaveformMarkPointer> takeRemovedMarks() {
        return std::exchange(m_removedMarks, {});
    }

    void setBreadth(float breadth);

    void clear() {
        m_marks.clear();
        m_marksToRender.clear();
        m_hotCueMarks.clear();
        m_memoryCueMarks.clear();
        m_removedMarks.clear();
        m_pMemoryCueTemplate.reset();
        m_createMemoryCueMark = nullptr;
        m_pDefaultMark.reset();
    }

    void addMark(WaveformMarkPointer pMark) {
        m_marks.push_back(pMark);
    }

    std::optional<WaveformMark::WaveformMarkConstructionError> setDefault(const QString& group,
            const DefaultMarkerStyle& model,
            const WaveformSignalColors& signalColors = {});

    /// Shows a mark for each memory cue passed to updateMemoryCues()
    void setMemoryCueMark(const QString& group,
            const QString& visibilityControl,
            const QString& align,
            const WaveformSignalColors& signalColors = {});

  private:
    WaveformMarkPointer m_pDefaultMark;
    QList<WaveformMarkPointer> m_marks;
    // List of visible WaveformMarks sorted by the order they appear in the track
    QList<WaveformMarkPointer> m_marksToRender;

    QMap<int, WaveformMarkPointer> m_hotCueMarks;

    // Memory cues have no number and no controls, so their marks come and go
    // with the cues.
    std::function<WaveformMarkPointer()> m_createMemoryCueMark;
    WaveformMarkPointer m_pMemoryCueTemplate;
    QList<WaveformMarkPointer> m_memoryCueMarks;
    QList<WaveformMarkPointer> m_removedMarks;
    float m_breadth{};

    DISALLOW_COPY_AND_ASSIGN(WaveformMarkSet);
};
