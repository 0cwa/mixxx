#include "library/rekordbox/rekordboxfeature.h"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QtDebug>
#include <algorithm>
#include <functional>
#include <stdexcept>

#include "library/dao/settingsdao.h"
#include "library/dao/trackschema.h"
#include "library/library.h"
#include "library/queryutil.h"
#include "library/rekordbox/rekordboxanlzreader.h"
#include "library/rekordbox/rekordboxconverter.h"
#include "library/rekordbox/rekordboximporter.h"
#include "library/rekordbox/rekordboxpdbreader.h"
#include "library/rekordbox/rekordboxsqlreader.h"
#include "library/rekordbox/rekordboxxmlreader.h"
#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "library/treeitem.h"
#include "moc_rekordboxfeature.cpp"
#include "track/beats.h"
#include "track/cue.h"
#include "track/keyfactory.h"
#include "track/track.h"
#include "util/color/color.h"
#include "util/db/dbconnectionpooled.h"
#include "util/db/dbconnectionpooler.h"
#include "util/sandbox.h"
#include "widget/wlibrary.h"
#include "widget/wlibrarytextbrowser.h"

#define IS_RECORDBOX_DEVICE "::isRecordboxDevice::"
#define IS_NOT_RECORDBOX_DEVICE "::isNotRecordboxDevice::"

namespace {

// depending on the filesystem of the external media, rekordbox seems
// to store its metadata in different paths:
const QStringList kPdbPaths = {
        QStringLiteral("PIONEER/rekordbox/export.pdb"),  // FAT32/exFat
        QStringLiteral(".PIONEER/rekordbox/export.pdb"), // HFS+ media
};
// Written in addition by recent versions of rekordbox, or as the only
// database for some players
const QStringList kOneLibraryPaths = {
        QStringLiteral("PIONEER/rekordbox/exportLibrary.db"),
        QStringLiteral(".PIONEER/rekordbox/exportLibrary.db"),
};

const QString kLibraryPathKey = QStringLiteral("mixxx.rekordboxfeature.librarypath");

QString pathOf(const TreeItem& item) {
    return item.getData().toList().at(0).toString();
}

/// Whether the tracks are managed on this computer, instead of on a device
/// that was prepared for players.
bool isLocalLibrary(const QString& path) {
    return path.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive) ||
            path.endsWith(QLatin1String(".db"), Qt::CaseInsensitive);
}

/// Returns the first of the paths that exists on the device
QString findFile(const QString& devicePath, const QStringList& paths) {
    const QDir deviceDir(devicePath);
    for (const auto& path : paths) {
        const QFileInfo fileInfo(deviceDir.filePath(path));
        if (fileInfo.exists() && fileInfo.isFile()) {
            return fileInfo.filePath();
        }
    }
    return {};
}

bool hasRekordboxLibrary(const QString& devicePath) {
    return !findFile(devicePath, kPdbPaths).isEmpty() ||
            !findFile(devicePath, kOneLibraryPaths).isEmpty();
}

// This function is executed in a separate thread other than the main thread
// The returned list owns the pointers, but we can't use a unique_ptr because
// the result is passed by a const reference inside QFuture and than copied
// to the main thread requiring a copy-able object.
QList<TreeItem*> findRekordboxDevices() {
    QThread* thisThread = QThread::currentThread();
    thisThread->setPriority(QThread::LowPriority);

    QList<TreeItem*> foundDevices;

#if defined(__WINDOWS__)
    // Repopulate drive list
    QFileInfoList drives = QDir::drives();
    // show drive letters
    foreach (QFileInfo drive, drives) {
        // Using drive.filePath() instead of drive.canonicalPath() as it
        // freezes interface too much if there is a network share mounted
        // (drive letter assigned) but unavailable
        //
        // drive.canonicalPath() make a system call to the underlying filesystem
        // introducing delay if it is unreadable.
        // drive.filePath() doesn't make any access to the filesystem and consequently
        // shorten the delay

        if (hasRekordboxLibrary(drive.filePath())) {
            QString displayPath = drive.filePath();
            if (displayPath.endsWith("/")) {
                displayPath.chop(1);
            }
            QList<QString> data;
            data << drive.filePath();
            data << IS_RECORDBOX_DEVICE;
            auto* pFoundDevice = new TreeItem(
                    std::move(displayPath),
                    QVariant(data));
            foundDevices << pFoundDevice;
        }
    }
#elif defined(__LINUX__)
    // To get devices on Linux, we look for directories under /media and
    // /run/media/$USER.
    QFileInfoList devices;

    // Add folders under /media to devices.
    devices += QDir(QStringLiteral("/media")).entryInfoList(QDir::AllDirs | QDir::NoDotAndDotDot);

    // Add folders under /media/$USER to devices.
    QDir mediaUserDir(QStringLiteral("/media/") + QString::fromLocal8Bit(qgetenv("USER")));
    devices += mediaUserDir.entryInfoList(
            QDir::AllDirs | QDir::NoDotAndDotDot);

    // Add folders under /run/media/$USER to devices.
    QDir runMediaUserDir(QStringLiteral("/run/media/") + QString::fromLocal8Bit(qgetenv("USER")));
    devices += runMediaUserDir.entryInfoList(
            QDir::AllDirs | QDir::NoDotAndDotDot);

    foreach (QFileInfo device, devices) {
        if (hasRekordboxLibrary(device.filePath())) {
            auto* pFoundDevice = new TreeItem(
                    device.fileName(),
                    QVariant(QList<QString>{device.filePath(), IS_RECORDBOX_DEVICE}));
            foundDevices << pFoundDevice;
        }
    }
#else // __APPLE__
    QFileInfoList devices = QDir(QStringLiteral("/Volumes")).entryInfoList(QDir::AllDirs | QDir::NoDotAndDotDot);

    foreach (QFileInfo device, devices) {
        if (hasRekordboxLibrary(device.filePath())) {
            QList<QString> data;
            data << device.filePath();
            data << IS_RECORDBOX_DEVICE;
            auto* pFoundDevice = new TreeItem(
                    device.fileName(),
                    QVariant(data));
            foundDevices << pFoundDevice;
        }
    }
#endif

    return foundDevices;
}

