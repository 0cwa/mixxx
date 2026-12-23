#include "library/rekordbox/rekordboxxmlwriter.h"

#include <QFileInfo>
#include <QHash>
#include <QUrl>
#include <QXmlStreamWriter>
#include <stdexcept>

#include "util/versionstore.h"

namespace mixxx {
namespace rekordbox {

namespace {

constexpr int kRatingPerStar = 51;

QString toSeconds(double millis) {
    return QString::number(millis / 1000, 'f', 3);
}

QString toBpm(double bpm) {
    return QString::number(bpm, 'f', 2);
}

/// Control characters can't be represented in XML at all
QString toText(const QString& text) {
    QString result;
    result.reserve(text.size());
    for (const QChar c : text) {
        if (c.unicode() >= 0x20 || c == QChar('\t') || c == QChar('\n') || c == QChar('\r')) {
            result += c;
        }
    }
    return result;
}

QString toLocation(const QString& path) {
    // The slashes and the colon of a drive letter must not be encoded
    return QStringLiteral("file://localhost") +
            (path.startsWith(QChar('/')) ? QString() : QStringLiteral("/")) +
            QString::fromLatin1(QUrl::toPercentEncoding(path, "/:"));
}

class XmlWriter {
  public:
    XmlWriter(QIODevice* pDevice, const Library& library)
            : m_xml(pDevice),
              m_library(library) {
        for (const Playlist& playlist : library.playlists) {
            m_childrenByParent[playlist.parentId].append(&playlist);
        }
    }

    void write() {
        m_xml.setAutoFormatting(true);
        m_xml.writeStartDocument();
        m_xml.writeStartElement(QStringLiteral("DJ_PLAYLISTS"));
        writeAttribute("Version", QStringLiteral("1.0.0"));
        m_xml.writeStartElement(QStringLiteral("PRODUCT"));
        writeAttribute("Name", QStringLiteral("Mixxx"));
        writeAttribute("Version", VersionStore::version());
        writeAttribute("Company", QStringLiteral("Mixxx"));
        m_xml.writeEndElement();

        m_xml.writeStartElement(QStringLiteral("COLLECTION"));
        writeAttribute("Entries", QString::number(m_library.tracks.size()));
        for (const Track& track : m_library.tracks) {
            writeTrack(track);
        }
        m_xml.writeEndElement();

        m_xml.writeStartElement(QStringLiteral("PLAYLISTS"));
        writeFolder(QStringLiteral("ROOT"), 0);
        m_xml.writeEndElement();

        m_xml.writeEndElement();
        m_xml.writeEndDocument();
        if (m_xml.hasError()) {
            throw std::runtime_error("failed to write the file");
        }
    }

  private:
    void writeAttribute(const char* name, const QString& value) {
        m_xml.writeAttribute(QLatin1String(name), toText(value));
    }

    void writeTrack(const Track& track) {
        m_xml.writeStartElement(QStringLiteral("TRACK"));
        writeAttribute("TrackID", QString::number(track.id));
        writeAttribute("Name", track.title);
        writeAttribute("Artist", track.artist);
        writeAttribute("Composer", QString());
        writeAttribute("Album", track.album);
        writeAttribute("Grouping", QString());
        writeAttribute("Genre", track.genre);
        writeAttribute("Kind",
                QFileInfo(track.location).suffix().toUpper() + QStringLiteral(" File"));
        writeAttribute("Size", QString::number(track.fileSize));
        writeAttribute("TotalTime", QString::number(track.durationSeconds));
        writeAttribute("DiscNumber", QStringLiteral("0"));
        writeAttribute("TrackNumber", QString::number(track.trackNumber));
        writeAttribute("Year", QString::number(track.year));
        writeAttribute("AverageBpm", toBpm(track.bpm));
        writeAttribute("DateAdded", track.dateAdded.toString(Qt::ISODate));
        writeAttribute("BitRate", QString::number(track.bitrate));
        writeAttribute("SampleRate", QString::number(track.sampleRate));
        writeAttribute("Comments", track.comment);
        writeAttribute("PlayCount", QString::number(track.playCount));
        writeAttribute("Rating", QString::number(track.rating * kRatingPerStar));
        writeAttribute("Location", toLocation(track.location));
        writeAttribute("Remixer", QString());
        writeAttribute("Tonality", track.key);
        writeAttribute("Label", QString());
        writeAttribute("Mix", QString());
        if (track.color) {
            writeAttribute("Colour",
                    QStringLiteral("0x") +
                            QStringLiteral("%1")
                                    .arg(static_cast<QRgb>(*track.color), 6, 16, QChar('0'))
                                    .toUpper());
        }
        if (track.analysis) {
            for (const TempoMarker& marker : track.analysis->tempoMarkers) {
                m_xml.writeStartElement(QStringLiteral("TEMPO"));
                writeAttribute("Inizio", toSeconds(marker.startMillis));
                writeAttribute("Bpm", toBpm(marker.bpm));
                writeAttribute("Metro", QStringLiteral("4/4"));
                writeAttribute("Battito", QString::number(marker.numberInBar));
                m_xml.writeEndElement();
            }
            for (const Cue& cue : track.analysis->cues) {
                writeCue(cue);
            }
        }
        m_xml.writeEndElement();
    }

    void writeCue(const Cue& cue) {
        m_xml.writeStartElement(QStringLiteral("POSITION_MARK"));
        writeAttribute("Name", cue.label);
        writeAttribute("Type", cue.endMillis ? QStringLiteral("4") : QStringLiteral("0"));
        writeAttribute("Start", toSeconds(cue.startMillis));
        if (cue.endMillis) {
            writeAttribute("End", toSeconds(*cue.endMillis));
        }
        writeAttribute("Num", QString::number(cue.hotCueIndex.value_or(-1)));
        if (cue.color) {
            writeAttribute("Red", QString::number(qRed(*cue.color)));
            writeAttribute("Green", QString::number(qGreen(*cue.color)));
            writeAttribute("Blue", QString::number(qBlue(*cue.color)));
        }
        m_xml.writeEndElement();
    }

    void writeFolder(const QString& name, qint64 id) {
        const auto children = m_childrenByParent.value(id);
        m_xml.writeStartElement(QStringLiteral("NODE"));
        writeAttribute("Type", QStringLiteral("0"));
        writeAttribute("Name", name);
        writeAttribute("Count", QString::number(children.size()));
        for (const Playlist* pPlaylist : children) {
            if (pPlaylist->isFolder) {
                writeFolder(pPlaylist->name, pPlaylist->id);
                continue;
            }
            m_xml.writeStartElement(QStringLiteral("NODE"));
            writeAttribute("Name", pPlaylist->name);
            writeAttribute("Type", QStringLiteral("1"));
            writeAttribute("KeyType", QStringLiteral("0"));
            writeAttribute("Entries", QString::number(pPlaylist->trackIds.size()));
            for (const qint64 trackId : pPlaylist->trackIds) {
                m_xml.writeStartElement(QStringLiteral("TRACK"));
                writeAttribute("Key", QString::number(trackId));
                m_xml.writeEndElement();
            }
            m_xml.writeEndElement();
        }
        m_xml.writeEndElement();
    }

    QXmlStreamWriter m_xml;
    const Library& m_library;
    QHash<qint64, QList<const Playlist*>> m_childrenByParent;
};

} // anonymous namespace

void writeXml(QIODevice* pDevice, const Library& library) {
    XmlWriter(pDevice, library).write();
}

} // namespace rekordbox
} // namespace mixxx
