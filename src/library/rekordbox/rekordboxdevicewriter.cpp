#include "library/rekordbox/rekordboxdevicewriter.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QtDebug>
#include <stdexcept>

#include "library/rekordbox/rekordboxexport.h"
#include "library/rekordbox/rekordboxonelibrarywriter.h"
#include "library/rekordbox/rekordboxpdbreader.h"
#include "library/rekordbox/rekordboxpdbwriter.h"
#include "library/rekordbox/rekordboxsqlreader.h"

namespace mixxx {
namespace rekordbox {

namespace {

const QString kDatabaseDir = QStringLiteral("PIONEER/rekordbox");
const QString kPdbFile = QStringLiteral("export.pdb");
const QString kOneLibraryFile = QStringLiteral("exportLibrary.db");
const QString kManifestFile = QStringLiteral("mixxx-export.json");

/// Everything in kDatabaseDir that describes the library of the device.
/// Files we don't write would refer to the previous library, so they must not
/// remain.
const QStringList kDatabaseFiles = {
        kPdbFile,
        QStringLiteral("exportExt.pdb"),
        kOneLibraryFile,
        QStringLiteral("exportLibrary.db-wal"),
        QStringLiteral("exportLibrary.db-shm"),
        QStringLiteral("exportLibrary.db-journal"),
        QStringLiteral("exportSyncCore.db"),
        QStringLiteral("exportSyncCore.db-wal"),
        QStringLiteral("exportSyncCore.db-shm"),
        QStringLiteral("exportSyncCore.db-journal"),
        QStringLiteral("playlists3.sync"),
        QStringLiteral("playlists3Plus.sync"),
};

constexpr int kMaxDirNameLength = 48;
constexpr int kMaxFileNameLength = 120;

[[noreturn]] void fail(const QString& path, const QString& reason) {
    throw std::runtime_error(QString(path + QStringLiteral(": ") + reason).toStdString());
}

void makePath(const QDir& dir, const QString& path) {
    if (!dir.mkpath(path)) {
        fail(dir.filePath(path), QStringLiteral("could not create directory"));
    }
}

void writeFile(const QString& path, const QByteArray& contents) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() ||
            !file.commit()) {
        fail(path, file.errorString());
    }
}

QByteArray hashOfFile(const QString& path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha1);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
        return {};
    }
    return hash.result().toHex();
}

QJsonObject readManifest(const QDir& databaseDir) {
    QFile file(databaseDir.filePath(kManifestFile));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool isOwnDatabase(const QDir& databaseDir, const QJsonObject& manifest, const QString& name) {
    const auto hash = manifest.value(QLatin1String("databases")).toObject().value(name).toString();
    return !hash.isEmpty() &&
            hash.toLatin1() == hashOfFile(databaseDir.filePath(name));
}

/// "a/b.mp3" -> "a/b (2).mp3"
QString withNumber(const QString& name, int number) {
    if (number == 1) {
        return name;
    }
    const QString suffix = QChar('.') + QFileInfo(name).suffix();
    return name.chopped(suffix.size()) + QStringLiteral(" (%1)").arg(number) + suffix;
}

} // anonymous namespace

DeviceWriter::DeviceWriter(const QString& devicePath)
        : m_deviceDir(devicePath) {
    if (!m_deviceDir.exists()) {
        fail(devicePath, QStringLiteral("does not exist"));
    }
    makePath(m_deviceDir, kDatabaseDir);
    const auto manifest = readManifest(QDir(m_deviceDir.filePath(kDatabaseDir)));
    const auto files = manifest.value(QLatin1String("files")).toArray();
    for (const auto& file : files) {
        m_ownFiles.insert(file.toString());
    }
}

// static
bool DeviceWriter::hasForeignLibrary(const QString& devicePath) {
    const QDir databaseDir(QDir(devicePath).filePath(kDatabaseDir));
    const auto manifest = readManifest(databaseDir);
    for (const auto& name : {kPdbFile, kOneLibraryFile}) {
        if (databaseDir.exists(name) && !isOwnDatabase(databaseDir, manifest, name)) {
            return true;
        }
    }
    return false;
}

