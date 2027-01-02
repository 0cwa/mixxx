// The schema and the values of the property table were taken from rbxport
// (https://github.com/chrisle/rbxport), copyright (c) 2026 Chris Le, which is
// licensed under the GNU General Public License, version 2 or later.

#include "library/rekordbox/rekordboxonelibrarywriter.h"

#include <QDate>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QVariant>
#include <cmath>
#include <exception>
#include <stdexcept>

#include "library/rekordbox/rekordboxexport.h"
#include "library/rekordbox/rekordboxsqlreader.h"
#include "library/rekordbox/sqlcipher.h"

namespace mixxx {
namespace rekordbox {

namespace {

/// Some of the tables remain empty but must exist.
constexpr const char* kSchema[] = {
        "CREATE TABLE album(album_id integer primary key, name varchar, "
        "artist_id integer, image_id integer, isComplation integer, "
        "nameForSearch varchar)",
        "CREATE TABLE artist(artist_id integer primary key, name varchar, "
        "nameForSearch varchar)",
        "CREATE TABLE category(category_id integer primary key, "
        "menuItem_id integer, sequenceNo integer, isVisible integer)",
        "CREATE TABLE color(color_id integer primary key, name varchar)",
        "CREATE TABLE content(content_id integer primary key, "
        "title varchar, titleForSearch varchar, subtitle varchar, "
        "bpmx100 integer, length integer, trackNo integer, discNo integer, "
        "artist_id_artist integer, artist_id_remixer integer, "
        "artist_id_originalArtist integer, artist_id_composer integer, "
        "artist_id_lyricist integer, album_id integer, genre_id integer, "
        "label_id integer, key_id integer, color_id integer, "
        "image_id integer, djComment varchar, rating integer, "
        "releaseYear integer, releaseDate varchar, dateCreated varchar, "
        "dateAdded varchar, path varchar, fileName varchar, "
        "fileSize integer, fileType integer, bitrate integer, "
        "bitDepth integer, samplingRate integer, isrc varchar, "
        "djPlayCount integer, isHotCueAutoLoadOn integer, "
        "isKuvoDeliverStatusOn integer, kuvoDeliveryComment varchar, "
        "masterDbId integer, masterContentId integer, "
        "analysisDataFilePath varchar, analysedBits integer, "
        "contentLink integer, hasModified integer, cueUpdateCount integer, "
        "analysisDataUpdateCount integer, informationUpdateCount integer)",
        "CREATE TABLE cue(cue_id integer primary key, content_id integer, "
        "kind integer, colorTableIndex integer, cueComment varchar, "
        "isActiveLoop integer, beatLoopNumerator integer, "
        "beatLoopDenominator integer, inUsec integer, outUsec integer, "
        "in150FramePerSec integer, out150FramePerSec integer, "
        "inMpegFrameNumber integer, outMpegFrameNumber integer, "
        "inMpegAbs integer, outMpegAbs integer, "
        "inDecodingStartFramePosition integer, "
        "outDecodingStartFramePosition integer, "
        "inFileOffsetInBlock integer, OutFileOffsetInBlock integer, "
        "inNumberOfSampleInBlock integer, outNumberOfSampleInBlock integer)",
        "CREATE TABLE genre(genre_id integer primary key, name varchar)",
        "CREATE TABLE history(history_id integer primary key, "
        "sequenceNo integer, name varchar, attribute integer, "
        "history_id_parent integer)",
        "CREATE TABLE history_content(history_id integer, "
        "content_id integer, sequenceNo integer)",
        "CREATE TABLE hotCueBankList(hotCueBankList_id integer primary key, "
        "sequenceNo integer, name varchar, image_id integer, "
        "attribute integer, hotCueBankList_id_parent integer)",
        "CREATE TABLE hotCueBankList_cue(hotCueBankList_id integer, "
        "cue_id integer, sequenceNo integer)",
        "CREATE TABLE image(image_id integer primary key, path varchar)",
        "CREATE TABLE key(key_id integer primary key, name varchar)",
        "CREATE TABLE label(label_id integer primary key, name varchar)",
        "CREATE TABLE menuItem(menuItem_id integer primary key, "
        "kind integer, name varchar)",
        "CREATE TABLE myTag(myTag_id integer primary key, "
        "sequenceNo integer, name varchar, attribute integer, "
        "myTag_id_parent integer)",
        "CREATE TABLE myTag_content(myTag_id integer, content_id integer)",
        "CREATE TABLE playlist(playlist_id integer primary key, "
        "sequenceNo integer, name varchar, image_id integer, "
        "attribute integer, playlist_id_parent integer)",
        "CREATE TABLE playlist_content(playlist_id integer, "
        "content_id integer, sequenceNo integer)",
        "CREATE TABLE property(deviceName varchar, dbVersion varchar, "
        "numberOfContents integer, createdDate varchar, "
        "backGroundColorType integer, myTagMasterDBID integer)",
        "CREATE TABLE recommendedLike(content_id_1 integer, "
        "content_id_2 integer, rating integer, createdDate integer)",
        "CREATE TABLE sort(sort_id integer primary key, "
        "menuItem_id integer, sequenceNo integer, isVisible integer, "
        "isSelectedAsSubColumn integer)"};

const QString kDatabaseVersion = QStringLiteral("10000");

void insert(const QSqlDatabase& database, const QString& table, const QVariantMap& row) {
    QStringList columns;
    QStringList placeholders;
    columns.reserve(row.size());
    placeholders.reserve(row.size());
    for (auto it = row.constBegin(); it != row.constEnd(); ++it) {
        columns.append(it.key());
        placeholders.append(QChar(':') + it.key());
    }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3)")
                    .arg(table,
                            columns.join(QChar(',')),
                            placeholders.join(QChar(','))));
    for (auto it = row.constBegin(); it != row.constEnd(); ++it) {
        query.bindValue(QChar(':') + it.key(), it.value());
    }
    if (!query.exec()) {
        throw std::runtime_error(query.lastError().text().toStdString());
    }
}

void exec(const QSqlDatabase& database, const QString& statement) {
    QSqlQuery query(database);
    if (!query.exec(statement)) {
        throw std::runtime_error(query.lastError().text().toStdString());
    }
}

void insertNames(const QSqlDatabase& database, const QString& table, const NameTable& names) {
    int id = 0;
    for (const QString& name : names.names()) {
        QVariantMap row{{table + QStringLiteral("_id"), ++id}, {QStringLiteral("name"), name}};
        if (table == QLatin1String("artist")) {
            row.insert(QStringLiteral("nameForSearch"), name);
        }
        insert(database, table, row);
    }
}

void insertMenus(const QSqlDatabase& database) {
    for (const MenuItem& item : kMenuItems) {
        insert(database,
                QStringLiteral("menuItem"),
                {{QStringLiteral("menuItem_id"), item.id},
                        {QStringLiteral("kind"), item.kind},
                        {QStringLiteral("name"), menuItemName(item)}});
    }
    for (const MenuCategory& category : kMenuCategories) {
        insert(database,
                QStringLiteral("category"),
                {{QStringLiteral("category_id"), category.id},
                        {QStringLiteral("menuItem_id"), category.menuItemId},
                        {QStringLiteral("sequenceNo"), category.position},
                        {QStringLiteral("isVisible"), category.position > 0 ? 1 : 0}});
    }
    for (const MenuCategory& sort : kMenuSorts) {
        insert(database,
                QStringLiteral("sort"),
                {{QStringLiteral("sort_id"), sort.id},
                        {QStringLiteral("menuItem_id"), sort.menuItemId},
                        {QStringLiteral("sequenceNo"), sort.position},
                        {QStringLiteral("isVisible"), sort.position > 0 ? 1 : 0},
                        {QStringLiteral("isSelectedAsSubColumn"), 0}});
    }
    int colorId = 0;
    for (const QString& name : kColorNames) {
        insert(database,
                QStringLiteral("color"),
                {{QStringLiteral("color_id"), ++colorId}, {QStringLiteral("name"), name}});
    }
}

void insertTrack(const QSqlDatabase& database, const ExportNames& names, const Track& track) {
    insert(database,
            QStringLiteral("content"),
            {
                    {QStringLiteral("content_id"), track.id},
                    {QStringLiteral("title"), track.title},
                    {QStringLiteral("titleForSearch"), track.title},
                    {QStringLiteral("bpmx100"), static_cast<int>(std::lround(track.bpm * 100))},
                    {QStringLiteral("length"), track.durationSeconds},
                    {QStringLiteral("trackNo"), track.trackNumber},
                    {QStringLiteral("discNo"), 0},
                    {QStringLiteral("artist_id_artist"), names.artists.id(track.artist)},
                    {QStringLiteral("album_id"), names.albums.id(track.album)},
                    {QStringLiteral("genre_id"), names.genres.id(track.genre)},
                    {QStringLiteral("label_id"), 0},
                    {QStringLiteral("key_id"), names.keys.id(track.key)},
                    {QStringLiteral("color_id"), colorToId(track.color)},
                    {QStringLiteral("djComment"), track.comment},
                    {QStringLiteral("rating"), track.rating},
                    {QStringLiteral("releaseYear"), track.year},
                    {QStringLiteral("releaseDate"), QString(QLatin1String(""))},
                    {QStringLiteral("dateCreated"), QString(QLatin1String(""))},
                    {QStringLiteral("isrc"), QString(QLatin1String(""))},
                    {QStringLiteral("analysedBits"), 0},
                    {QStringLiteral("dateAdded"), track.dateAdded.toString(Qt::ISODate)},
                    {QStringLiteral("path"), track.location},
                    {QStringLiteral("fileName"), fileName(track.location)},
                    {QStringLiteral("fileSize"), track.fileSize},
                    {QStringLiteral("fileType"), fileType(track.location)},
                    {QStringLiteral("bitrate"), track.bitrate},
                    {QStringLiteral("bitDepth"), track.bitDepth},
                    {QStringLiteral("samplingRate"), track.sampleRate},
                    {QStringLiteral("djPlayCount"), track.playCount},
                    {QStringLiteral("isHotCueAutoLoadOn"), 1},
                    {QStringLiteral("masterDbId"), 0},
                    {QStringLiteral("masterContentId"), track.id},
                    {QStringLiteral("analysisDataFilePath"), track.analyzePath},
                    {QStringLiteral("contentLink"), kContentLink},
                    {QStringLiteral("hasModified"), 0},
            });
}

void fill(const QSqlDatabase& database, const Library& library, const QString& deviceName) {
    exec(database, QStringLiteral("BEGIN"));
    for (const char* statement : kSchema) {
        exec(database, QString::fromLatin1(statement));
    }
    insertMenus(database);

    const ExportNames names(library);
    insertNames(database, QStringLiteral("artist"), names.artists);
    insertNames(database, QStringLiteral("album"), names.albums);
    insertNames(database, QStringLiteral("genre"), names.genres);
    insertNames(database, QStringLiteral("key"), names.keys);
    for (const Track& track : library.tracks) {
        insertTrack(database, names, track);
    }
    for (const Playlist& playlist : library.playlists) {
        insert(database,
                QStringLiteral("playlist"),
                {{QStringLiteral("playlist_id"), playlist.id},
                        {QStringLiteral("sequenceNo"), playlist.sortOrder},
                        {QStringLiteral("name"), playlist.name},
                        {QStringLiteral("attribute"), playlist.isFolder ? 1 : 0},
                        {QStringLiteral("playlist_id_parent"), playlist.parentId}});
        int position = 0;
        for (const qint64 trackId : playlist.trackIds) {
            insert(database,
                    QStringLiteral("playlist_content"),
                    {{QStringLiteral("playlist_id"), playlist.id},
                            {QStringLiteral("content_id"), trackId},
                            {QStringLiteral("sequenceNo"), ++position}});
        }
    }
    insert(database,
            QStringLiteral("property"),
            {{QStringLiteral("deviceName"), deviceName},
                    {QStringLiteral("dbVersion"), kDatabaseVersion},
                    {QStringLiteral("numberOfContents"),
                            static_cast<qint64>(library.tracks.size())},
                    {QStringLiteral("createdDate"),
                            QDate::currentDate().toString(Qt::ISODate)},
                    {QStringLiteral("backGroundColorType"), 0},
                    {QStringLiteral("myTagMasterDBID"), 0}});
    exec(database, QStringLiteral("COMMIT"));
}

} // anonymous namespace

void writeOneLibrary(const Library& library,
        const QString& databasePath,
        const QString& deviceName) {
    const QTemporaryDir directory;
    if (!directory.isValid()) {
        throw std::runtime_error(directory.errorString().toStdString());
    }
    const QString plainPath = directory.filePath(QStringLiteral("plain.db"));
    sqlcipher::createPlainDatabase(plainPath);

    const QString connectionName = QUuid::createUuid().toString();
    std::exception_ptr pException;
    {
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        database.setDatabaseName(plainPath);
        try {
            if (!database.open()) {
                throw std::runtime_error(database.lastError().text().toStdString());
            }
            fill(database, library, deviceName);
        } catch (const std::exception&) {
            pException = std::current_exception();
        }
        database.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
    if (pException) {
        std::rethrow_exception(pException);
    }
    sqlcipher::encryptDatabase(plainPath, databasePath, kOneLibraryPassphrase);
}

} // namespace rekordbox
} // namespace mixxx
