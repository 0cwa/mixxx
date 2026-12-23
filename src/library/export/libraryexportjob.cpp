#include "library/export/libraryexportjob.h"

#include <QtDebug>

#include "library/dao/analysisdao.h"
#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "moc_libraryexportjob.cpp"
#include "track/track.h"
#include "util/thread_affinity.h"
#include "waveform/waveformfactory.h"

namespace mixxx {

LibraryExportJob::LibraryExportJob(
        QObject* pParent,
        TrackCollectionManager* pTrackCollectionManager)
        : QThread{pParent},
          m_lastLoadedPlaylistId{0},
          m_cancellationRequested{0},
          m_pTrackCollectionManager{pTrackCollectionManager} {
    // Must be collocated with the TrackCollectionManager.
    if (pParent != nullptr) {
        DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(m_pTrackCollectionManager);
    } else {
        DEBUG_ASSERT(m_pTrackCollectionManager);
        moveToThread(m_pTrackCollectionManager->thread());
    }
}

// out-of-line declaration because we can't generate dtor in
// header with unique_ptr's of incomplete types.
LibraryExportJob::~LibraryExportJob() = default;

void LibraryExportJob::fetchIds(const LibraryExportRequest& request) {
    QMetaObject::invokeMethod(
            this,
            [this, &request] {
                loadIds(request.crateIdsToExport, request.playlistIdsToExport);
            },
            Qt::BlockingQueuedConnection);
}

bool LibraryExportJob::fetchTrack(const TrackRef& trackRef) {
    QMetaObject::invokeMethod(
            this,
            [this, &trackRef] { loadTrack(trackRef); },
            Qt::BlockingQueuedConnection);
    return m_pLastLoadedTrack != nullptr;
}

void LibraryExportJob::fetchCrate(const CrateId& crateId) {
    QMetaObject::invokeMethod(
            this,
            [this, &crateId] { loadCrate(crateId); },
            Qt::BlockingQueuedConnection);
}

void LibraryExportJob::fetchPlaylist(int playlistId, const QString& playlistName) {
    QMetaObject::invokeMethod(
            this,
            [this, playlistId, &playlistName] { loadPlaylist(playlistId, playlistName); },
            Qt::BlockingQueuedConnection);
}

bool LibraryExportJob::isCancelled() const {
    if (m_cancellationRequested.loadAcquire() == 0) {
        return false;
    }
    qInfo() << "Cancelling export";
    return true;
}

void LibraryExportJob::loadIds(const QSet<CrateId>& crateIds, const QSet<int>& playlistIds) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(m_pTrackCollectionManager);

