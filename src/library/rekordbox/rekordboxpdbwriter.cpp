// The layout was derived from the documentation and source code of rbxport
// (https://github.com/chrisle/rbxport), copyright (c) 2026 Chris Le, which is
// licensed under the GNU General Public License, version 2 or later.

#include "library/rekordbox/rekordboxpdbwriter.h"

#include <QDate>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "library/rekordbox/rekordboxexport.h"

namespace mixxx {
namespace rekordbox {

namespace {

constexpr int kPageSize = 4096;
constexpr int kPageHeaderSize = 0x28;
constexpr int kRowGroupSize = 0x24;
constexpr int kRowsPerGroup = 16;
constexpr int kNumTables = 20;

constexpr char kDataPageFlags = 0x24;
constexpr char kIndexPageFlags = 0x64;
constexpr quint32 kNoPage = 0x03ffffff;

template<typename T>
void put(QByteArray* pBytes, int offset, T value) {
    qToLittleEndian<T>(value, pBytes->data() + offset);
}

void append32(QByteArray* pBytes, quint32 value) {
    const auto offset = static_cast<int>(pBytes->size());
    pBytes->resize(offset + 4);
    put<quint32>(pBytes, offset, value);
}

void pad(QByteArray* pBytes) {
    while (pBytes->size() % 4 != 0) {
        pBytes->append('\0');
    }
}

QByteArray encodeString(const QString& text) {
    const bool isAscii = std::all_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.unicode() < 0x80;
    });
    if (isAscii && text.size() < 0x7e) {
        return QByteArray(1, static_cast<char>((text.size() + 1) * 2 + 1)) + text.toLatin1();
    }
    QByteArray body;
    if (isAscii) {
        body = text.toLatin1();
    } else {
        body.resize(text.size() * 2);
        for (int i = 0; i < text.size(); ++i) {
            put<quint16>(&body, 2 * i, text[i].unicode());
        }
    }
    QByteArray bytes(4, '\0');
    bytes[0] = static_cast<char>(isAscii ? 0x40 : 0x90);
    put<quint16>(&bytes, 1, static_cast<quint16>(4 + body.size()));
    return bytes + body;
}

/// Appends a string to a row and returns its offset. The long forms are
/// aligned to 4 bytes.
int appendString(QByteArray* pRow, const QString& text) {
    const QByteArray bytes = encodeString(text);
    if (!(bytes[0] & 1)) {
        pad(pRow);
    }
    const auto offset = static_cast<int>(pRow->size());
    pRow->append(bytes);
    return offset;
}

using Rows = std::vector<QByteArray>;

QByteArray trackRow(const Track& track, const ExportNames& names) {
    constexpr int kStringOffsets = 0x5e;
    constexpr int kNumStrings = 21;
    QByteArray row(kStringOffsets + 2 * kNumStrings, '\0');
    put<quint16>(&row, 0x00, 0x24);
    put<quint32>(&row, 0x04, kContentLink);
    put<quint32>(&row, 0x08, static_cast<quint32>(track.sampleRate));
    put<quint32>(&row, 0x10, static_cast<quint32>(std::min<qint64>(track.fileSize, UINT32_MAX)));
    put<quint32>(&row, 0x14, static_cast<quint32>(track.id));
    put<quint32>(&row, 0x20, names.keys.id(track.key));
    put<quint32>(&row, 0x30, static_cast<quint32>(track.bitrate));
    put<quint32>(&row, 0x34, static_cast<quint32>(track.trackNumber));
    put<quint32>(&row, 0x38, static_cast<quint32>(std::lround(track.bpm * 100)));
    put<quint32>(&row, 0x3c, names.genres.id(track.genre));
    put<quint32>(&row, 0x40, names.albums.id(track.album));
    put<quint32>(&row, 0x44, names.artists.id(track.artist));
    put<quint32>(&row, 0x48, static_cast<quint32>(track.id));
    put<quint16>(&row, 0x4e, static_cast<quint16>(std::clamp(track.playCount, 0, 0xffff)));
    put<quint16>(&row, 0x50, static_cast<quint16>(track.year));
    put<quint16>(&row, 0x52, static_cast<quint16>(track.bitDepth));
    put<quint16>(&row, 0x54, static_cast<quint16>(std::clamp(track.durationSeconds, 0, 0xffff)));
    put<quint16>(&row, 0x56, 0x29);
    row[0x58] = static_cast<char>(colorToId(track.color));
    row[0x59] = static_cast<char>(track.rating);
    put<quint16>(&row, 0x5a, static_cast<quint16>(fileType(track.location)));
    put<quint16>(&row, 0x5c, 3);

    for (int i = 0; i < kNumStrings; ++i) {
        QString text;
        switch (i) {
        case 7: // Load hot cues automatically
            text = QStringLiteral("ON");
            break;
        case 14:
            text = track.analyzePath;
            break;
        case 15:
            text = track.dateAdded.toString(Qt::ISODate);
            break;
        case 16:
            text = truncated(track.comment);
            break;
        case 17:
            text = truncated(track.title);
            break;
        case 19:
            text = fileName(track.location);
            break;
        case 20:
            text = track.location;
            break;
        }
        const int offset = appendString(&row, text);
        put<quint16>(&row, kStringOffsets + 2 * i, static_cast<quint16>(offset));
    }
    return row;
}

QByteArray artistRow(quint32 id, const QString& name) {
    QByteArray row(10, '\0');
    put<quint16>(&row, 0x00, 0x60);
    put<quint32>(&row, 0x04, id);
    row[0x08] = 3;
    const int offset = appendString(&row, name);
    row[0x09] = static_cast<char>(offset);
    return row;
}

QByteArray albumRow(quint32 id, const QString& name) {
    QByteArray row(0x16, '\0');
    put<quint16>(&row, 0x00, 0x80);
    put<quint32>(&row, 0x0c, id);
    row[0x14] = 3;
    const int offset = appendString(&row, name);
    row[0x15] = static_cast<char>(offset);
    return row;
}

QByteArray genreRow(quint32 id, const QString& name) {
    QByteArray row;
    append32(&row, id);
    return row + encodeString(name);
}

QByteArray keyRow(quint32 id, const QString& name) {
    QByteArray row;
    append32(&row, id);
    append32(&row, id);
    return row + encodeString(name);
}

QByteArray colorRow(int id) {
    QByteArray row(8, '\0');
    row[4] = static_cast<char>(id);
    put<quint16>(&row, 5, static_cast<quint16>(id));
    return row + encodeString(kColorNames[id - 1]);
}

QByteArray playlistRow(const Playlist& playlist) {
    QByteArray row;
    append32(&row, static_cast<quint32>(playlist.parentId));
    append32(&row, 0);
    append32(&row, static_cast<quint32>(playlist.sortOrder));
    append32(&row, static_cast<quint32>(playlist.id));
    append32(&row, playlist.isFolder ? 1 : 0);
    return row + encodeString(truncated(playlist.name));
}

QByteArray menuItemRow(const MenuItem& item) {
    QByteArray row(4, '\0');
    put<quint16>(&row, 0, static_cast<quint16>(item.id));
    put<quint16>(&row, 2, static_cast<quint16>(item.kind));
    appendString(&row, menuItemName(item));
    pad(&row);
    return row;
}

QByteArray categoryRow(const MenuCategory& category) {
    QByteArray row(8, '\0');
    put<quint16>(&row, 0, static_cast<quint16>(category.menuItemId));
    put<quint16>(&row, 2, static_cast<quint16>(category.id));
    // The meaning of these values is unknown
    switch (category.menuItemId) {
    case 2:
    case 3:
    case 5:
        row[4] = static_cast<char>(category.menuItemId);
        break;
    case 4:
        row[4] = 1;
        break;
    case 14:
        row[4] = 4;
        break;
    case 15:
        row[4] = 6;
        break;
    default:
        row[4] = 99;
        break;
    }
    if (category.position == 0) {
        row[5] = 1; // hidden
    } else if (category.menuItemId == 27) {
        row[5] = 2;
    }
    put<quint16>(&row, 6, static_cast<quint16>(category.position));
    return row;
}

QByteArray sortRow(const MenuCategory& sort) {
    QByteArray row(8, '\0');
    put<quint16>(&row, 0, static_cast<quint16>(sort.menuItemId));
    put<quint16>(&row, 2, static_cast<quint16>(sort.id));
    row[4] = sort.position == 0 ? 1 : 0;
    row[5] = static_cast<char>(sort.position);
    return row;
}

QByteArray propertyRow(const Library& library) {
    QByteArray row(12, '\0');
    put<quint16>(&row, 0, 0x0280);
    put<quint32>(&row, 4, static_cast<quint32>(library.tracks.size()));
    row += encodeString(QDate::currentDate().toString(Qt::ISODate));
    row += "\x19\x1e";
    row += encodeString(QStringLiteral("1000"));
    row += encodeString(QString()); // name of the device
    row += QByteArray(8, '\0');
    pad(&row);
    return row;
}

/// A page with rows, which grow from the start, and their offsets, which grow
/// from the end.
class DataPage {
  public:
    bool isEmpty() const {
        return m_offsets.empty();
    }