/// The libraries on this computer. The caller owns the items.
QList<TreeItem*> findLocalLibraries(const QString& chosenPath) {
    QList<TreeItem*> libraries;
    const QString masterDbPath = mixxx::rekordbox::findMasterDb();
    if (!masterDbPath.isEmpty() && masterDbPath != chosenPath) {
        libraries << new TreeItem(QObject::tr("Collection"),
                QVariant(QList<QString>{masterDbPath, IS_RECORDBOX_DEVICE}));
    }
    if (!chosenPath.isEmpty() && QFileInfo::exists(chosenPath)) {
        libraries << new TreeItem(QFileInfo(chosenPath).fileName(),
                QVariant(QList<QString>{chosenPath, IS_RECORDBOX_DEVICE}));
    }
    return libraries;
}

mixxx::rekordbox::Library readLibrary(const QString& devicePath) {
    if (devicePath.endsWith(QLatin1String(".db"), Qt::CaseInsensitive)) {
        return mixxx::rekordbox::readMasterDb(devicePath);
    }
    if (isLocalLibrary(devicePath)) {
        QFile file(devicePath);
        if (!file.open(QIODevice::ReadOnly)) {
            throw std::runtime_error(file.errorString().toStdString());
        }
        return mixxx::rekordbox::readXml(&file);
    }
    const QString oneLibraryPath = findFile(devicePath, kOneLibraryPaths);
    const QString pdbPath = findFile(devicePath, kPdbPaths);
    if (!pdbPath.isEmpty()) {
        try {
            QFile file(pdbPath);
            if (!file.open(QIODevice::ReadOnly)) {
                throw std::runtime_error(file.errorString().toStdString());
            }
            return mixxx::rekordbox::readPdb(file.readAll(), devicePath);
        } catch (const std::exception& e) {
            if (oneLibraryPath.isEmpty()) {
                throw;
            }
            qWarning() << "Failed to read" << pdbPath << e.what();
        }
    }
    if (oneLibraryPath.isEmpty()) {
        // The device has been removed in the meantime
        return {};
    }
    return mixxx::rekordbox::readOneLibrary(oneLibraryPath, devicePath);
}

QString parseDeviceDB(mixxx::DbConnectionPoolPtr dbConnectionPool, TreeItem* deviceItem) {
    const QString devicePath = pathOf(*deviceItem);

    // Give thread a low priority
    QThread* thisThread = QThread::currentThread();
    thisThread->setPriority(QThread::LowPriority);

    // Access to the device was requested on the main thread before this
    // worker started (see RekordboxFeature::activateChild()); no dialogs can
    // be shown here. Keep the security token open while the database is read.
    mixxx::FileInfo fileInfo(devicePath);
    const auto securityToken = Sandbox::openSecurityToken(&fileInfo, true);
    if (!Sandbox::canAccess(&fileInfo)) {
        return QString();
    }
    const auto library = readLibrary(devicePath);
    qDebug() << "Found" << library.tracks.size()
             << "audio files in Rekordbox library" << devicePath;

    // The pooler limits the lifetime all thread-local connections,
    // that should be closed immediately before exiting this function.
    const mixxx::DbConnectionPooler dbConnectionPooler(dbConnectionPool);
    QSqlDatabase database = mixxx::DbConnectionPooled(dbConnectionPool);

    // Open the database connection in this thread.
    VERIFY_OR_DEBUG_ASSERT(database.isOpen()) {
        qDebug() << "Failed to open database for Rekordbox parser."
                 << database.lastError();
        return QString();
    }
    ScopedTransaction transaction(database);
    if (!mixxx::rekordbox::importLibrary(database,
                library,
                devicePath,
                QStringLiteral(IS_NOT_RECORDBOX_DEVICE),
                deviceItem)) {
        return QString();
    }
    transaction.commit();

    return devicePath;
}

} // anonymous namespace

