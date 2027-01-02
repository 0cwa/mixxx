#pragma once

#include "library/dao/dao.h"
#include "track/cue.h"
#include "track/trackid.h"

#define CUE_TABLE "cues"

class Cue;

class CueDAO : public DAO {
  public:
    ~CueDAO() override = default;

    QList<CuePointer> getCuesForTrack(TrackId trackId) const;

    class PendingSaves final {
      public:
        void acknowledgeCommit();

      private:
        friend class CueDAO;
        struct Write {
            std::weak_ptr<Cue> cue;
            DbId id;
            quint64 revision;
        };
        QList<Write> m_writes;
    };

    [[nodiscard]] bool saveTrackCues(TrackId trackId,
            const QList<CuePointer>& cueList,
            PendingSaves* pending) const;
    bool deleteCuesForTrack(TrackId trackId) const;
    bool deleteCuesForTracks(const QList<TrackId>& trackIds) const;

  private:
    DbId saveCue(TrackId trackId,
            const CuePointer& cue,
            PendingSaves* pending) const;
};
