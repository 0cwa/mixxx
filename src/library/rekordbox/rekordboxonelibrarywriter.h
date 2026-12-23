#pragma once

#include <QString>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Creates an encrypted exportLibrary.db, the counterpart of
/// readOneLibrary(). The paths in the library must be relative to the device,
/// starting with a slash.
///
/// Throws std::runtime_error on failure.
void writeOneLibrary(const Library& library,
        const QString& databasePath,
        const QString& deviceName);

} // namespace rekordbox
} // namespace mixxx
