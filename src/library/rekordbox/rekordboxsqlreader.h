#pragma once

#include <QByteArray>
#include <QString>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Encryption key of exportLibrary.db. It is the same on all devices.
extern const QByteArray kOneLibraryPassphrase;

/// Reads exportLibrary.db, the "OneLibrary" (formerly "Device Library Plus")
/// database that recent versions of rekordbox write next to export.pdb. Some
/// devices only contain this one. The paths inside the database are relative
/// to the device and get prefixed with devicePath.
///
/// Throws std::runtime_error if the database can't be read.
Library readOneLibrary(const QString& databasePath, const QString& devicePath);

} // namespace rekordbox
} // namespace mixxx