    bool fits(const QByteArray& row) const {
        const int groups = std::max(1, numGroups(static_cast<int>(m_offsets.size())));
        // The reserve covers the first offset of another group
        constexpr int kReserve = 8;
        return kPageHeaderSize + alignedHeapSize() + row.size() + kReserve +
                groups * kRowGroupSize <=
                kPageSize;
    }

    /// Tracks, artists, albums and the property carry their index on the page.
    void addRow(QByteArray row, bool hasIndex) {
        if (hasIndex) {
            put<quint16>(&row, 2, static_cast<quint16>(m_offsets.size() * 32));
        }
        pad(&m_heap);
        m_offsets.push_back(static_cast<quint16>(m_heap.size()));
        m_heap += row;
    }

    QByteArray toBytes(quint32 type) const {
        QByteArray page(kPageSize, '\0');
        const auto numRows = static_cast<int>(m_offsets.size());
        const int groups = numGroups(numRows);
        put<quint32>(&page, 0x08, type);
        // 13 bits for the number of offsets and 11 bits for the number of rows
        put<quint32>(&page, 0x18, static_cast<quint32>(numRows | (numRows << 13)));
        page[0x1b] = kDataPageFlags;
        put<quint16>(&page,
                0x1c,
                static_cast<quint16>(kPageSize - kPageHeaderSize -
                        alignedHeapSize() - 2 * numRows - 4 * groups));
        put<quint16>(&page, 0x1e, static_cast<quint16>(alignedHeapSize()));
        // What the last transaction has written: all rows, or only the last
        // one on pages with many rows.
        const bool lastRowOnly = numRows > 0xff;
        put<quint16>(&page, 0x20, static_cast<quint16>(lastRowOnly ? 1 : numRows));
        put<quint16>(&page, 0x22, static_cast<quint16>(lastRowOnly ? numRows - 1 : 0));
        std::memcpy(page.data() + kPageHeaderSize, m_heap.constData(), m_heap.size());

        for (int group = 0; group < groups; ++group) {
            const int end = kPageSize - group * kRowGroupSize;
            const int rowsInGroup = std::min(kRowsPerGroup, numRows - group * kRowsPerGroup);
            for (int row = 0; row < rowsInGroup; ++row) {
                put<quint16>(&page, end - 6 - 2 * row, m_offsets[group * kRowsPerGroup + row]);
            }
            const auto present = static_cast<quint16>((1 << rowsInGroup) - 1);
            quint16 written = present;
            if (lastRowOnly) {
                written = group == groups - 1
                        ? static_cast<quint16>(1 << (rowsInGroup - 1))
                        : 0;
            }
            put<quint16>(&page, end - 4, present);
            put<quint16>(&page, end - 2, written);
        }
        return page;
    }

