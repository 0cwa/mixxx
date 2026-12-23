#pragma once

#include <QSet>

#include "library/trackset/crate/crateid.h"

namespace mixxx {

/// The part of the Mixxx library that is to be exported.
///
/// An empty set of crates AND playlists to export implies that the whole
/// music library is to be exported.
struct LibraryExportRequest {
    QSet<CrateId> crateIdsToExport;
    QSet<int> playlistIdsToExport;
};

} // namespace mixxx
