#pragma once

#include <QObject>
#include <QHash>
#include <QString>

#include "library/dao/dao.h"
#include "util/cache.h"

class LibraryHashDAO : public DAO {
  public:
    ~LibraryHashDAO() override = default;

    QHash<QString, mixxx::cache_key_t> getDirectoryHashes();
    mixxx::cache_key_t getDirectoryHash(const QString& dirPath);
    bool saveDirectoryHash(const QString& dirPath, mixxx::cache_key_t hash);
    bool updateDirectoryHash(const QString& dirPath, mixxx::cache_key_t newHash, int dir_deleted);
    bool clearDirectoryHash(const QString& dirPath);
    void markAsExisting(const QString& dirPath);
    bool invalidateAllDirectories();
    bool markUnverifiedDirectoriesAsDeleted();
    bool removeDeletedDirectoryHashes();
    bool updateDirectoryStatuses(const QStringList& dirPaths,
            const bool deleted,
            const bool verified);
    QStringList getDeletedDirectories();
};