RekordboxPlaylistModel::RekordboxPlaylistModel(QObject* parent,
        TrackCollectionManager* trackCollectionManager,
        QSharedPointer<BaseTrackCache> trackSource)
        : BaseExternalPlaylistModel(parent,
                  trackCollectionManager,
                  "mixxx.db.model.rekordbox.playlistmodel",
                  mixxx::rekordbox::kPlaylistsTable,
                  mixxx::rekordbox::kPlaylistTracksTable,
                  trackSource) {
}

void RekordboxPlaylistModel::initSortColumnMapping() {
    // Add a bijective mapping between the SortColumnIds and column indices
    for (int i = 0; i < static_cast<int>(TrackModel::SortColumnId::IdMax); ++i) {
        m_columnIndexBySortColumnId[i] = -1;
    }

    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Artist)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_ARTIST);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Title)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_TITLE);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Album)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_ALBUM);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::AlbumArtist)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_ALBUMARTIST);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Year)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_YEAR);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Genre)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_GENRE);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Composer)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_COMPOSER);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Grouping)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_GROUPING);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::TrackNumber)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_TRACKNUMBER);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::FileType)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_FILETYPE);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::NativeLocation)] =
            fieldIndex(ColumnCache::COLUMN_TRACKLOCATIONSTABLE_LOCATION);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Comment)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_COMMENT);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Duration)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_DURATION);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::BitRate)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_BITRATE);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Bpm)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_BPM);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::ReplayGain)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_REPLAYGAIN);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::DateTimeAdded)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_DATETIMEADDED);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::TimesPlayed)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_TIMESPLAYED);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::LastPlayedAt)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_LAST_PLAYED_AT);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Rating)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_RATING);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Key)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_KEY);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Preview)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_PREVIEW);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Color)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_COLOR);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::CoverArt)] =
            fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_COVERART);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::Position)] =
            fieldIndex(ColumnCache::COLUMN_PLAYLISTTRACKSTABLE_POSITION);
    m_columnIndexBySortColumnId[static_cast<int>(
            TrackModel::SortColumnId::PlaylistDateTimeAdded)] =
            fieldIndex(ColumnCache::COLUMN_PLAYLISTTRACKSTABLE_DATETIMEADDED);

    m_sortColumnIdByColumnIndex.clear();
    for (int i = static_cast<int>(TrackModel::SortColumnId::IdMin);
            i < static_cast<int>(TrackModel::SortColumnId::IdMax);
            ++i) {
        TrackModel::SortColumnId sortColumn = static_cast<TrackModel::SortColumnId>(i);
        m_sortColumnIdByColumnIndex.insert(
                m_columnIndexBySortColumnId[static_cast<int>(sortColumn)],
                sortColumn);
    }
}

TrackPointer RekordboxPlaylistModel::getTrack(const QModelIndex& index) const {
    return loadTrack(index, nullptr, nullptr);
}

QVariant RekordboxPlaylistModel::getRowId(const QModelIndex& index) const {
    return getFieldVariant(index, ColumnCache::COLUMN_PLAYLISTTRACKSTABLE_TRACKID);
}

