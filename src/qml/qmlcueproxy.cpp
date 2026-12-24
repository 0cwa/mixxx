#include "qml/qmlcueproxy.h"

#include <utility>

#include "moc_qmlcueproxy.cpp"
#include "track/track.h"
#include "util/color/rgbcolor.h"

namespace mixxx {
namespace qml {

QmlCueProxy::QmlCueProxy(TrackPointer pTrack, CuePointer pCue, QObject* pParent)
        : QObject(pParent),
          m_pTrack(std::move(pTrack)),
          m_pCue(std::move(pCue)) {
    DEBUG_ASSERT(m_pTrack && m_pCue);
    connect(m_pCue.get(), &Cue::updated, this, &QmlCueProxy::updated);
}

bool QmlCueProxy::isMemoryCue() const {
    return m_pCue->getType() == mixxx::CueType::Memory;
}

bool QmlCueProxy::isLoop() const {
    // Hotcues can have an unused end position. See WCueMenuPopup.
    return m_pCue->getEndPosition().isValid() &&
            (isMemoryCue() || m_pCue->getType() == mixxx::CueType::Loop);
}

bool QmlCueProxy::isActiveLoop() const {
    return isLoop() && m_pCue->isActiveLoop();
}

void QmlCueProxy::setActiveLoop(bool activeLoop) {
    m_pCue->setActiveLoop(activeLoop);
}

QString QmlCueProxy::getLabel() const {
    return m_pCue->getLabel();
}

void QmlCueProxy::setLabel(const QString& label) {
    m_pCue->setLabel(label);
}

QColor QmlCueProxy::getColor() const {
    return mixxx::RgbColor::toQColor(m_pCue->getColor());
}

void QmlCueProxy::setColor(const QColor& color) {
    const auto rgbColor = mixxx::RgbColor::fromQColor(color);
    if (rgbColor) {
        m_pCue->setColor(*rgbColor);
    }
}

double QmlCueProxy::getStartSeconds() const {
    return toSeconds(m_pCue->getPosition());
}

double QmlCueProxy::getEndSeconds() const {
    return isLoop() ? toSeconds(m_pCue->getEndPosition()) : -1.0;
}

void QmlCueProxy::remove() {
    m_pTrack->removeCue(m_pCue);
}

bool QmlCueProxy::copy() {
    if (isMemoryCue()) {
        return m_pTrack->copyMemoryCueToHotcue(m_pCue) != nullptr;
    }
    if (m_pCue->getType() == mixxx::CueType::Jump) {
        return false;
    }
    return m_pTrack->copyHotcueToMemoryCue(m_pCue) != nullptr;
}

double QmlCueProxy::toSeconds(mixxx::audio::FramePos position) const {
    const auto sampleRate = m_pTrack->getSampleRate();
    if (!position.isValid() || !sampleRate.isValid()) {
        return -1.0;
    }
    return position.value() / sampleRate;
}

} // namespace qml
} // namespace mixxx