  private:
    static int numGroups(int numRows) {
        return (numRows + kRowsPerGroup - 1) / kRowsPerGroup;
    }

    int alignedHeapSize() const {
        return static_cast<int>((m_heap.size() + 3) / 4 * 4);
    }

    QByteArray m_heap;
    std::vector<quint16> m_offsets;
};

QByteArray indexPage(quint32 index, quint32 type, quint32 nextPage, quint32 firstDataPage) {
    QByteArray page(kPageSize, '\0');
    put<quint32>(&page, 0x04, index);
    put<quint32>(&page, 0x08, type);
    put<quint32>(&page, 0x0c, nextPage);
    put<quint32>(&page, 0x10, 1);
    page[0x1b] = kIndexPageFlags;
    put<quint16>(&page, 0x20, 0x1fff);
    put<quint16>(&page, 0x22, 0x1fff);
    put<quint16>(&page, 0x24, 0x03ec);
    put<quint32>(&page, 0x28, index);
    put<quint32>(&page, 0x2c, firstDataPage);
    put<quint32>(&page, 0x30, kNoPage);
    int offset = 0x3a;
    for (int i = 0; i < 1004; ++i) {
        put<quint32>(&page, offset, 0xfff81fff);
        offset += 4;
    }
    put<quint16>(&page, offset, 0x1fff);
    return page;
}

class FileBuilder {
  public:
    void setTable(int type, const Rows& rows, bool rowsHaveIndex = false) {
        auto& pages = m_tables[type].dataPages;
        for (const QByteArray& row : rows) {
            if (pages.empty() || !pages.back().fits(row)) {
                pages.emplace_back();
                if (!pages.back().fits(row)) {
                    throw std::runtime_error("a row exceeds the page size");
                }
            }
            pages.back().addRow(row, rowsHaveIndex);
        }
    }

