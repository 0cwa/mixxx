// The constants were derived from the documentation and source code of rbxport
// (https://github.com/chrisle/rbxport), copyright (c) 2026 Chris Le, which is
// licensed under the GNU General Public License, version 2 or later.

#include "library/rekordbox/rekordboxexport.h"

#include <QFileInfo>
#include <QSet>
#include <limits>

namespace mixxx {
namespace rekordbox {

const std::array<QString, 8> kColorNames = {
        QStringLiteral("Pink"),
        QStringLiteral("Red"),
        QStringLiteral("Orange"),
        QStringLiteral("Yellow"),
        QStringLiteral("Green"),
        QStringLiteral("Aqua"),
        QStringLiteral("Blue"),
        QStringLiteral("Purple"),
};

const std::array<MenuItem, 27> kMenuItems = {{
        {1, 128, "GENRE"},
        {2, 129, "ARTIST"},
        {3, 130, "ALBUM"},
        {4, 131, "TRACK"},
        {5, 133, "BPM"},
        {6, 134, "RATING"},
        {7, 135, "YEAR"},
        {8, 136, "REMIXER"},
        {9, 137, "LABEL"},
        {10, 138, "ORIGINAL ARTIST"},
        {11, 139, "KEY"},
        {12, 141, "CUE"},
        {13, 142, "COLOR"},
        {14, 146, "TIME"},
        {15, 147, "BITRATE"},
        {16, 148, "FILE NAME"},
        {17, 132, "PLAYLIST"},
        {18, 152, "HOT CUE BANK"},
        {19, 149, "HISTORY"},
        {20, 145, "SEARCH"},
        {21, 150, "COMMENTS"},
        {22, 140, "DATE ADDED"},
        {23, 151, "DJ PLAY COUNT"},
        {24, 144, "FOLDER"},
        {25, 161, "DEFAULT"},
        {26, 162, "ALPHABET"},
        {27, 170, "MATCHING"},
}};

const std::array<MenuCategory, 22> kMenuCategories = {{
        {1, 1, 0},
        {6, 5, 0},
        {7, 6, 0},
        {8, 7, 0},
        {9, 8, 0},
        {10, 9, 0},
        {11, 10, 0},
        {15, 13, 0},
        {19, 14, 0},
        {20, 15, 0},
        {21, 16, 0},
        {23, 18, 0},
        {2, 2, 1},
        {3, 3, 2},
        {4, 4, 3},
        {12, 11, 4},
        {5, 17, 5},
        {22, 19, 6},
        {18, 20, 7},
        {26, 27, 8},
        {17, 24, 9},
        {27, 22, 10},
}};

const std::array<MenuCategory, 17> kMenuSorts = {{
        {6, 1, 0},
        {7, 21, 0},
        {8, 14, 0},
        {9, 8, 0},
        {10, 9, 0},
        {11, 10, 0},
        {13, 15, 0},
        {15, 13, 0},
        {16, 23, 0},
        {17, 22, 0},
        {0, 25, 1},
        {1, 26, 2},
        {2, 2, 3},
        {3, 3, 4},
        {4, 5, 5},
        {5, 6, 6},
        {12, 11, 7},
}};

namespace {

template<typename Lookup>
int closestColor(const RgbColor::optional_t& color, int lastIndex, Lookup lookup) {
    if (!color) {
        return 0;
    }
    int closest = 0;
    int closestDistance = std::numeric_limits<int>::max();
    for (int i = 1; i <= lastIndex; ++i) {
        const RgbColor::optional_t candidate = lookup(i);
        if (!candidate) {
            continue;
        }
        const int red = qRed(*color) - qRed(*candidate);
        const int green = qGreen(*color) - qGreen(*candidate);
        const int blue = qBlue(*color) - qBlue(*candidate);
        const int distance = red * red + green * green + blue * blue;
        if (distance < closestDistance) {
            closest = i;
            closestDistance = distance;
        }
    }
    return closest;
}

/// Names that Windows reserves for devices, even with a suffix.
bool isReservedName(const QString& name) {
    const QString stem = name.section(QChar('.'), 0, 0).trimmed().toUpper();
    static const QSet<QString> kNames = {
            QStringLiteral("CON"),
            QStringLiteral("PRN"),
            QStringLiteral("AUX"),
            QStringLiteral("NUL"),
    };
    return kNames.contains(stem) ||
            (stem.size() == 4 && stem[3].isDigit() &&
                    (stem.startsWith(QLatin1String("COM")) ||
                            stem.startsWith(QLatin1String("LPT"))));
}

QString cut(const QString& text, int maxLength) {
    if (text.size() <= maxLength) {
        return text;
    }
    // Don't split a surrogate pair
    return text.left(text[maxLength - 1].isHighSurrogate() ? maxLength - 1 : maxLength);
}

} // anonymous namespace

void NameTable::insert(const QString& name) {
    const QString key = truncated(name);
    if (key.isEmpty() || m_ids.contains(key)) {
        return;
    }
    m_names.push_back(key);
    m_ids.insert(key, static_cast<quint32>(m_names.size()));
}

quint32 NameTable::id(const QString& name) const {
    return m_ids.value(truncated(name), 0);
}

ExportNames::ExportNames(const Library& library) {
    for (const Track& track : library.tracks) {
        artists.insert(track.artist);
        albums.insert(track.album);
        genres.insert(track.genre);
        keys.insert(track.key);
    }
}

QString truncated(const QString& text) {
    constexpr int kMaxLength = 255;
    return cut(text, kMaxLength);
}

QString fileName(const QString& path) {
    return path.section(QChar('/'), -1);
}

int fileType(const QString& path) {
    static const QHash<QString, int> kTypes = {
            {QStringLiteral("mp3"), 1},
            {QStringLiteral("aac"), 2},
            {QStringLiteral("mp4"), 3},
            {QStringLiteral("m4a"), 4},
            {QStringLiteral("flac"), 5},
            {QStringLiteral("wav"), 11},
            {QStringLiteral("aif"), 12},
            {QStringLiteral("aiff"), 12},
    };
    return kTypes.value(QFileInfo(path).suffix().toLower(), 0);
}

int colorToId(const RgbColor::optional_t& color) {
    return closestColor(color, static_cast<int>(kColorNames.size()), colorFromId);
}

int hotCueColorToIndex(const RgbColor::optional_t& color) {
    return closestColor(color, kMaxHotCueColorIndex, hotCueColorFromIndex);
}

int defaultHotCueColorIndex(int hotCueIndex, bool isLoop) {
    constexpr int kLoopColorIndex = 36;
    constexpr std::array<int, 8> kColorIndices = {43, 8, 23, 60, 19, 38, 1, 32};
    return isLoop ? kLoopColorIndex : kColorIndices[hotCueIndex % kColorIndices.size()];
}

QString menuItemName(const MenuItem& item) {
    return QChar(0xfffa) + QLatin1String(item.name) + QChar(0xfffb);
}

QString analysisDirectory(const QString& audioPath) {
    quint32 hash = 0;
    for (const QChar c : audioPath) {
        hash = hash * 0x34f5501d + c.unicode() * 0x93b6;
    }
    hash %= 0x30d43;
    quint32 shard = 0;
    int shardBit = 0;
    for (const int hashBit : {0, 2, 6, 7, 9, 13, 16}) {
        shard |= ((hash >> hashBit) & 1) << shardBit++;
    }
    return QStringLiteral("/PIONEER/USBANLZ/P%1/%2")
            .arg(shard, 3, 16, QChar('0'))
            .arg(hash, 8, 16, QChar('0'))
            .toUpper();
}

QString toFatName(const QString& name, int maxLength) {
    QString safe = name.normalized(QString::NormalizationForm_C);
    for (QChar& c : safe) {
        if (c.unicode() < 0x20 || QStringLiteral("/\\:*?\"<>|").contains(c)) {
            c = QChar('_');
        }
    }
    // Keep the suffix, which tells players the format
    const QString suffix = QFileInfo(safe).suffix();
    if (safe.size() > maxLength && !suffix.isEmpty() && suffix.size() <= 4) {
        safe = cut(safe, maxLength - static_cast<int>(suffix.size()) - 1).trimmed() +
                QChar('.') + suffix;
    } else {
        safe = cut(safe, maxLength);
    }
    while (safe.endsWith(QChar('.')) || safe.endsWith(QChar(' '))) {
        safe.chop(1);
    }
    if (safe.isEmpty()) {
        return QStringLiteral("Unknown");
    }
    if (isReservedName(safe)) {
        safe.prepend(QChar('_'));
    }
    return safe;
}

} // namespace rekordbox
} // namespace mixxx
