#pragma once

#include <QString>

#include "library/export/libraryexportjob.h"

namespace mixxx {

struct RekordboxExportRequest : public LibraryExportRequest {
    /// Root directory of the USB device or SD card.
    QString devicePath;
};

/// Exports the Mixxx library to a device for Pioneer DJ and AlphaTheta
/// players. Crates become playlists, because rekordbox doesn't have crates.
class RekordboxExportJob : public LibraryExportJob {
    Q_OBJECT
  public:
    RekordboxExportJob(
            QObject* pParent,
            TrackCollectionManager* pTrackCollectionManager,
            RekordboxExportRequest request);

    void run() override;

  private:
    const RekordboxExportRequest m_request;
};

} // namespace mixxx