    QByteArray finish() {
        std::vector<QByteArray> pages(1); // the header is written last
        const auto nextIndex = [&pages]() { return static_cast<quint32>(pages.size()); };

        // Each table starts with an index page and one data page. The latter
        // is zeroed for an empty table and serves as its candidate: the page
        // that is going to be used next.
        for (int type = 0; type < kNumTables; ++type) {
            Table& table = m_tables[type];
            table.firstPage = nextIndex();
            table.lastPage = table.firstPage;
            const quint32 secondPage = table.firstPage + 1;
            const bool isEmpty = table.dataPages.empty();
            pages.push_back(indexPage(table.firstPage,
                    type,
                    secondPage,
                    isEmpty ? kNoPage : secondPage));
            if (isEmpty) {
                table.candidate = secondPage;
                pages.emplace_back(kPageSize, '\0');
            } else {
                table.lastPage = secondPage;
                pages.push_back(table.dataPages.front().toBytes(type));
            }
        }

        // The remaining pages follow in the order in which Rekordbox writes
        // the tables: the property first.
        quint32 sequence = 1;
        for (int i = 0; i < kNumTables; ++i) {
            const int type = i == 0 ? kNumTables - 1 : i - 1;
            Table& table = m_tables[type];
            if (table.dataPages.empty()) {
                continue;
            }
            for (std::size_t j = 0; j < table.dataPages.size(); ++j) {
                if (j > 0) {
                    put<quint32>(&pages[table.lastPage], 0x0c, nextIndex());
                    table.lastPage = nextIndex();
                    pages.push_back(table.dataPages[j].toBytes(type));
                }
                put<quint32>(&pages[table.lastPage], 0x04, table.lastPage);
                put<quint32>(&pages[table.lastPage], 0x10, ++sequence);
            }
            table.candidate = nextIndex();
            put<quint32>(&pages[table.lastPage], 0x0c, table.candidate);
            pages.emplace_back(kPageSize, '\0');
        }

        QByteArray header(kPageSize, '\0');
        put<quint32>(&header, 0x04, kPageSize);
        put<quint32>(&header, 0x08, kNumTables);
        put<quint32>(&header, 0x0c, nextIndex());
        put<quint32>(&header, 0x10, 1);
        put<quint32>(&header, 0x14, sequence + 1);
        for (int type = 0; type < kNumTables; ++type) {
            const Table& table = m_tables[type];
            const int offset = 0x1c + 16 * type;
            put<quint32>(&header, offset, type);
            put<quint32>(&header, offset + 4, table.candidate);
            put<quint32>(&header, offset + 8, table.firstPage);
            put<quint32>(&header, offset + 12, table.lastPage);
        }
        pages.front() = header;

        // Zeroed pages at the end are counted but not written
        const QByteArray emptyPage(kPageSize, '\0');
        while (pages.back() == emptyPage) {
            pages.pop_back();
        }
        QByteArray file;
        file.reserve(static_cast<qsizetype>(pages.size()) * kPageSize);
        for (const QByteArray& page : pages) {
            file += page;
        }
        return file;
    }

