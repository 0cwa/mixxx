#pragma once

#include <QByteArray>
#include <QString>

/// Converts between plain SQLite databases and the default format of
/// SQLCipher 4, which rekordbox uses for its databases.
///
/// Only whole files are converted. That is all we need and avoids linking a
/// second copy of SQLite into Mixxx, whose symbols would clash with the one
/// used by Qt.
namespace mixxx {
namespace sqlcipher {

/// Bytes that SQLCipher reserves at the end of each page. A plain database
/// must have been created with the same number of reserved bytes to be
/// encrypted. See createPlainDatabase().
constexpr int kReservedBytes = 80;
constexpr int kPageSize = 4096;

/// Decrypts a database including the transactions that have only been written
/// to its write-ahead log so far. The source files are not modified.
///
/// Throws std::runtime_error if the passphrase is wrong, if the files are
/// corrupt or if they keep changing while they are read.
void decryptDatabase(const QString& encryptedPath,
        const QString& plainPath,
        const QByteArray& passphrase);

/// Creates an empty database that is suitable for encryptDatabase().
///
/// Throws std::runtime_error on failure.
void createPlainDatabase(const QString& plainPath);

/// Encrypts a database that is not in use.
///
/// Throws std::runtime_error on failure.
void encryptDatabase(const QString& plainPath,
        const QString& encryptedPath,
        const QByteArray& passphrase);

} // namespace sqlcipher
} // namespace mixxx
