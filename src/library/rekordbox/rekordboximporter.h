#pragma once

#include <QSqlDatabase>
#include <QString>
#include <QVariant>
#include <optional>

#include "library/rekordbox/rekordboxlibrary.h"
#include "track/track_decl.h"

class TreeItem;

namespace mixxx {
namespace rekordbox {

const QString kLibraryTable = QStringLiteral("rekordbox_library");
const QString kPlaylistsTable = QStringLiteral("rekordbox_playlists");
const QString kPlaylistTracksTable = QStringLiteral("rekordbox_playlist_tracks");

/// Drops and creates the temporary tables that back the track models.
bool recreateTables(const QSqlDatabase& database);
void dropTables(const QSqlDatabase& database);

/// Stores the library in the temporary tables, together with a playlist named
/// rootPath that contains all tracks. The folders and playlists are appended
/// to pRootItem, each with the name of its playlist as the first element and
/// playlistMarker as the second element of its data.
bool importLibrary(const QSqlDatabase& database,
        const Library& library,
        const QString& rootPath,
        const QString& playlistMarker,
        TreeItem* pRootItem);

/// Removes everything stored by importLibrary() with the same rootPath.
void clearLibrary(const QSqlDatabase& database, const QString& rootPath);

struct ImportedTrack {
    /// The rootPath given to importLibrary()
    QString rootPath;
    /// Not set if the analysis has to be read from a file.
    std::optional<Analysis> analysis;
};

/// Loads what is not available from the track models. rowId is the id in
/// kLibraryTable.
ImportedTrack loadImportedTrack(const QSqlDatabase& database, const QVariant& rowId);

/// The stored form of an analysis. Equal analyses have equal texts.
QByteArray toJson(const Analysis& analysis);

/// Whether the main cue is still where Mixxx puts it by itself.
bool isMainCueAtDefault(const ::Track& track);

/// Removes the kinds of data from the analysis that the track already has.
void removeExistingData(Analysis* pAnalysis, const ::Track& track);

/// Applies the beat grid and the cues to a track. timingOffsetMillis accounts
/// for the different decoder delays of rekordbox and Mixxx.
///
/// Memory cues that the track already has are updated instead of being added
/// again. The first one is copied to the main cue, unless that was moved in
/// Mixxx.
void applyAnalysis(::Track* pTrack, const Analysis& analysis, double timingOffsetMillis);

} // namespace rekordbox
} // namespace mixxx
