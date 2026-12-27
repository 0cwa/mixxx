#include "library/timelineeditor.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QScopeGuard>
#include <algorithm>
#include <utility>

#include "sources/soundsourceproxy.h"
#include "track/track.h"
#include "util/samplebuffer.h"

namespace mixxx {

TimelineSource TimelineSource::read(const QString& path) {
    const QFileInfo file(path);
    if (!file.isFile()) {
        return {};
    }
    TimelineSource result;
    result.m_path = path;
    result.m_size = file.size();
    result.m_modified = file.lastModified();
    result.m_metadataChanged = file.metadataChangeTime();
    auto source = SoundSourceProxy(Track::newTemporary(path)).openAudioSource();
    if (!source) {
        return {};
    }
    const auto close = qScopeGuard([&source] { source->close(); });
    // Match the deck clock. CachingReaderWorker reports the frame count
    // as the track length and CachingReader pads up to the decoder's
    // first readable frame with silence. Cue positions use that clock.
    const auto readable = source->frameIndexRange();
    auto remaining = IndexRange::forward(0, readable.length());
    const auto channels = source->getSignalInfo().getChannelCount().value();
    result.m_rate = source->getSignalInfo().getSampleRate();
    if (intersect(remaining, readable).empty() || !channels || !result.m_rate.isValid()) {
        return {};
    }
    result.m_end = audio::FramePos(static_cast<double>(remaining.length()));
    constexpr SINT kChunkFrames = 8192;
    SampleBuffer buffer(kChunkFrames * channels);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(channels));
    while (!remaining.empty()) {
        const auto range = remaining.splitAndShrinkFront(
                std::min(remaining.length(), kChunkFrames));
        const auto expected = intersect(range, readable);
        if (expected != range) {
            buffer.clear();
        }
        if (!expected.empty()) {
            // AudioSource clamps the write into the corresponding buffer slice.
            const auto decoded = source->readSampleFrames(
                    WritableSampleFrames(range, SampleBuffer::WritableSlice(buffer)));
            if (decoded.frameIndexRange() != expected ||
                    decoded.readableLength() != expected.length() * channels) {
                return {};
            }
        }
        const auto samples = buffer.span().first(range.length() * channels);
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(samples.data()),
                static_cast<qsizetype>(samples.size_bytes())));
    }
    result.m_fingerprint = hash.result();
    return result.isCurrent(path) ? result : TimelineSource{};
}

bool TimelineSource::isCurrent(const QString& path) const {
    const QFileInfo file(path);
    return !m_fingerprint.isEmpty() && path == m_path && file.isFile() &&
            file.size() == m_size && file.lastModified() == m_modified &&
            file.metadataChangeTime() == m_metadataChanged;
}

bool TimelineEditor::stage(Snapshot next) {
    if (!next) {
        return false;
    }
    constexpr size_t kHistoryLimit = 64;
    if (m_undo.size() >= kHistoryLimit) {
        m_undo.erase(m_undo.begin());
    }
    m_undo.push_back(m_draft);
    m_redo.clear();
    m_draft = std::move(next);
    return true;
}

bool TimelineEditor::edit(uint64_t revision, MusicalTimeline::Point point) {
    return m_draft && stage(m_draft->edit(revision, std::move(point)));
}

bool TimelineEditor::dismiss(uint64_t revision, MusicalTimeline::Dismissal decision) {
    return m_draft && stage(m_draft->dismiss(revision, std::move(decision)));
}

bool TimelineEditor::restore(
        uint64_t revision, std::vector<Snapshot>& from, std::vector<Snapshot>& to) {
    if (from.empty()) {
        return false;
    }
    auto restored = m_draft->restoreEdits(revision, *from.back());
    if (!restored) {
        return false;
    }
    to.push_back(m_draft);
    m_draft = std::move(restored);
    from.pop_back();
    return true;
}

bool TimelineEditor::setMeter(uint64_t revision,
        std::vector<MusicalTimeline::MeterSection> sections) {
    return m_draft && stage(m_draft->setMeter(revision, std::move(sections)));
}

bool TimelineEditor::undo(uint64_t revision) {
    return restore(revision, m_undo, m_redo);
}

bool TimelineEditor::redo(uint64_t revision) {
    return restore(revision, m_redo, m_undo);
}

} // namespace mixxx
