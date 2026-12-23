#pragma once

#include <QByteArray>
#include <QDir>
#include <QHash>
#include <QSet>
#include <QString>
#include <vector>

#include "library/rekordbox/rekordboxanlzwriter.h"
#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Writes tracks and playlists onto a device that can be used with Pioneer DJ
/// and AlphaTheta players.
///
/// The databases of the device are only replaced by finish(). Until then the
/// device can still be used with its previous contents. Databases that have
/// not been written by this class are kept as a backup, and audio files that
/// have not been written by this class are never overwritten or deleted.
///
/// All functions throw std::runtime_error on failure.
class DeviceWriter {
  public:
    explicit DeviceWriter(const QString& devicePath);

    /// Whether the device contains a library that was not written by Mixxx.
    static bool hasForeignLibrary(const QString& devicePath);

    /// Whether players can play a file with this name.
    static bool isSupported(const QString& location);

    /// Copies the audio file and writes the analysis files.
    void addTrack(Track track,
            const std::vector<GridBeat>& beats,
            const std::vector<WaveformColumn>& waveform);

    /// Adds a folder to the top level and returns its id.
    qint64 addFolder(const QString& name);

    /// Tracks that have not been added are skipped.
    void addPlaylist(const QString& name,
            const std::vector<qint64>& trackIds,
            qint64 folderId = 0);

    void finish();

  private:
    /// Copies the file unless that has been done before. Returns the path
    /// relative to the device, starting with a slash.
    QString copyAudioFile(const Track& track);
    void writeManifest(const QHash<QString, QByteArray>& databaseHashes) const;

    const QDir m_deviceDir;
    Library m_library;
    QSet<qint64> m_trackIds;
    /// Lower case, because the file systems are not case-sensitive
    QSet<QString> m_audioPaths;
    QSet<QString> m_analysisDirectories;
    /// Audio files on the device that were copied by us, now or before.
    QSet<QString> m_ownFiles;
};

} // namespace rekordbox
} // namespace mixxx
