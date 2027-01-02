#pragma once

#include <QDir>
#include <djinterop/djinterop.hpp>

#include "library/export/libraryexportrequest.h"

namespace mixxx {

/// A request to export the Mixxx library to an external Engine Prime database.
struct EnginePrimeExportRequest : public LibraryExportRequest {
    /// Directory path, ending in "Engine Library", where database files will
    /// be written.
    QDir engineLibraryDbDir;

    /// Directory in which to write the exported music files.
    QDir musicFilesDir;

    /// Version of Engine Prime database schema to use when exporting.
    djinterop::engine::engine_schema exportSchemaVersion;
};

} // namespace mixxx
