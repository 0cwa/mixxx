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

/// Encryption key of master.db. It is the same on all computers.
extern const QByteArray kMasterDbPassphrase;

/// Reads master.db, the collection of rekordbox 6 and later on this computer.
/// It can be read while rekordbox is running.
///
/// Throws std::runtime_error if the database can't be read.
Library readMasterDb(const QString& databasePath);

/// Path of the master.db used by the current user of this computer, or an
/// empty string if there is none.
QString findMasterDb();

/// Extracts the custom directory of master.db from the contents of
/// rekordbox3.settings. Returns an empty string if there is none.
QString masterDbDirectoryFromSettings(const QByteArray& settings);

} // namespace rekordbox
} // namespace mixxx
