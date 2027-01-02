#include "library/rekordbox/rekordboxxmlreader.h"

#include <QHash>
#include <QUrl>
#include <QXmlStreamReader>
#include <algorithm>
#include <stdexcept>

namespace mixxx {
namespace rekordbox {

namespace {

// Values of the "Type" attribute of POSITION_MARK. The others (fade-in,
// fade-out and load) have no counterpart in Mixxx.
constexpr int kMarkTypeCue = 0;
constexpr int kMarkTypeLoop = 4;

constexpr int kNodeTypeFolder = 0;

// 5 stars are stored as 255
constexpr int kRatingPerStar = 51;

/// Limits the recursion for malicious files.
constexpr int kMaxFolderDepth = 100;

constexpr double kMaxBpm = 1000;

QString toLocalPath(const QString& location) {
    // "file://localhost/C:/Music/a%20b.mp3" or "file://localhost/Users/..."
    QString path = location;
    for (const auto& prefix : {QLatin1String("file://localhost"), QLatin1String("file://")}) {
        if (path.startsWith(prefix, Qt::CaseInsensitive)) {
            path = QUrl::fromPercentEncoding(path.mid(prefix.size()).toUtf8());
            break;
        }
    }
    if (path.size() > 2 && path[0] == QChar('/') && path[2] == QChar(':')) {
        path.remove(0, 1); // Windows drive letter
    }
    return path;
}

class XmlReader {
  public:
    explicit XmlReader(QIODevice* pDevice)
            : m_xml(pDevice) {
    }

    Library read() {
        if (!m_xml.readNextStartElement() || m_xml.name() != QLatin1String("DJ_PLAYLISTS")) {
            throw std::runtime_error("not a rekordbox XML file");
        }
        while (m_xml.readNextStartElement()) {
            if (m_xml.name() == QLatin1String("COLLECTION")) {
                readCollection();
            } else if (m_xml.name() == QLatin1String("PLAYLISTS")) {
                // The root folder is not shown
                while (m_xml.readNextStartElement()) {
                    if (m_xml.name() == QLatin1String("NODE")) {
                        readFolder(0, 0);
                    } else {
                        m_xml.skipCurrentElement();
                    }
                }
            } else {
                m_xml.skipCurrentElement();
            }
        }
        if (m_xml.hasError()) {
            throw std::runtime_error(m_xml.errorString().toStdString());
        }
        return std::move(m_library);
    }

  private:
    void readCollection() {
        while (m_xml.readNextStartElement()) {
            if (m_xml.name() == QLatin1String("TRACK")) {
                readTrack();
            } else {
                m_xml.skipCurrentElement();
            }
        }
    }

    void readTrack() {
        const auto attributes = m_xml.attributes();
        const auto text = [&attributes](const char* name) {
            return attributes.value(QLatin1String(name)).toString();
        };
        Track track;
        track.id = text("TrackID").toLongLong();
        track.title = text("Name");
        track.artist = text("Artist");
        track.album = text("Album");
        track.genre = text("Genre");
        track.comment = text("Comments");
        track.key = text("Tonality");
        track.year = text("Year").toInt();
        track.trackNumber = text("TrackNumber").toInt();
        track.durationSeconds = static_cast<int>(text("TotalTime").toDouble());
        track.bitrate = text("BitRate").toInt();
        track.rating = std::clamp(text("Rating").toInt() / kRatingPerStar, 0, 5);
        track.bpm = text("AverageBpm").toDouble();
        track.color = readColor(text("Colour"));
        const QString location = text("Location");
        track.location = toLocalPath(location);

        Analysis analysis;
        while (m_xml.readNextStartElement()) {
            if (m_xml.name() == QLatin1String("TEMPO")) {
                const auto tempo = m_xml.attributes();
                const TempoMarker marker{
                        tempo.value(QLatin1String("Inizio")).toDouble() * 1000,
                        tempo.value(QLatin1String("Bpm")).toDouble()};
                // Implausible values would result in an endless number of beats
                if (marker.startMillis >= 0 && marker.bpm > 0 && marker.bpm <= kMaxBpm) {
                    analysis.tempoMarkers.push_back(marker);
                }
            } else if (m_xml.name() == QLatin1String("POSITION_MARK")) {
                readPositionMark(&analysis.cues);
            }
            m_xml.skipCurrentElement();
        }
        std::stable_sort(analysis.tempoMarkers.begin(),
                analysis.tempoMarkers.end(),
                [](const auto& lhs, const auto& rhs) {
                    return lhs.startMillis < rhs.startMillis;
                });
        std::stable_sort(analysis.cues.begin(),
                analysis.cues.end(),
                [](const auto& lhs, const auto& rhs) {
                    return lhs.startMillis < rhs.startMillis;
                });
        track.analysis = std::move(analysis);

        m_trackIdsByLocation.insert(location, track.id);
        m_library.tracks.push_back(std::move(track));
    }