TrackPointer RekordboxPlaylistModel::loadTrack(const QModelIndex& index,
        const mixxx::rekordbox::ImportHistory* pHistory,
        mixxx::rekordbox::ImportHistory::Result* pResult) const {
    const QString location = getFieldVariant(
            index, ColumnCache::COLUMN_TRACKLOCATIONSTABLE_LOCATION)
                                     .toString();
    if (pHistory && !QFile(location).exists()) {
        // Don't add missing files to the library
        return {};
    }
    TrackPointer track = BaseExternalPlaylistModel::getTrack(index);

    if (!track || !QFile(location).exists()) {
        return track;
    }

    const double timingOffset = mixxx::rekordbox::timingOffsetMillis(location);

    const auto importedTrack = mixxx::rekordbox::loadImportedTrack(m_database,
            getRowId(index));
    // The path is empty if there is no file
    auto analysis = mixxx::rekordbox::readAnlzFiles(
            getFieldVariant(index, ColumnCache::COLUMN_REKORDBOX_ANALYZE_PATH)
                    .toString());
    if (importedTrack.analysis) {
        analysis.cues = importedTrack.analysis->cues;
        if (!importedTrack.analysis->beatMillis.empty() ||
                !importedTrack.analysis->tempoMarkers.empty()) {
            analysis.beatMillis = importedTrack.analysis->beatMillis;
            analysis.tempoMarkers = importedTrack.analysis->tempoMarkers;
        }
    }

    // Libraries on this computer often contain tracks that are also used in
    // Mixxx. Only fill in what is missing there, instead of discarding what
    // has been edited in Mixxx.
    const bool onlyMissing = pHistory || isLocalLibrary(importedTrack.rootPath);
    if (pHistory) {
        *pResult = pHistory->importTrack(track.get(), analysis, timingOffset);
    } else {
        if (onlyMissing) {
            mixxx::rekordbox::removeExistingData(&analysis, *track);
        }
        mixxx::rekordbox::applyAnalysis(track.get(), analysis, timingOffset);
    }

    // Assume that the key of the file the has been analyzed in Recordbox is correct
    // and prevent the AnalyzerKey from re-analyzing.
    // Form 5.4.3 Key format depends on the preferences option:
    // Classic: Abm,B,Ebm,F#,Bbm,Db,Fm,Ab,…,F#m,A,Dbm,E
    // Alphanumeric (Camelot): 1A,1B,2A,2B,3A,3B,4A,4B,…,11A,11B,12A,12B
    // Not reckognized: 1m, 01A
    // Earlier versions allow any format
    // Decision: We normalize the KeyText here to not write garbage to the
    // file metadata and it is unlikely to loose extra info.
    if (!onlyMissing || track->getKey() == mixxx::track::io::key::INVALID) {
        track->setKeys(KeyFactory::makeBasicKeysNormalized(
                getFieldVariant(index, ColumnCache::COLUMN_LIBRARYTABLE_KEY).toString(),
                mixxx::track::io::key::USER));
    }

    if (!onlyMissing || !track->getColor()) {
        track->setColor(mixxx::RgbColor::fromQVariant(
                getFieldVariant(index, ColumnCache::COLUMN_LIBRARYTABLE_COLOR)));
    }

    return track;
}

bool RekordboxPlaylistModel::isColumnHiddenByDefault(int column) {
    if (column == fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_BITRATE)) {
        return true;
    }
    return BaseSqlTableModel::isColumnHiddenByDefault(column);
}

bool RekordboxPlaylistModel::isColumnInternal(int column) {
    return column == fieldIndex(ColumnCache::COLUMN_REKORDBOX_ANALYZE_PATH) ||
            column == fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_KEY_ID) ||
            BaseExternalPlaylistModel::isColumnInternal(column);
}

RekordboxFeature::RekordboxFeature(
        Library* pLibrary,
        UserSettingsPointer pConfig)
        : BaseExternalLibraryFeature(pLibrary, pConfig, QStringLiteral("rekordbox")),
          m_pSidebarModel(make_parented<TreeItemModel>(this)) {
    QString tableName = mixxx::rekordbox::kLibraryTable;
    QString idColumn = LIBRARYTABLE_ID;
    QStringList columns = {
            LIBRARYTABLE_ID,
            LIBRARYTABLE_ARTIST,
            LIBRARYTABLE_TITLE,
            LIBRARYTABLE_ALBUM,
            LIBRARYTABLE_YEAR,
            LIBRARYTABLE_GENRE,
            LIBRARYTABLE_TRACKNUMBER,
            TRACKLOCATIONSTABLE_LOCATION,
            LIBRARYTABLE_COMMENT,
            LIBRARYTABLE_RATING,
            LIBRARYTABLE_DURATION,
            LIBRARYTABLE_BITRATE,
            LIBRARYTABLE_BPM,
            LIBRARYTABLE_KEY,
            LIBRARYTABLE_KEY_ID,
            LIBRARYTABLE_COLOR,
            REKORDBOX_ANALYZE_PATH};

    const QStringList searchColumns = {
            LIBRARYTABLE_ARTIST,
            LIBRARYTABLE_TITLE,
            LIBRARYTABLE_ALBUM,
            LIBRARYTABLE_GENRE,
            LIBRARYTABLE_TRACKNUMBER,
            TRACKLOCATIONSTABLE_LOCATION,
            LIBRARYTABLE_COMMENT};

    m_trackSource = QSharedPointer<BaseTrackCache>::create(
            m_pTrackCollection,
            tableName,
            std::move(idColumn),
            std::move(columns),
            std::move(searchColumns),
            false);
    m_pRekordboxPlaylistModel = make_parented<RekordboxPlaylistModel>(
            this, pLibrary->trackCollectionManager(), m_trackSource);

    m_title = tr("Rekordbox");

    m_pImportIntoLibraryAction =
            make_parented<QAction>(tr("Import into Mixxx Library"), this);
    connect(m_pImportIntoLibraryAction,
            &QAction::triggered,
            this,
            &RekordboxFeature::slotImportIntoLibrary);

    QSqlDatabase database = m_pTrackCollection->database();
    ScopedTransaction transaction(database);
    // Also drops any leftover temporary tables
    mixxx::rekordbox::recreateTables(database);
    transaction.commit();

    connect(&m_devicesFutureWatcher,
            &QFutureWatcher<QList<TreeItem*>>::finished,
            this,
            &RekordboxFeature::onRekordboxDevicesFound);
    connect(&m_tracksFutureWatcher,
            &QFutureWatcher<QString>::finished,
            this,
            &RekordboxFeature::onTracksFound);
    // initialize the model
    m_pSidebarModel->setRootItem(TreeItem::newRoot(this));
}

