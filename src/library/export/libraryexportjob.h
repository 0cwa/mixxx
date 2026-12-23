#pragma once

#include <QAtomicInteger>
#include <QList>
#include <QPair>
#include <QSet>
#include <QThread>
#include <memory>

#include "library/export/libraryexportrequest.h"
#include "library/trackset/crate/crate.h"
#include "library/trackset/crate/crateid.h"
#include "track/track_decl.h"
#include "track/trackid.h"
#include "track/trackref.h"

class TrackCollectionManager;
class Waveform;

namespace mixxx {

/// Base class of the jobs that export the Mixxx library to other software.
///
/// Implementations override run(), which is executed in a thread of its own.
/// The Mixxx database can only be accessed on the thread of the track
/// collection manager. The fetch...() functions do that and wait until the
/// result is stored in the corresponding member variable.
class LibraryExportJob : public QThread {
    Q_OBJECT
  public:
    LibraryExportJob(
            QObject* pParent,
            TrackCollectionManager* pTrackCollectionManager);

    ~LibraryExportJob() override;

  signals:
    /// Informs of the maximum number that will be emitted to convey progress.
    void jobMaximum(int maximum);

    /// Informs of progress through the job, up to the pre-signalled maximum.
    void jobProgress(int progress);

    /// Inform of a completed export job.
    void completed(int numTracksExported,
            int numCratesExported,
            int numPlaylistsExported,
            int numTracksSkipped);

    /// Inform of a failed export job.
    void failed(const QString& message);

  public slots:
    /// Request cancellation of any running export job.
    void slotCancel();

  protected:
    void fetchIds(const LibraryExportRequest& request);
    /// Returns false if the track isn't available
    bool fetchTrack(const TrackRef& trackRef);
    void fetchCrate(const CrateId& crateId);
    void fetchPlaylist(int playlistId, const QString& playlistName);
    bool isCancelled() const;

    QList<TrackRef> m_trackRefs;
    QList<CrateId> m_crateIds;
    QList<QPair<int, QString>> m_playlistIdsAndNames;

    TrackPointer m_pLastLoadedTrack;
    std::unique_ptr<Waveform> m_pLastLoadedWaveform;
    Crate m_lastLoadedCrate;
    QList<TrackId> m_lastLoadedCrateTrackIds;
    int m_lastLoadedPlaylistId;
    QString m_lastLoadedPlaylistName;
    QList<TrackId> m_lastLoadedPlaylistTrackIds;

  private:
    void loadIds(const QSet<CrateId>& crateIds, const QSet<int>& playlistIds);
    void loadTrack(const TrackRef& trackRef);
    void loadCrate(const CrateId& crateId);
    void loadPlaylist(int playlistId, const QString& playlistName);

    QAtomicInteger<int> m_cancellationRequested;
    TrackCollectionManager* const m_pTrackCollectionManager;
};

} // namespace mixxx
