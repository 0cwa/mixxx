#pragma once

#include <QByteArray>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Encodes an export.pdb file, the counterpart of readPdb(). The paths in the
/// library must be relative to the device, starting with a slash.
///
/// Throws std::runtime_error if the library doesn't fit into the format.
QByteArray writePdb(const Library& library);

} // namespace rekordbox
} // namespace mixxx