RekordboxFeature::~RekordboxFeature() {
    m_devicesFuture.waitForFinished();
    m_tracksFuture.waitForFinished();

    // Drop temporary Rekordbox database tables on shutdown
    QSqlDatabase database = m_pTrackCollection->database();
    ScopedTransaction transaction(database);
    mixxx::rekordbox::dropTables(database);
    transaction.commit();
}

void RekordboxFeature::bindLibraryWidget(WLibrary* pLibraryWidget,
        KeyboardEventFilter*) {
    parented_ptr<WLibraryTextBrowser> pEdit = make_parented<WLibraryTextBrowser>(pLibraryWidget);
    pEdit->setHtml(formatRootViewHtml());
    pEdit->setOpenLinks(false);
    connect(pEdit, &WLibraryTextBrowser::anchorClicked, this, &RekordboxFeature::htmlLinkClicked);
    pLibraryWidget->registerView("REKORDBOXHOME", pEdit);
}

void RekordboxFeature::htmlLinkClicked(const QUrl& link) {
    if (QString(link.path()) == "refresh") {
        activate();
    } else if (link.path() == QLatin1String("chooselibrary")) {
        chooseLibraryFile();
    } else {
        qDebug() << "Unknown link clicked" << link;
    }
}

void RekordboxFeature::chooseLibraryFile() {
    SettingsDAO settings(m_pTrackCollection->database());
    const QString path = QFileDialog::getOpenFileName(nullptr,
            tr("Select a Rekordbox collection"),
            settings.getValue(kLibraryPathKey, QDir::homePath()),
            tr("Rekordbox collection") + QStringLiteral(" (*.xml master.db)"));
    if (path.isEmpty()) {
        return;
    }
    // The system sandboxer (if we are sandboxed) has granted us permission to
    // the file. Keep it for future runs.
    mixxx::FileInfo fileInfo(path);
    Sandbox::createSecurityToken(&fileInfo);
    settings.setValue(kLibraryPathKey, path);

    // Read the file again, even if it was the same one before
    clearLastRightClickedIndex();
    TreeItem* pRootItem = m_pSidebarModel->getRootItem();
    for (int row = pRootItem->childRows() - 1; row >= 0; --row) {
        if (isLocalLibrary(pathOf(*pRootItem->child(row)))) {
            removeSource(row);
        }
    }
    activate();
}

void RekordboxFeature::removeSource(int row) {
    // The worker thread adds children to the item
    m_tracksFuture.waitForFinished();
    QSqlDatabase database = m_pTrackCollection->database();
    ScopedTransaction transaction(database);
    mixxx::rekordbox::clearLibrary(database, pathOf(*m_pSidebarModel->getRootItem()->child(row)));
    transaction.commit();
    m_pSidebarModel->removeRows(row, 1);
}

std::unique_ptr<BaseSqlTableModel>
RekordboxFeature::createPlaylistModelForPlaylist(const QVariant& data) {
    VERIFY_OR_DEBUG_ASSERT(data.canConvert<QVariantList>()) {
        return {};
    }
    QVariantList playlists = data.toList();
    VERIFY_OR_DEBUG_ASSERT(playlists.size() > 0) {
        return {};
    }
    auto pModel = std::make_unique<RekordboxPlaylistModel>(
            this, m_pLibrary->trackCollectionManager(), m_trackSource);
    pModel->setPlaylist(playlists.at(0).toString());
    return pModel;
}

