#pragma once

#include <QDateTime>
#include <atomic>
#include <optional>
#include <vector>

#include "analyzer/phrasemodel.h"
#include "library/dao/trackstructuredao.h"

class TrackDAO;

namespace mixxx {

class TimelineSource final {
  public:
    struct Analysis {
        std::vector<PhraseModel::Output> scores;
        std::vector<PhraseFeatures::Levels> levels;
    };
    static TimelineSource read(const QString& path,
            std::vector<float>* pPeaks = nullptr,
            const std::atomic_bool* pCancel = nullptr,
            Analysis* pAnalysis = nullptr);
    bool isCurrent(const QString& path) const;
    bool operator==(const TimelineSource&) const = default;
    qint64 summaryStart() const {
        return m_summaryStart;
    }

  private:
    friend class ::TrackDAO;
    QString m_path;
    qint64 m_size{0};
    QDateTime m_modified;
    QDateTime m_metadataChanged;
    QByteArray m_fingerprint;
    audio::SampleRate m_rate;
    audio::FramePos m_end;
    qint64 m_summaryStart{0};
};

class TimelineEditor final {
  public:
    enum class Status { Ready,
        Unavailable,
        Replaced,
        Unsupported,
        Invalid,
        SqlError };
    using Snapshot = MusicalTimeline::Snapshot;

    Status status() const {
        return m_status;
    }
    const Snapshot& snapshot() const {
        return m_draft;
    }
    bool modified() const {
        return m_draft != m_saved;
    }
    bool canUndo() const {
        return !m_undo.empty();
    }
    bool canRedo() const {
        return !m_redo.empty();
    }
    bool matches(const TimelineSource& source) const {
        return m_draft && m_source == source;
    }

    enum class Decision { Accept,
        Dismiss };
    Snapshot preview(const std::vector<MusicalTimeline::Point>& points) const;
    bool review(uint64_t revision, MusicalTimeline::Point proposal, Decision decision);
    bool edit(uint64_t revision, MusicalTimeline::Point point);
    bool dismiss(uint64_t revision, const MusicalTimeline::Dismissal& decision);
    bool setMeter(uint64_t revision, std::vector<MusicalTimeline::MeterSection> sections);
    bool move(uint64_t revision, const QUuid& id, audio::FramePos frame, QString role);
    bool remove(uint64_t revision, const QUuid& id);
    bool undo(uint64_t revision);
    bool redo(uint64_t revision);

  private:
    friend class ::TrackDAO;
    explicit TimelineEditor(Status status)
            : m_status(status) {
    }
    bool stage(Snapshot next);
    bool restore(uint64_t revision, std::vector<Snapshot>& from, std::vector<Snapshot>& to);

    Status m_status;
    TimelineSource m_source;
    std::optional<TrackStructureDao::ReadResult> m_before;
    Snapshot m_saved;
    Snapshot m_draft;
    // History belongs to the open editing session. Reopening starts with
    // the last committed snapshot, including accepted and dismissed edits.
    std::vector<Snapshot> m_undo;
    std::vector<Snapshot> m_redo;
};

} // namespace mixxx
