#pragma once

#include <QIODevice>

#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

/// Reads a collection that was exported from rekordbox with
/// File > Export Collection in xml format. Other DJ software and library
/// converters write the same format.
///
/// Throws std::runtime_error if the data is not such a file.
Library readXml(QIODevice* pDevice);

} // namespace rekordbox
} // namespace mixxx
