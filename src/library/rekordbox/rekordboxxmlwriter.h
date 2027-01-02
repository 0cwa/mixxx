#pragma once

#include <QIODevice>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Writes a collection that can be imported with rekordbox, the counterpart
/// of readXml(). Beat grids have to be given as tempo markers.
///
/// Throws std::runtime_error if writing to the device fails.
void writeXml(QIODevice* pDevice, const Library& library);

} // namespace rekordbox
} // namespace mixxx