    void readPositionMark(std::vector<Cue>* pCues) {
        const auto mark = m_xml.attributes();
        const int type = mark.value(QLatin1String("Type")).toInt();
        if (type != kMarkTypeCue && type != kMarkTypeLoop) {
            return;
        }
        Cue cue;
        cue.label = mark.value(QLatin1String("Name")).toString();
        cue.startMillis = mark.value(QLatin1String("Start")).toDouble() * 1000;
        if (type == kMarkTypeLoop) {
            cue.endMillis = mark.value(QLatin1String("End")).toDouble() * 1000;
        }
        bool ok = false;
        const int number = mark.value(QLatin1String("Num")).toInt(&ok);
        if (ok && number >= 0) {
            cue.hotCueIndex = number;
        }
        if (mark.hasAttribute(QLatin1String("Red"))) {
            cue.color = RgbColor::optional(
                    qRgb(mark.value(QLatin1String("Red")).toInt(),
                            mark.value(QLatin1String("Green")).toInt(),
                            mark.value(QLatin1String("Blue")).toInt()));
        }
        pCues->push_back(cue);
    }

    static RgbColor::optional_t readColor(const QString& text) {
        // "0xFF007F"
        bool ok = false;
        const uint code = text.toUInt(&ok, 16);
        return ok ? RgbColor::optional(code) : RgbColor::nullopt();
    }

    void readFolder(qint64 id, int depth) {
        if (depth > kMaxFolderDepth) {
            throw std::runtime_error("too many nested folders");
        }
        qint64 sortOrder = 0;
        while (m_xml.readNextStartElement()) {
            if (m_xml.name() != QLatin1String("NODE")) {
                m_xml.skipCurrentElement();
                continue;
            }
            const auto attributes = m_xml.attributes();
            Playlist playlist;
            playlist.id = ++m_lastPlaylistId;
            playlist.parentId = id;
            playlist.sortOrder = ++sortOrder;
            playlist.name = attributes.value(QLatin1String("Name")).toString();
            playlist.isFolder =
                    attributes.value(QLatin1String("Type")).toInt() == kNodeTypeFolder;
            if (playlist.isFolder) {
                const qint64 folderId = playlist.id;
                m_library.playlists.push_back(std::move(playlist));
                readFolder(folderId, depth + 1);
            } else {
                // The tracks are identified by either id (0) or location (1)
                const bool byLocation =
                        attributes.value(QLatin1String("KeyType")).toInt() == 1;
                while (m_xml.readNextStartElement()) {
                    if (m_xml.name() == QLatin1String("TRACK")) {
                        const QString key = m_xml.attributes()
                                                    .value(QLatin1String("Key"))
                                                    .toString();
                        playlist.trackIds.push_back(byLocation
                                        ? m_trackIdsByLocation.value(key, -1)
                                        : key.toLongLong());
                    }
                    m_xml.skipCurrentElement();
                }
                m_library.playlists.push_back(std::move(playlist));
            }
        }
    }

    QXmlStreamReader m_xml;
    Library m_library;
    QHash<QString, qint64> m_trackIdsByLocation;
    qint64 m_lastPlaylistId = 0;
};

} // anonymous namespace

Library readXml(QIODevice* pDevice) {
    return XmlReader(pDevice).read();
}

} // namespace rekordbox
} // namespace mixxx
