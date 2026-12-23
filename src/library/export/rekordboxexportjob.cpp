#include "library/export/rekordboxexportjob.h"

#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <utility>

#include "library/rekordbox/rekordboxconverter.h"
#include "library/rekordbox/rekordboxdevicewriter.h"
#include "library/rekordbox/rekordboxxmlwriter.h"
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

/// Receives the converted tracks and playlists.
class Target {
  public:
    virtual ~Target() = default;
    virtual void addTrack(const ::Track& track,
            const Waveform* pWaveform,
            double timingOffset) = 0;
    /// Returns the id of the folder
    virtual qint64 addFolder(const QString& name) = 0;
    /// Tracks that have not been added are skipped.
    virtual void addPlaylist(const QString& name,
            const std::vector<qint64>& trackIds,
            qint64 folderId) = 0;
    virtual void finish() = 0;
};

class DeviceTarget : public Target {
  public:
    explicit DeviceTarget(const QString& path)
            : m_writer(path) {
    }

    void addTrack(const ::Track& track,
            const Waveform* pWaveform,
            double timingOffset) override {
        std::vector<rekordbox::WaveformColumn> waveform;
        if (pWaveform) {
            waveform = rekordbox::convertWaveform(*pWaveform,
                    track.getSampleRate(),
                    track.getDuration(),
                    timingOffset);
        }
        m_writer.addTrack(rekordbox::convertTrack(track, timingOffset),
                rekordbox::convertBeats(track, timingOffset),
                waveform);
    }
    qint64 addFolder(const QString& name) override {
        return m_writer.addFolder(name);
    }
    void addPlaylist(const QString& name,
            const std::vector<qint64>& trackIds,
            qint64 folderId) override {
        m_writer.addPlaylist(name, trackIds, folderId);
    }
    void finish() override {
        m_writer.finish();
    }

  private:
    rekordbox::DeviceWriter m_writer;
};

class XmlTarget : public Target {
  public:
    explicit XmlTarget(const QString& path)
            : m_path(path) {
    }

    void addTrack(const ::Track& track, const Waveform*, double timingOffset) override {
        auto record = rekordbox::convertTrack(track, timingOffset);
        if (record.analysis) {
            record.analysis->tempoMarkers = rekordbox::toTempoMarkers(
                    rekordbox::convertBeats(track, timingOffset));
        }
        m_trackIds.insert(record.id);
        m_library.tracks.push_back(std::move(record));
    }
    qint64 addFolder(const QString& name) override {
        rekordbox::Playlist folder;
        folder.id = static_cast<qint64>(m_library.playlists.size()) + 1;
        folder.isFolder = true;
        folder.name = name;
        m_library.playlists.push_back(folder);
        return folder.id;
    }
    void addPlaylist(const QString& name,
            const std::vector<qint64>& trackIds,
            qint64 folderId) override {
        rekordbox::Playlist playlist;
        playlist.id = static_cast<qint64>(m_library.playlists.size()) + 1;
        playlist.parentId = folderId;
        playlist.name = name;
        for (const qint64 trackId : trackIds) {
            if (m_trackIds.contains(trackId)) {
                playlist.trackIds.push_back(trackId);
            }
        }
        m_library.playlists.push_back(std::move(playlist));
    }
    void finish() override {
        QSaveFile file(m_path);
        if (!file.open(QIODevice::WriteOnly)) {
            throw std::runtime_error(file.errorString().toStdString());
        }
        rekordbox::writeXml(&file, m_library);
        if (!file.commit()) {
            throw std::runtime_error(file.errorString().toStdString());
        }
    }

  private:
    const QString m_path;
    rekordbox::Library m_library;
    QSet<qint64> m_trackIds;
};

std::unique_ptr<Target> createTarget(const RekordboxExportRequest& request) {
    switch (request.format) {
    case RekordboxExportRequest::Format::UsbDevice:
        return std::make_unique<DeviceTarget>(request.path);
    case RekordboxExportRequest::Format::Xml:
        return std::make_unique<XmlTarget>(request.path);
    }
    throw std::logic_error("unknown format");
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
        const auto pTarget = createTarget(m_request);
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
                pTarget->addTrack(*m_pLastLoadedTrack,
                        m_pLastLoadedWaveform.get(),
                        rekordbox::timingOffsetMillis(location));
            }
            m_pLastLoadedTrack.reset();
            emit jobProgress(++progress);
        }

        for (const auto& [playlistId, name] : std::as_const(m_playlistIdsAndNames)) {
            if (isCancelled()) {
                return;
            }
            fetchPlaylist(playlistId, name);
            pTarget->addPlaylist(name, toRekordboxIds(m_lastLoadedPlaylistTrackIds), 0);
        }
        if (!m_crateIds.isEmpty()) {
            const qint64 folderId = pTarget->addFolder(tr("Crates"));
            for (const CrateId& crateId : std::as_const(m_crateIds)) {
                if (isCancelled()) {
                    return;
                }
                fetchCrate(crateId);
                pTarget->addPlaylist(m_lastLoadedCrate.getName(),
                        toRekordboxIds(m_lastLoadedCrateTrackIds),
                        folderId);
            }
        }
        if (isCancelled()) {
            return;
        }
        pTarget->finish();
    } catch (const std::exception& e) {
        qWarning() << "Failed to export to rekordbox:" << e.what();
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
