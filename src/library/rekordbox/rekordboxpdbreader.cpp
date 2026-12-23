#include "library/rekordbox/rekordboxpdbreader.h"

#include <rekordbox_pdb.h>

#include <QHash>
#include <QMap>
#include <QStringDecoder>
#include <QtDebug>
#include <unordered_set>

namespace mixxx {
namespace rekordbox {

namespace {

using pdb_t = rekordbox_pdb_t;

// Based on the following Java file:
// https://github.com/Deep-Symmetry/crate-digger/commit/f09fa9fc097a2a428c43245ddd542ac1370c1adc
// The strings in the PDB file "have a variety of obscure representations".
QString getText(pdb_t::device_sql_string_t* pString) {
    QString text;
    kaitai::kstruct* pBody = pString->body();
    if (auto* pShortAscii = dynamic_cast<pdb_t::device_sql_short_ascii_t*>(pBody)) {
        text = QString::fromStdString(pShortAscii->text());
    } else if (auto* pLongAscii = dynamic_cast<pdb_t::device_sql_long_ascii_t*>(pBody)) {
        text = QString::fromStdString(pLongAscii->text());
    } else if (auto* pUtf16 = dynamic_cast<pdb_t::device_sql_long_utf16le_t*>(pBody)) {
        // Kaitai uses std::string as single container for all string encodings.
        const std::string bytes = pUtf16->text();
        text = QStringDecoder(QStringDecoder::Utf16LE)
                       .decode(QByteArrayView(bytes.data(),
                               static_cast<qsizetype>(bytes.size())));
    }
    // Some strings read from Rekordbox *.PDB files contain random null characters
    // which if not removed cause Mixxx to crash when attempting to read file paths
    return text.remove(QChar('\x0'));
}

/// Calls visitor(row) for each row that is present in the given table.
template<typename Row, typename Visitor>
void forEachRow(pdb_t* pDatabase, pdb_t::page_type_t type, Visitor visitor) {
    for (const auto& pTable : *pDatabase->tables()) {
        if (pTable->type() != type) {
            continue;
        }
        const uint32_t lastIndex = pTable->last_page()->index();
        // A corrupt file must not send us around in circles.
        std::unordered_set<uint32_t> visited;
        pdb_t::page_ref_t* pRef = pTable->first_page();
        while (visited.insert(pRef->index()).second) {
            pdb_t::page_t* pPage = pRef->body();
            if (pPage->is_data_page()) {
                for (const auto& pGroup : *pPage->row_groups()) {
                    for (const auto& pRow : *pGroup->rows()) {
                        if (pRow->present()) {
                            visitor(static_cast<Row*>(pRow->body()));
                        }
                    }
                }
            }
            if (pRef->index() == lastIndex) {
                break;
            }
            pRef = pPage->next_page();
        }
    }
}

template<typename Row>
QHash<uint32_t, QString> readNames(pdb_t* pDatabase, pdb_t::page_type_t type) {
    QHash<uint32_t, QString> names;
    forEachRow<Row>(pDatabase, type, [&names](Row* pRow) {
        names.insert(pRow->id(), getText(pRow->name()));
    });
    return names;
}

} // anonymous namespace

Library readPdb(const QByteArray& data, const QString& devicePath) {
    kaitai::kstream stream(data.toStdString());
    pdb_t database(false, &stream);

    const auto keys = readNames<pdb_t::key_row_t>(&database, pdb_t::PAGE_TYPE_KEYS);
    const auto genres = readNames<pdb_t::genre_row_t>(&database, pdb_t::PAGE_TYPE_GENRES);
    const auto artists = readNames<pdb_t::artist_row_t>(&database, pdb_t::PAGE_TYPE_ARTISTS);
    const auto albums = readNames<pdb_t::album_row_t>(&database, pdb_t::PAGE_TYPE_ALBUMS);

    Library library;
    forEachRow<pdb_t::track_row_t>(&database,
            pdb_t::PAGE_TYPE_TRACKS,
            [&](pdb_t::track_row_t* pRow) {
                Track track;
                track.id = pRow->id();
                track.title = getText(pRow->title());
                track.artist = artists.value(pRow->artist_id());
                track.album = albums.value(pRow->album_id());
                track.genre = genres.value(pRow->genre_id());
                track.key = keys.value(pRow->key_id());
                track.comment = getText(pRow->comment());
                track.year = pRow->year();
                track.trackNumber = static_cast<int>(pRow->track_number());
                track.durationSeconds = pRow->duration();
                track.bitrate = static_cast<int>(pRow->bitrate());
                track.rating = pRow->rating();
                track.bpm = pRow->tempo() / 100.0;
                track.color = colorFromId(pRow->color_id());
                track.location = devicePath + getText(pRow->file_path());
                const QString analyzePath = getText(pRow->analyze_path());
                if (!analyzePath.isEmpty()) {
                    track.analyzePath = devicePath + analyzePath;
                }
                library.tracks.push_back(std::move(track));
            });

    // The entries are not necessarily stored in order, and their indices
    // may have gaps.
    QHash<uint32_t, QMap<uint32_t, uint32_t>> entriesByPlaylist;
    forEachRow<pdb_t::playlist_entry_row_t>(&database,
            pdb_t::PAGE_TYPE_PLAYLIST_ENTRIES,
            [&](pdb_t::playlist_entry_row_t* pRow) {
                entriesByPlaylist[pRow->playlist_id()].insert(
                        pRow->entry_index(), pRow->track_id());
            });

    // Attempt was made to also recover HISTORY playlists (which are found on
    // removable Rekordbox devices), however they didn't appear to contain
    // valid row_ref_t structures.
    forEachRow<pdb_t::playlist_tree_row_t>(&database,
            pdb_t::PAGE_TYPE_PLAYLIST_TREE,
            [&](pdb_t::playlist_tree_row_t* pRow) {
                Playlist playlist;
                playlist.id = pRow->id();
                playlist.parentId = pRow->parent_id();
                playlist.sortOrder = pRow->sort_order();
                playlist.isFolder = pRow->is_folder();
                playlist.name = getText(pRow->name());
                const auto entries = entriesByPlaylist.value(pRow->id());
                playlist.trackIds.assign(entries.cbegin(), entries.cend());
                library.playlists.push_back(std::move(playlist));
            });
    return library;
}

} // namespace rekordbox
} // namespace mixxx