void RekordboxFeature::addContextMenuActions(QMenu* pMenu, const QModelIndex& index) {
    const auto* pItem = static_cast<TreeItem*>(index.internalPointer());
    // The tracks of a source are known after it has been opened
    m_pImportIntoLibraryAction->setEnabled(pItem &&
            pItem->getData().toList().value(1).toString() ==
                    QLatin1String(IS_NOT_RECORDBOX_DEVICE) &&
            !m_tracksFuture.isRunning());
    pMenu->addAction(m_pImportIntoLibraryAction);
}

void RekordboxFeature::slotImportIntoLibrary() {
    using Result = mixxx::rekordbox::ImportHistory::Result;
    if (!lastRightClickedIndex().isValid()) {
        return;
    }
    const auto* pSelected = static_cast<TreeItem*>(lastRightClickedIndex().internalPointer());

    // Mixxx has no folders for playlists, so their names become part of the
    // name of the playlist. The tree may change while the import is running.
    const auto fullName = [](const TreeItem* pItem) {
        QStringList names;
        // Neither the invisible root item nor the library
        for (; pItem->parent() && pItem->parent()->parent(); pItem = pItem->parent()) {
            names.prepend(pItem->getLabel());
        }
        return names.join(QStringLiteral(" / "));
    };
    QList<std::pair<QString, QString>> playlists; // path and name
    const std::function<void(const TreeItem*)> addPlaylists = [&](const TreeItem* pItem) {
        playlists.append({pathOf(*pItem), fullName(pItem)});
        for (int row = 0; row < pItem->childRows(); ++row) {
            addPlaylists(pItem->child(row));
        }
    };
    addPlaylists(pSelected);

    RekordboxPlaylistModel model(this, m_pLibrary->trackCollectionManager(), m_trackSource);
    const auto selectPlaylist = [&model](const QString& path) {
        model.setPlaylist(path);
        model.setSort(model.fieldIndex(ColumnCache::COLUMN_PLAYLISTTRACKSTABLE_POSITION),
                Qt::AscendingOrder);
        model.select();
        return model.rowCount();
    };
    int total = 0;
    for (const auto& [path, name] : std::as_const(playlists)) {
        total += selectPlaylist(path);
    }

    const mixxx::rekordbox::ImportHistory history(m_pTrackCollection->database());
    QProgressDialog progress(tr("Importing from Rekordbox..."), tr("Cancel"), 0, total);
    progress.setWindowModality(Qt::ApplicationModal);
    QHash<qint64, TrackId> trackIds;
    QMap<Result, int> trackResults;
    QMap<Result, int> playlistResults;
    int missing = 0;
    int done = 0;
    QList<TrackId> playlistTrackIds;
    for (const auto& [path, name] : std::as_const(playlists)) {
        const int rows = selectPlaylist(path);
        playlistTrackIds.clear();
        for (int row = 0; row < rows && !progress.wasCanceled(); ++row) {
            const QModelIndex index = model.index(row, 0);
            const qint64 rowId = model.getRowId(index).toLongLong();
            auto it = trackIds.find(rowId);
            if (it == trackIds.end()) {
                Result result = Result::Unchanged;
                const TrackPointer pTrack = model.loadTrack(index, &history, &result);
                it = trackIds.insert(rowId, pTrack ? pTrack->getId() : TrackId());
                if (pTrack) {
                    ++trackResults[result];
                } else {
                    ++missing;
                }
            }
            if (it->isValid()) {
                playlistTrackIds.append(*it);
            }
            // Also processes events
            progress.setValue(++done);
        }
        if (progress.wasCanceled()) {
            // An incomplete playlist would look like a changed one
            break;
        }
        if (!name.isEmpty()) {
            ++playlistResults[history.importPlaylist(
                    &m_pTrackCollection->getPlaylistDAO(), path, name, playlistTrackIds)];
        }
    }
    progress.reset();

    QStringList lines;
    const auto addLine = [&lines](const QString& text, int count) {
        if (count > 0) {
            lines.append(text.arg(count));
        }
    };
    addLine(tr("Imported tracks: %1"), trackResults.value(Result::Imported));
    addLine(tr("Updated tracks: %1"), trackResults.value(Result::Updated));
    addLine(tr("Unchanged tracks: %1"), trackResults.value(Result::Unchanged));
    addLine(tr("Tracks not updated because their cues were edited in Mixxx: %1"),
            trackResults.value(Result::KeptEdited));
    addLine(tr("Tracks without a file: %1"), missing);
    addLine(tr("Imported playlists: %1"), playlistResults.value(Result::Imported));
    addLine(tr("Updated playlists: %1"), playlistResults.value(Result::Updated));
    addLine(tr("Playlists not updated because they were edited in Mixxx: %1"),
            playlistResults.value(Result::KeptEdited));
    if (lines.isEmpty()) {
        lines.append(tr("No tracks found."));
    }
    QMessageBox::information(nullptr, tr("Import from Rekordbox"), lines.join(QChar('\n')));
}

