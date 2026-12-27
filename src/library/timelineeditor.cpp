#include "library/timelineeditor.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QScopeGuard>
#include <algorithm>
#include <cmath>
#include <utility>

#include "sources/soundsourceproxy.h"
#include "track/track.h"
#include "util/samplebuffer.h"

namespace mixxx {

TimelineSource TimelineSource::read(const QString& path,
        std::vector<float>* pPeaks,
        const std::atomic_bool* pCancel,
        Analysis* pAnalysis) {
    if (pAnalysis) {
        *pAnalysis = {};
    }
    if (pPeaks) {
        pPeaks->clear();
    }
    if (pCancel && pCancel->load()) {
        return {};
    }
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
    // AnalyzerThread starts its waveform at the first readable frame.
    result.m_summaryStart = readable.start();
    constexpr SINT kChunkFrames = 8192;
    SampleBuffer buffer(kChunkFrames * channels);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(channels));
    const auto total = remaining.length();
    std::optional<PhraseFeatures> analysis;
    if (pAnalysis) {
        if (!PhraseModel::embedded().valid() ||
                total > static_cast<SINT>(result.m_rate.value()) * 2 * 60 * 60) {
            return {};
        }
        analysis.emplace(result.m_rate.value(), channels, PhraseModel::embedded().layout());
    }
    const auto binCount = static_cast<size_t>(std::min<SINT>(total, 16384));
    std::vector<float> peaks(pPeaks ? binCount : 0);
    while (!remaining.empty()) {
        if (pCancel && pCancel->load()) {
            return {};
        }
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
        if (analysis && !analysis->append(samples)) {
            return {};
        }
        if (pPeaks) {
            const auto* sample = samples.data();
            for (auto frame = range.start(); frame < range.end(); ++frame) {
                const auto bin = static_cast<size_t>(
                        static_cast<uint64_t>(frame) * binCount / total);
                for (int channel = 0; channel < channels; ++channel, ++sample) {
                    peaks[bin] = std::max(peaks[bin], std::abs(*sample));
                }
            }
        }
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(samples.data()),
                static_cast<qsizetype>(samples.size_bytes())));
    }
    Analysis output;
    if (analysis) {
        const auto& model = PhraseModel::embedded();
        if (model.layout() == PhraseModel::Layout::Context) {
            output.scores = model.predict(
                    analysis->finishContext(pCancel, &output.levels), pCancel);
        } else {
            output.scores = model.predict(analysis->finish(pCancel, &output.levels), pCancel);
        }
        if (output.scores.empty()) {
            return {};
        }
    }
    result.m_fingerprint = hash.result();
    if (!result.isCurrent(path) || (pCancel && pCancel->load())) {
        return {};
    }
    if (pPeaks) {
        *pPeaks = std::move(peaks);
    }
    if (pAnalysis) {
        *pAnalysis = std::move(output);
    }
    return result;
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

TimelineEditor::Snapshot TimelineEditor::preview(
        const std::vector<MusicalTimeline::Point>& points) const {
    if (!m_draft || points.empty()) {
        return m_draft;
    }
    const auto request = m_draft->beginAnalysis(m_draft->job().analysisGeneration + 1);
    if (!request) {
        return {};
    }
    const auto radius = m_draft->identity().rate.value() * 0.25;
    std::vector<MusicalTimeline::Point> candidates;
    for (const auto& point : points) {
        if (point.kind != MusicalTimeline::Kind::SectionEdge ||
                point.source != MusicalTimeline::Source::Generated) {
            return {};
        }
        const auto& existing = m_draft->points();
        if (std::none_of(
                    existing.begin(), existing.end(), [&](const auto& entry) {
                        return point.id == entry.id ||
                                (entry.kind == point.kind &&
                                        std::abs(entry.frame - point.frame) <=
                                                radius);
                    })) {
            candidates.push_back(point);
        }
    }
    return request->publish(request->job(), candidates);
}

bool TimelineEditor::review(uint64_t revision, MusicalTimeline::Point proposal, Decision decision) {
    if (!m_draft || revision != m_draft->editRevision()) {
        return false;
    }
    const auto view = preview({proposal});
    if (!view ||
            std::find(view->points().begin(), view->points().end(), proposal) ==
                    view->points().end()) {
        return false;
    }
    if (decision == Decision::Accept) {
        proposal.source = MusicalTimeline::Source::Accepted;
        return edit(revision, std::move(proposal));
    }
    const auto radius = view->identity().rate.value() * 0.25;
    return stage(view->dismiss(revision,
            {proposal.id,
                    proposal.kind,
                    std::max(audio::kStartFramePos, proposal.frame - radius),
                    std::min(view->identity().end, proposal.frame + radius)}));
}

bool TimelineEditor::edit(uint64_t revision, MusicalTimeline::Point point) {
    return m_draft && stage(m_draft->edit(revision, std::move(point)));
}

bool TimelineEditor::dismiss(uint64_t revision, const MusicalTimeline::Dismissal& decision) {
    return m_draft && stage(m_draft->dismiss(revision, decision));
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

bool TimelineEditor::move(uint64_t revision, const QUuid& id, audio::FramePos frame, QString role) {
    if (!m_draft || !frame.isValid()) {
        return false;
    }
    const auto& points = m_draft->points();
    const auto selected = std::find_if(points.begin(),
            points.end(),
            [&id](const auto& point) { return point.id == id; });
    if (selected == points.end() ||
            (selected->frame == frame && selected->role == role &&
                    selected->source == MusicalTimeline::Source::Manual)) {
        return false;
    }
    for (const auto& point : points) {
        if (point.kind != selected->kind || point.id == id) {
            continue;
        }
        if (point.frame < selected->frame ? frame <= point.frame : frame >= point.frame) {
            return false;
        }
    }
    return edit(revision,
            {id,
                    frame,
                    selected->kind,
                    MusicalTimeline::Source::Manual,
                    std::move(role)});
}

bool TimelineEditor::remove(uint64_t revision, const QUuid& id) {
    if (!m_draft) {
        return false;
    }
    const auto& points = m_draft->points();
    const auto selected = std::find_if(points.begin(),
            points.end(),
            [&id](const auto& point) { return point.id == id; });
    if (selected == points.end()) {
        return false;
    }
    const auto frame = selected->frame;
    const auto radius = m_draft->identity().rate.value() * 0.02;
    auto first = std::max(audio::kStartFramePos, frame - radius);
    auto last = std::min(m_draft->identity().end, frame + radius);
    for (const auto& point : points) {
        if (point.kind != selected->kind || point.id == id) {
            continue;
        }
        // The dismissal includes its start and excludes its end. If the
        // midpoint rounds to the earlier point, split at the later one.
        const auto middle = frame + (point.frame - frame) * 0.5;
        if (point.frame < frame) {
            const auto boundary = middle > point.frame ? middle : frame;
            if (boundary > first) {
                first = boundary;
            }
        } else {
            const auto boundary = middle > frame ? middle : point.frame;
            if (boundary < last) {
                last = boundary;
            }
        }
    }
    return dismiss(revision, {id, selected->kind, first, last});
}

bool TimelineEditor::undo(uint64_t revision) {
    return restore(revision, m_undo, m_redo);
}

bool TimelineEditor::redo(uint64_t revision) {
    return restore(revision, m_redo, m_undo);
}

} // namespace mixxx