// static
bool DeviceWriter::isSupported(const QString& location) {
    return fileType(location) != 0;
}

QString DeviceWriter::copyAudioFile(const Track& track) {
    const QFileInfo source(track.location);
    if (!source.isFile()) {
        fail(track.location, QStringLiteral("does not exist"));
    }
    const QString directory = QStringLiteral("/Contents/") +
            toFatName(track.artist.isEmpty() ? QStringLiteral("UnknownArtist") : track.artist,
                    kMaxDirNameLength) +
            QChar('/') +
            toFatName(track.album.isEmpty() ? QStringLiteral("UnknownAlbum") : track.album,
                    kMaxDirNameLength);
    const QString name = toFatName(source.fileName(), kMaxFileNameLength);

    for (int number = 1;; ++number) {
        const QString path = directory + QChar('/') + withNumber(name, number);
        // Different paths can lead to the same directory for the analysis
        // files, which players calculate from the path.
        if (m_audioPaths.contains(path.toLower()) ||
                m_analysisDirectories.contains(analysisDirectory(path))) {
            continue;
        }
        const QFileInfo target(m_deviceDir.filePath(path.mid(1)));
        const bool isCurrent = target.isFile() && target.size() == source.size() &&
                // FAT stores the time with a resolution of 2 seconds
                target.lastModified().addSecs(2) >= source.lastModified();
        if (target.exists() && !isCurrent && !m_ownFiles.contains(path)) {
            // Keep the file of somebody else
            continue;
        }
        if (!isCurrent) {
            makePath(m_deviceDir, directory.mid(1));
            // Never leave an incomplete file behind under the final name
            const QString partPath = target.filePath() + QStringLiteral(".part");
            QFile::remove(partPath);
            QFile sourceFile(source.filePath());
            if (!sourceFile.copy(partPath)) {
                const QString reason = sourceFile.errorString();
                QFile::remove(partPath);
                fail(target.filePath(), reason);
            }
            // The copy inherits the permissions, which may be read-only
            QFile partFile(partPath);
            partFile.setPermissions(partFile.permissions() | QFileDevice::WriteOwner);
            if ((target.exists() && !QFile::remove(target.filePath())) ||
                    !partFile.rename(target.filePath())) {
                const QString reason = partFile.errorString();
                QFile::remove(partPath);
                fail(target.filePath(), reason);
            }
            m_ownFiles.insert(path);
        }
        m_audioPaths.insert(path.toLower());
        return path;
    }
}

void DeviceWriter::addTrack(Track track,
        const std::vector<GridBeat>& beats,
        const std::vector<WaveformColumn>& waveform) {
    if (m_trackIds.contains(track.id)) {
        return;
    }
    const QString audioPath = copyAudioFile(track);
    const QString analysisDir = analysisDirectory(audioPath);
    makePath(m_deviceDir, analysisDir.mid(1));
    const QString analysisPath = analysisDir + QStringLiteral("/ANLZ0000");
    const QString localPath = m_deviceDir.filePath(analysisPath.mid(1));
    if (!m_ownFiles.contains(audioPath)) {
        // The file was already there, probably with cues of its own
        for (const auto& suffix : {QStringLiteral(".DAT"),
                     QStringLiteral(".EXT"),
                     QStringLiteral(".2EX")}) {
            const QString backupPath = localPath + suffix + QStringLiteral(".bak");
            if (QFile::exists(localPath + suffix) && !QFile::exists(backupPath) &&
                    !QFile::rename(localPath + suffix, backupPath)) {
                fail(backupPath, QStringLiteral("could not create a backup"));
            }
        }
    }
    const auto files = writeAnlz(audioPath,
            beats,
            track.analysis ? track.analysis->cues : std::vector<Cue>{},
            waveform);
    writeFile(localPath + QStringLiteral(".DAT"), files.dat);
    writeFile(localPath + QStringLiteral(".EXT"), files.ext);
    writeFile(localPath + QStringLiteral(".2EX"), files.twoEx);

    m_analysisDirectories.insert(analysisDir);
    m_trackIds.insert(track.id);
    track.location = audioPath;
    track.analyzePath = analysisPath + QStringLiteral(".DAT");
    m_library.tracks.push_back(std::move(track));
}