QVariant RekordboxFeature::title() {
    return m_title;
}

bool RekordboxFeature::isSupported() {
    return true;
}

TreeItemModel* RekordboxFeature::sidebarModel() const {
    return m_pSidebarModel;
}

QString RekordboxFeature::formatRootViewHtml() const {
    QString title = tr("Rekordbox");
    QString summary = tr(
            "Reads databases exported for Pioneer CDJ / XDJ players using "
            "the Rekordbox Export mode.<br/>"
            "Rekordbox can only export to USB or SD devices with a FAT or "
            "HFS file system.<br/>"
            "Mixxx can read a database from any device that contains the "
            "database folders (<tt>PIONEER</tt> and <tt>Contents</tt>).<br/>"
            "Not supported are Rekordbox databases that have been moved to "
            "an external device via<br/>"
            "<i>Preferences > Advanced > Database management</i>.<br/>"
            "<br/>"
            "The collection of Rekordbox 6 or later on this computer is found "
            "automatically. For other versions or computers, choose a copy of "
            "<tt>master.db</tt> or a file created with "
            "<i>File > Export Collection in xml format</i>.<br/>"
            "<br/>"
            "The following data is read:");

    QStringList items;

    items
            << tr("Folders")
            << tr("Playlists")
            << tr("Beatgrids")
            << tr("Hot cues")
            << tr("Memory cues")
            << tr("Loops (only the first loop is currently usable in Mixxx)");

    QString html;
    QString refreshLink = tr("Check for attached Rekordbox USB / SD devices (refresh)");
    html.append(QString("<h2>%1</h2>").arg(title));
    html.append(QString("<p>%1</p>").arg(summary));
    html.append(QString("<ul>"));
    for (const auto& item : std::as_const(items)) {
        html.append(QString("<li>%1</li>").arg(item));
    }
    html.append(QString("</ul>"));

    //Colorize links in lighter blue, instead of QT default dark blue.
    //Links are still different from regular text, but readable on dark/light backgrounds.
    //https://github.com/mixxxdj/mixxx/issues/9103
    html.append(QString("<a style=\"color:#0496FF;\" href=\"refresh\">%1</a>")
                        .arg(refreshLink));
    html.append(QStringLiteral(
            "<br/><br/>"
            "<a style=\"color:#0496FF;\" href=\"chooselibrary\">%1</a>")
                    .arg(tr("Choose Rekordbox collection file...")));
    return html;
}

void RekordboxFeature::refreshLibraryModels() {
}

void RekordboxFeature::activate() {
    qDebug() << "RekordboxFeature::activate()";

    // Let a worker thread do the XML parsing
    const QString chosenPath =
            SettingsDAO(m_pTrackCollection->database()).getValue(kLibraryPathKey);
    m_devicesFuture = QtConcurrent::run([chosenPath] {
        return findLocalLibraries(chosenPath) + findRekordboxDevices();
    });
    m_devicesFutureWatcher.setFuture(m_devicesFuture);
    m_title = tr("(loading) Rekordbox");
    //calls a slot in the sidebar model such that 'Rekordbox (isLoading)' is displayed.
    emit featureIsLoading(this, true);

    emit enableCoverArtDisplay(true);
    emit switchToView("REKORDBOXHOME");
    emit disableSearch();
}

