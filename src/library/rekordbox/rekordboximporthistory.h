#pragma once

#include <QList>
#include <QSqlDatabase>
#include <QString>

#include "library/rekordbox/rekordboxlibrary.h"
#include "track/trackid.h"

class PlaylistDAO;
class Track;

namespace mixxx {
namespace rekordbox {

/// Remembers what has been imported into the Mixxx library. Repeating an import
/// updates what was changed in rekordbox, but nothing that has been edited in
/// Mixxx since the last import.
///
/// Fingerprints are stored in own tables, which are created if needed.
class ImportHistory {
  public:
    enum class Result {
        /// First import
        Imported,
        /// Changed in rekordbox since the last import
        Updated,
        Unchanged,
        /// Changed in rekordbox and not updated, because it was edited in Mixxx
        KeptEdited,
    };

    explicit ImportHistory(const QSqlDatabase& database);

    /// Applies the beat grid and the cues. If the track had some of its own
    /// before the first import, only the missing ones are added.
    Result importTrack(::Track* pTrack, Analysis analysis, double timingOffsetMillis) const;

    /// Creates or updates a Mixxx playlist. source identifies the playlist in
    /// rekordbox.
    Result importPlaylist(PlaylistDAO* pPlaylistDao,
            const QString& source,
            const QString& name,
            const QList<TrackId>& trackIds) const;

  private:
    const QSqlDatabase m_database;
};

} // namespace rekordbox
} // namespace mixxx
