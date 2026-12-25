#pragma once

#include <QColor>
#include <QObject>
#include <QQmlEngine>
#include <QString>

#include "track/cue.h"
#include "track/track_decl.h"

namespace mixxx {
namespace qml {

/// A single hotcue or memory cue of a track, for menus that edit it.
class QmlCueProxy : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool isMemoryCue READ isMemoryCue CONSTANT)
    Q_PROPERTY(bool isLoop READ isLoop NOTIFY updated)
    /// Whether the deck starts looping by itself when it reaches this loop
    Q_PROPERTY(bool activeLoop READ isActiveLoop WRITE setActiveLoop NOTIFY updated)
    Q_PROPERTY(QString label READ getLabel WRITE setLabel NOTIFY updated)
    Q_PROPERTY(QColor color READ getColor WRITE setColor NOTIFY updated)
    /// In seconds, or -1 if not set
    Q_PROPERTY(double startSeconds READ getStartSeconds NOTIFY updated)
    Q_PROPERTY(double endSeconds READ getEndSeconds NOTIFY updated)

    QML_NAMED_ELEMENT(Cue)
    QML_UNCREATABLE("Only accessible via Mixxx.Track")
  public:
    QmlCueProxy(TrackPointer pTrack, CuePointer pCue, QObject* pParent = nullptr);

    bool isMemoryCue() const;
    bool isLoop() const;
    bool isActiveLoop() const;
    void setActiveLoop(bool activeLoop);
    QString getLabel() const;
    void setLabel(const QString& label);
    QColor getColor() const;
    void setColor(const QColor& color);
    double getStartSeconds() const;
    double getEndSeconds() const;

    /// Deletes the cue from the track
    Q_INVOKABLE void remove();
    /// Copies a memory cue to a free hotcue, or a hotcue to a memory cue.
    /// Returns false if that is not possible.
    Q_INVOKABLE bool copy();

  signals:
    void updated();

  private:
    double toSeconds(mixxx::audio::FramePos position) const;

    const TrackPointer m_pTrack;
    const CuePointer m_pCue;
};

} // namespace qml
} // namespace mixxx