void RekordboxFeature::activateChild(const QModelIndex& index) {
    if (!index.isValid()) {
        return;
    }

    //access underlying TreeItem object
    TreeItem* item = static_cast<TreeItem*>(index.internalPointer());
    if (!(item && item->getData().isValid())) {
        return;
    }

    // TreeItem list data holds 2 values in a QList and have different meanings.
    // If the 2nd QList element IS_RECORDBOX_DEVICE, the 1st element is the
    // filesystem device path, and the parseDeviceDB concurrent thread to parse
    // the Rekcordbox database is initiated. If the 2nd element is
    // IS_NOT_RECORDBOX_DEVICE, the 1st element is the playlist path and it is
    // activated.
    QList<QVariant> data = item->getData().toList();
    QString playlist = data[0].toString();
    bool doParseDeviceDB = data[1].toString() == IS_RECORDBOX_DEVICE;

    qDebug() << "RekordboxFeature::activateChild " << item->getLabel()
             << " playlist: " << playlist << " doParseDeviceDB: " << doParseDeviceDB;

    if (doParseDeviceDB) {
        qDebug() << "Parse Rekordbox Device DB: " << playlist;

        // parseDeviceDB() runs on a worker thread, which must not show the
        // sandbox permission dialogs, so ask for access here. Ask for the
        // whole device (playlist holds its path): that also covers the ANLZ
        // files and the tracks, so loading a track from it doesn't ask again.
        mixxx::FileInfo deviceInfo(playlist);
        if (!Sandbox::askForAccess(&deviceInfo)) {
            return;
        }

        // Let a worker thread do the XML parsing
        m_tracksFuture = QtConcurrent::run(parseDeviceDB, static_cast<Library*>(parent())->dbConnectionPool(), item);
        m_tracksFutureWatcher.setFuture(m_tracksFuture);

        m_loadingIndex = index;

        // This device is now a playlist element, future activations should treat is
        // as such
        data[1] = QVariant(IS_NOT_RECORDBOX_DEVICE);
        item->setData(QVariant(data));
    } else {
        qDebug() << "Activate Rekordbox Playlist: " << playlist;
        m_pRekordboxPlaylistModel->setPlaylist(playlist);
        emit showTrackModel(m_pRekordboxPlaylistModel);
    }
}

void RekordboxFeature::onRekordboxDevicesFound() {
    const QList<TreeItem*> result = m_devicesFuture.result();
    auto foundDevices = std::vector<std::unique_ptr<TreeItem>>(result.cbegin(), result.cend());

    clearLastRightClickedIndex();

    TreeItem* root = m_pSidebarModel->getRootItem();
    QSqlDatabase database = m_pTrackCollection->database();

    if (foundDevices.size() == 0) {
        // No Rekordbox devices found
        m_tracksFuture.waitForFinished();
        ScopedTransaction transaction(database);

        mixxx::rekordbox::recreateTables(database);
        transaction.commit();

        if (root->childRows() > 0) {
            // Devices have since been unmounted
            m_pSidebarModel->removeRows(0, root->childRows());
        }
    } else {
        for (int deviceIndex = root->childRows() - 1; deviceIndex >= 0; deviceIndex--) {
            TreeItem* child = root->child(deviceIndex);
            bool removeChild = true;

            for (const auto& pDeviceFound : foundDevices) {
                if (pathOf(*pDeviceFound) == pathOf(*child)) {
                    removeChild = false;
                    break;
                }
            }

            if (removeChild) {
                // Device has since been unmounted, cleanup DB
                removeSource(deviceIndex);
            }
        }

        std::vector<std::unique_ptr<TreeItem>> childrenToAdd;

        for (auto&& pDeviceFound : foundDevices) {
            bool addNewChild = true;
            for (int deviceIndex = 0; deviceIndex < root->childRows(); deviceIndex++) {
                TreeItem* child = root->child(deviceIndex);

                if (pathOf(*pDeviceFound) == pathOf(*child)) {
                    // This device already exists in the TreeModel, don't add or parse is again
                    addNewChild = false;
                }
            }

            if (addNewChild) {
                childrenToAdd.push_back(std::move(pDeviceFound));
            }
        }

        if (!childrenToAdd.empty()) {
            m_pSidebarModel->insertTreeItemRows(std::move(childrenToAdd), 0);
        }
    }

    // calls a slot in the sidebarmodel such that 'isLoading' is removed from the feature title.
    m_title = tr("Rekordbox");
    emit featureLoadingFinished(this);
}

void RekordboxFeature::onTracksFound() {
    qDebug() << "onTracksFound";
    m_pSidebarModel->triggerRepaint();

    QString devicePlaylist;
    try {
        devicePlaylist = m_tracksFuture.result();
    } catch (const std::exception& e) {
        qWarning() << "Failed to load Rekordbox database:" << e.what();
    }

    if (!m_loadingIndex.isValid()) {
        // The device has been removed in the meantime
        return;
    }

    if (devicePlaylist.isEmpty()) {
        // Allow another attempt when the device is activated the next time
        auto* pItem = static_cast<TreeItem*>(m_loadingIndex.internalPointer());
        QList<QVariant> data = pItem->getData().toList();
        data[1] = QVariant(IS_RECORDBOX_DEVICE);
        pItem->setData(QVariant(data));
        if (pItem->childRows() > 0) {
            m_pSidebarModel->removeRows(0, pItem->childRows(), m_loadingIndex);
        }
        return;
    }

    qDebug() << "Show Rekordbox Device Playlist: " << devicePlaylist;

    m_pRekordboxPlaylistModel->setPlaylist(devicePlaylist);
    emit showTrackModel(m_pRekordboxPlaylistModel);
}
