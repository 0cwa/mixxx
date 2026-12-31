#pragma once

#include <QString>

#include "library/export/libraryexportjob.h"

namespace mixxx {

struct RekordboxExportRequest : public LibraryExportRequest {
    enum class Format {
        UsbDevice,
        Xml,
    };
    Format format = Format::UsbDevice;
    /// Root directory of the USB device or SD card, or the path of the XML
    /// file.
    QString path;
};

/// Exports the Mixxx library to a device for Pioneer DJ and AlphaTheta
/// players, or to a file that can be imported with rekordbox. Crates become
/// playlists, because rekordbox doesn't have crates.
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
