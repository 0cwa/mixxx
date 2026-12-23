#pragma once

#include <QByteArray>
#include <QString>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Decodes the contents of an export.pdb file, the database that rekordbox
/// writes to USB and SD devices. The paths inside the database are relative
/// to the device and get prefixed with devicePath.
///
/// Throws an exception derived from std::exception if the data is malformed.
Library readPdb(const QByteArray& data, const QString& devicePath);

} // namespace rekordbox
} // namespace mixxx