qint64 DeviceWriter::addFolder(const QString& name) {
    Playlist folder;
    folder.id = static_cast<qint64>(m_library.playlists.size()) + 1;
    folder.sortOrder = folder.id;
    folder.isFolder = true;
    folder.name = name;
    m_library.playlists.push_back(folder);
    return folder.id;
}

void DeviceWriter::addPlaylist(const QString& name,
        const std::vector<qint64>& trackIds,
        qint64 folderId) {
    Playlist playlist;
    playlist.id = static_cast<qint64>(m_library.playlists.size()) + 1;
    playlist.parentId = folderId;
    playlist.sortOrder = playlist.id;
    playlist.name = name;
    for (const qint64 trackId : trackIds) {
        if (m_trackIds.contains(trackId)) {
            playlist.trackIds.push_back(trackId);
        }
    }
    m_library.playlists.push_back(std::move(playlist));
}

void DeviceWriter::writeManifest(const QHash<QString, QByteArray>& databaseHashes) const {
    QJsonObject databases;
    for (auto it = databaseHashes.constBegin(); it != databaseHashes.constEnd(); ++it) {
        databases.insert(it.key(), QString::fromLatin1(it.value()));
    }
    QStringList files(m_ownFiles.constBegin(), m_ownFiles.constEnd());
    files.sort();
    const QJsonObject manifest{
            {QStringLiteral("databases"), databases},
            {QStringLiteral("files"), QJsonArray::fromStringList(files)}};
    writeFile(m_deviceDir.filePath(kDatabaseDir + QChar('/') + kManifestFile),
            QJsonDocument(manifest).toJson());
}

void DeviceWriter::finish() {
    const QDir databaseDir(m_deviceDir.filePath(kDatabaseDir));

    // Prepare the new files before touching the old ones
    const QByteArray pdb = writePdb(m_library);
    const auto parsed = readPdb(pdb, QString());
    if (parsed.tracks.size() != m_library.tracks.size() ||
            parsed.playlists.size() != m_library.playlists.size()) {
        throw std::runtime_error("the exported database is incomplete");
    }

    const QString newSuffix = QStringLiteral(".new");
    writeFile(databaseDir.filePath(kPdbFile + newSuffix), pdb);
    const QString oneLibraryPath = databaseDir.filePath(kOneLibraryFile + newSuffix);
    writeOneLibrary(m_library, oneLibraryPath, m_deviceDir.dirName());
    const auto parsedOneLibrary = readOneLibrary(oneLibraryPath, QString());
    if (parsedOneLibrary.tracks.size() != m_library.tracks.size() ||
            parsedOneLibrary.playlists.size() != m_library.playlists.size()) {
        throw std::runtime_error("the exported OneLibrary database is incomplete");
    }
    const QStringList newFiles = {kPdbFile, kOneLibraryFile};

    const bool isForeign = hasForeignLibrary(m_deviceDir.path());
    const QString backupSuffix = QStringLiteral(".") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) +
            QStringLiteral(".bak");
    for (const auto& name : kDatabaseFiles) {
        if (!databaseDir.exists(name)) {
            continue;
        }
        if (isForeign) {
            if (!QFile::rename(databaseDir.filePath(name),
                        databaseDir.filePath(name + backupSuffix))) {
                fail(databaseDir.filePath(name), QStringLiteral("could not create a backup"));
            }
            qInfo() << "Kept previous rekordbox database as" << name + backupSuffix;
        } else if (!QFile::remove(databaseDir.filePath(name))) {
            fail(databaseDir.filePath(name), QStringLiteral("could not be replaced"));
        }
    }

    QHash<QString, QByteArray> hashes;
    for (const auto& name : newFiles) {
        const QString path = databaseDir.filePath(name);
        if (!QFile::rename(path + newSuffix, path)) {
            fail(path, QStringLiteral("could not be written"));
        }
        hashes.insert(name, hashOfFile(path));
    }
    writeManifest(hashes);
}

} // namespace rekordbox
} // namespace mixxx
