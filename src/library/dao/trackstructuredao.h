#pragma once

#include <QSqlDatabase>

#include "track/musicaltimeline.h"

namespace mixxx {

class TrackStructureDao final {
  public:
    enum class ReadStatus { Found,
        Missing,
        Unsupported,
        Invalid,
        SqlError };
    enum class WriteStatus { Written,
        Conflict,
        Invalid,
        SqlError };

    class ReadResult {
      public:
        ReadStatus status() const {
            return m_status;
        }
        const MusicalTimeline::Snapshot& snapshot() const {
            return m_snapshot;
        }

      private:
        friend class TrackStructureDao;
        ReadResult(ReadStatus status, TrackId track)
                : m_status(status),
                  m_track(track) {
        }

        ReadStatus m_status;
        TrackId m_track;
        MusicalTimeline::Snapshot m_snapshot;
        QByteArray m_payload;
    };

    explicit TrackStructureDao(QSqlDatabase database);
    ReadResult load(TrackId track) const;
    WriteStatus save(const ReadResult& before, const MusicalTimeline& after) const;

  private:
    QSqlDatabase m_database;
};

} // namespace mixxx
