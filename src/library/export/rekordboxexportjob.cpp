#include "library/export/rekordboxexportjob.h"

#include <QFileInfo>
#include <algorithm>
#include <utility>

#include "library/rekordbox/rekordboxconverter.h"
#include "library/rekordbox/rekordboxdevicewriter.h"
#include "moc_rekordboxexportjob.cpp"
#include "track/track.h"
#include "waveform/waveform.h"

namespace mixxx {

namespace {

std::vector<qint64> toRekordboxIds(const QList<TrackId>& trackIds) {
    std::vector<qint64> ids;
    ids.reserve(trackIds.size());
    for (const TrackId& trackId : trackIds) {
        ids.push_back(trackId.toVariant().toLongLong());
    }
    return ids;
}

} // anonymous namespace

RekordboxExportJob::RekordboxExportJob(
        QObject* pParent,
        TrackCollectionManager* pTrackCollectionManager,
        RekordboxExportRequest request)
        : LibraryExportJob(pParent, pTrackCollectionManager),
          m_request(std::move(request)) {
}

void RekordboxExportJob::run() {
    fetchIds(m_request);
    // Keep the names of the files stable if several tracks compete for one
    std::sort(m_trackRefs.begin(), m_trackRefs.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.getId() < rhs.getId();
    });

    // One additional step for writing the database
    int progress = 0;
    emit jobMaximum(static_cast<int>(m_trackRefs.size()) + 1);
    emit jobProgress(progress);

    int skippedTracks = 0;
    try {
        rekordbox::DeviceWriter writer(m_request.devicePath);
        for (const auto& trackRef : std::as_const(m_trackRefs)) {
            if (isCancelled()) {
                return;
            }
            const QString location = trackRef.getLocation();
            if (!rekordbox::DeviceWriter::isSupported(location) ||
                    !QFileInfo::exists(location) || !fetchTrack(trackRef)) {
                qInfo() << "Not exporting missing or unsupported file" << location;
                ++skippedTracks;
            } else {
                const double timingOffset = rekordbox::timingOffsetMillis(location);
                std::vector<rekordbox::WaveformColumn> waveform;
                if (m_pLastLoadedWaveform) {
                    waveform = rekordbox::convertWaveform(*m_pLastLoadedWaveform,
                            m_pLastLoadedTrack->getSampleRate(),
                            m_pLastLoadedTrack->getDuration(),
                            timingOffset);
                }
                writer.addTrack(rekordbox::convertTrack(*m_pLastLoadedTrack, timingOffset),
                        rekordbox::convertBeats(*m_pLastLoadedTrack, timingOffset),
                        waveform);
            }
            m_pLastLoadedTrack.reset();
            emit jobProgress(++progress);
        }

        for (const auto& [playlistId, name] : std::as_const(m_playlistIdsAndNames)) {
            if (isCancelled()) {
                return;
            }
            fetchPlaylist(playlistId, name);
            writer.addPlaylist(name, toRekordboxIds(m_lastLoadedPlaylistTrackIds));
        }
        if (!m_crateIds.isEmpty()) {
            const qint64 folderId = writer.addFolder(tr("Crates"));
            for (const CrateId& crateId : std::as_const(m_crateIds)) {
                if (isCancelled()) {
                    return;
                }
                fetchCrate(crateId);
                writer.addPlaylist(m_lastLoadedCrate.getName(),
                        toRekordboxIds(m_lastLoadedCrateTrackIds),
                        folderId);
            }
        }
        if (isCancelled()) {
            return;
        }
        writer.finish();
    } catch (const std::exception& e) {
        qWarning() << "Failed to export to rekordbox device:" << e.what();
        emit failed(QString::fromStdString(e.what()));
        return;
    }
    emit jobProgress(++progress);
    emit completed(static_cast<int>(m_trackRefs.size()) - skippedTracks,
            static_cast<int>(m_crateIds.size()),
            static_cast<int>(m_playlistIdsAndNames.size()),
            skippedTracks);
}

} // namespace mixxx