    if (crateIds.isEmpty() && playlistIds.isEmpty()) {
        // No explicit crate or playlist ids specified, meaning we want to
        // export the whole library, plus all non-empty crates.  Start by
        // building a list of unique track refs from all directories in the
        // library.
        qDebug() << "Loading all track refs and crate ids...";
        QSet<TrackRef> trackRefs;
        const auto dirInfos = m_pTrackCollectionManager->internalCollection()
                                      ->getDirectoryDAO()
                                      .loadAllDirectories();
        for (const mixxx::FileInfo& dirInfo : dirInfos) {
            const auto trackRefsFromDir = m_pTrackCollectionManager
                                                  ->internalCollection()
                                                  ->getTrackDAO()
                                                  .getAllTrackRefs(dirInfo.toQDir());
            for (const auto& trackRef : trackRefsFromDir) {
                trackRefs.insert(trackRef);
            }
        }
        m_trackRefs = QList<TrackRef>{trackRefs.begin(), trackRefs.end()};

        qDebug() << "Identified" << m_trackRefs.size() << " tracks to export";

        // Convert a list of track refs to a list of track ids, and use that
        // to identify all crates that contain those tracks.
        QList<TrackId> trackIds;
        for (const auto& trackRef : trackRefs) {
            trackIds.append(trackRef.getId());
        }
        auto crateIdsOfTracks = m_pTrackCollectionManager->internalCollection()
                                        ->crates()
                                        .collectCrateIdsOfTracks(trackIds);
        m_crateIds = QList<CrateId>{crateIdsOfTracks.begin(), crateIdsOfTracks.end()};
        qDebug() << "Identified" << m_crateIds.size() << " crates to export";

        // Just export all playlists.
        m_playlistIdsAndNames = m_pTrackCollectionManager->internalCollection()
                                        ->getPlaylistDAO()
                                        .getPlaylists(PlaylistDAO::PLHT_NOT_HIDDEN);
        qDebug() << "Identified" << m_playlistIdsAndNames.size() << " playlists to export";
    } else {
        // Explicit crates/playlists have been specified to export.
        qDebug() << "Loading track refs from" << crateIds.size()
                 << "crate(s) and" << playlistIds.size() << "playlist(s)";
        m_crateIds = QList<CrateId>{crateIds.begin(), crateIds.end()};
        qDebug() << "Identified" << m_crateIds.size() << " crates to export";

        for (auto&& playlistIdAndName : m_pTrackCollectionManager
                        ->internalCollection()
                        ->getPlaylistDAO()
                        .getPlaylists(PlaylistDAO::PLHT_NOT_HIDDEN)) {
            if (playlistIds.contains(playlistIdAndName.first)) {
                m_playlistIdsAndNames.append(playlistIdAndName);
            }
        }
        qDebug() << "Identified" << m_playlistIdsAndNames.size() << " playlists to export";

        // Identify track refs from the specified crates and playlists.
        QSet<TrackRef> trackRefs;
        for (const auto& crateId : crateIds) {
            auto result = m_pTrackCollectionManager->internalCollection()
                                  ->crates()
                                  .selectCrateTracksSorted(crateId);
            while (result.next()) {
                const auto trackId = result.trackId();
                const auto location = m_pTrackCollectionManager->internalCollection()
                                              ->getTrackDAO()
                                              .getTrackLocation(trackId);
                trackRefs.insert(TrackRef::fromFilePath(location, trackId));
            }
        }

        for (const auto& playlistId : playlistIds) {
            const auto trackIds =
                    m_pTrackCollectionManager->internalCollection()
                            ->getPlaylistDAO()
                            .getTrackIds(playlistId);
            for (auto&& trackId : trackIds) {
                const auto location = m_pTrackCollectionManager->internalCollection()
                                              ->getTrackDAO()
                                              .getTrackLocation(trackId);
                trackRefs.insert(TrackRef::fromFilePath(location, trackId));
            }
        }

        m_trackRefs = QList<TrackRef>{trackRefs.begin(), trackRefs.end()};
        qDebug() << "Identified" << m_trackRefs.size() << " tracks to export";
    }
}

void LibraryExportJob::loadTrack(const TrackRef& trackRef) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(m_pTrackCollectionManager);

    // Load the track.
    qDebug() << "Loading track" << trackRef << "...";
    m_pLastLoadedTrack = m_pTrackCollectionManager->getTrackByRef(trackRef);

    m_pLastLoadedWaveform.reset();
    if (!m_pLastLoadedTrack) {
        return;
    }

    // Load high-resolution waveform from analysis info.
    auto& analysisDao = m_pTrackCollectionManager->internalCollection()->getAnalysisDAO();
    const auto waveformAnalyses = analysisDao.getAnalysesForTrackByType(
            m_pLastLoadedTrack->getId(), AnalysisDao::TYPE_WAVEFORM);
    if (!waveformAnalyses.isEmpty()) {
        const auto& waveformAnalysis = waveformAnalyses.first();
        m_pLastLoadedWaveform.reset(
                WaveformFactory::loadWaveformFromAnalysis(waveformAnalysis));
    }
}

void LibraryExportJob::loadCrate(const CrateId& crateId) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(m_pTrackCollectionManager);

    // Load crate details.
    qDebug() << "Loading crate" << crateId << "...";
    m_pTrackCollectionManager->internalCollection()->crates().readCrateById(
            crateId, &m_lastLoadedCrate);

    // Loop through all track ids in this crate and add to a list.
    auto result = m_pTrackCollectionManager->internalCollection()
                          ->crates()
                          .selectCrateTracksSorted(crateId);
    m_lastLoadedCrateTrackIds.clear();
    while (result.next()) {
        m_lastLoadedCrateTrackIds.append(result.trackId());
    }
}

void LibraryExportJob::loadPlaylist(int playlistId, const QString& playlistName) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(m_pTrackCollectionManager);

    // Load playlist details.
    qDebug() << "Loading playlist" << playlistId << "(" << playlistName << ")" << "...";
    m_lastLoadedPlaylistId = playlistId;
    m_lastLoadedPlaylistName = playlistName;
    m_lastLoadedPlaylistTrackIds =
            m_pTrackCollectionManager->internalCollection()
                    ->getPlaylistDAO()
                    .getTrackIdsInPlaylistOrder(playlistId);
}

void LibraryExportJob::slotCancel() {
    m_cancellationRequested = 1;
}

} // namespace mixxx