  private:
    struct Table {
        std::vector<DataPage> dataPages;
        quint32 firstPage = 0;
        quint32 lastPage = 0;
        quint32 candidate = 0;
    };
    std::array<Table, kNumTables> m_tables;
};

template<typename Encoder>
Rows nameRows(const NameTable& table, Encoder encoder) {
    Rows rows;
    for (std::size_t i = 0; i < table.names().size(); ++i) {
        rows.push_back(encoder(static_cast<quint32>(i + 1), table.names()[i]));
    }
    return rows;
}

} // anonymous namespace

QByteArray writePdb(const Library& library) {
    const ExportNames names(library);

    Rows tracks;
    for (const Track& track : library.tracks) {
        tracks.push_back(trackRow(track, names));
    }
    Rows playlists;
    Rows entries;
    for (const Playlist& playlist : library.playlists) {
        playlists.push_back(playlistRow(playlist));
        quint32 position = 0;
        for (const qint64 trackId : playlist.trackIds) {
            QByteArray row;
            append32(&row, ++position);
            append32(&row, static_cast<quint32>(trackId));
            append32(&row, static_cast<quint32>(playlist.id));
            entries.push_back(row);
        }
    }
    Rows colors;
    for (int id = 1; id <= static_cast<int>(kColorNames.size()); ++id) {
        colors.push_back(colorRow(id));
    }
    Rows menuItems;
    for (const auto& item : kMenuItems) {
        menuItems.push_back(menuItemRow(item));
    }
    // Hidden entries come first
    Rows categories;
    Rows sorts;
    for (const bool hidden : {true, false}) {
        for (const auto& category : kMenuCategories) {
            if ((category.position == 0) == hidden) {
                categories.push_back(categoryRow(category));
            }
        }
        for (const auto& sort : kMenuSorts) {
            if ((sort.position == 0) == hidden) {
                sorts.push_back(sortRow(sort));
            }
        }
    }

    FileBuilder file;
    file.setTable(0, tracks, true);
    file.setTable(1, nameRows(names.genres, genreRow));
    file.setTable(2, nameRows(names.artists, artistRow), true);
    file.setTable(3, nameRows(names.albums, albumRow), true);
    file.setTable(5, nameRows(names.keys, keyRow));
    file.setTable(6, colors);
    file.setTable(7, playlists);
    file.setTable(8, entries);
    file.setTable(16, menuItems);
    file.setTable(17, categories);
    file.setTable(18, sorts);
    file.setTable(19, {propertyRow(library)}, true);
    return file.finish();
}

} // namespace rekordbox
} // namespace mixxx
