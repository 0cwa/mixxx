#include "library/rekordbox/sqlcipher.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMessageAuthenticationCode>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QtEndian>
#include <array>
#include <cstring>
#include <stdexcept>

namespace mixxx {
namespace sqlcipher {

namespace {

// The default parameters of SQLCipher 4
constexpr int kKeyIterations = 256000;
constexpr int kMacKeyIterations = 2;
constexpr char kMacSaltMask = 0x3a;
constexpr int kKeySize = 32;
constexpr int kSaltSize = 16;
constexpr int kIvSize = 16;
constexpr int kMacSize = 64;
static_assert(kReservedBytes == kIvSize + kMacSize);

// The first bytes of an SQLite database. SQLCipher stores the salt instead.
constexpr char kMagic[] = "SQLite format 3";
static_assert(sizeof(kMagic) == kSaltSize);

constexpr int kWalHeaderSize = 32;
constexpr int kWalFrameHeaderSize = 24;

/// AES-256 in CBC mode. Qt doesn't provide a cipher. The tables make this
/// vulnerable to timing attacks, which doesn't matter here because the
/// passphrases of rekordbox are public knowledge.
class Aes256 {
  public:
    static constexpr int kBlockSize = 16;
    static constexpr int kRounds = 14;

    explicit Aes256(const QByteArray& key) {
        const auto& t = tables();
        for (int i = 0; i < 8; ++i) {
            m_encryptionKey[i] = qFromBigEndian<quint32>(key.constData() + 4 * i);
        }
        quint32 rcon = 1;
        for (int i = 8; i < kWords; ++i) {
            quint32 word = m_encryptionKey[i - 1];
            if (i % 8 == 0) {
                word = substitute(t.sbox, rotateLeft(word, 8)) ^ (rcon << 24);
                rcon = multiplyBy2(rcon);
            } else if (i % 8 == 4) {
                word = substitute(t.sbox, word);
            }
            m_encryptionKey[i] = m_encryptionKey[i - 8] ^ word;
        }
        // The equivalent inverse cipher uses the round keys in reverse order
        // and transformed by InvMixColumns, except for the outer ones.
        for (int round = 0; round <= kRounds; ++round) {
            for (int i = 0; i < 4; ++i) {
                quint32 word = m_encryptionKey[4 * (kRounds - round) + i];
                if (round > 0 && round < kRounds) {
                    word = t.decrypt[t.sbox[word >> 24]] ^
                            rotateRight(t.decrypt[t.sbox[(word >> 16) & 0xff]], 8) ^
                            rotateRight(t.decrypt[t.sbox[(word >> 8) & 0xff]], 16) ^
                            rotateRight(t.decrypt[t.sbox[word & 0xff]], 24);
                }
                m_decryptionKey[4 * round + i] = word;
            }
        }
    }

    /// `size` must be a multiple of the block size
    void encryptCbc(char* pData, int size, const char* pIv) const {
        const char* pPrevious = pIv;
        for (int offset = 0; offset < size; offset += kBlockSize) {
            char* pBlock = pData + offset;
            for (int i = 0; i < kBlockSize; ++i) {
                pBlock[i] ^= pPrevious[i];
            }
            transform<1>(pBlock, m_encryptionKey, tables().encrypt, tables().sbox);
            pPrevious = pBlock;
        }
    }

    void decryptCbc(char* pData, int size, const char* pIv) const {
        std::array<char, kBlockSize> previous;
        std::memcpy(previous.data(), pIv, kBlockSize);
        for (int offset = 0; offset < size; offset += kBlockSize) {
            char* pBlock = pData + offset;
            std::array<char, kBlockSize> current;
            std::memcpy(current.data(), pBlock, kBlockSize);
            transform<3>(pBlock, m_decryptionKey, tables().decrypt, tables().inverseSbox);
            for (int i = 0; i < kBlockSize; ++i) {
                pBlock[i] ^= previous[i];
            }
            previous = current;
        }
    }

  private:
    static constexpr int kWords = 4 * (kRounds + 1);
    using Key = std::array<quint32, kWords>;

    struct Tables {
        std::array<quint8, 256> sbox;
        std::array<quint8, 256> inverseSbox;
        // SubBytes combined with MixColumns for the first byte of a column.
        // The others are rotations of it.
        std::array<quint32, 256> encrypt;
        std::array<quint32, 256> decrypt;
    };

    static quint32 rotateLeft(quint32 value, int bits) {
        return (value << bits) | (value >> (32 - bits));
    }
    static quint32 rotateRight(quint32 value, int bits) {
        return (value >> bits) | (value << (32 - bits));
    }
    static quint32 multiplyBy2(quint32 value) {
        return ((value << 1) ^ ((value & 0x80) ? 0x1b : 0)) & 0xff;
    }
    static quint32 multiply(quint32 lhs, quint32 rhs) {
        quint32 product = 0;
        for (; rhs != 0; rhs >>= 1) {
            if (rhs & 1) {
                product ^= lhs;
            }
            lhs = multiplyBy2(lhs);
        }
        return product;
    }
    static quint32 substitute(const std::array<quint8, 256>& sbox, quint32 word) {
        return (quint32{sbox[word >> 24]} << 24) |
                (quint32{sbox[(word >> 16) & 0xff]} << 16) |
                (quint32{sbox[(word >> 8) & 0xff]} << 8) |
                quint32{sbox[word & 0xff]};
    }

    static const Tables& tables() {
        static const Tables s_tables = []() {
            Tables t;
            // Walk through all non-zero elements p with their inverses q,
            // using the generator 3 and its inverse 0xf6.
            quint32 p = 1;
            quint32 q = 1;
            do {
                p = multiply(p, 3);
                q = multiply(q, 0xf6);
                const quint32 doubled = q | (q << 8);
                t.sbox[p] = static_cast<quint8>((q ^ (doubled >> 7) ^
                                                        (doubled >> 6) ^
                                                        (doubled >> 5) ^
                                                        (doubled >> 4) ^ 0x63) &
                        0xff);
            } while (p != 1);
            t.sbox[0] = 0x63;
            for (int i = 0; i < 256; ++i) {
                t.inverseSbox[t.sbox[i]] = static_cast<quint8>(i);
            }
            for (int i = 0; i < 256; ++i) {
                const quint32 s = t.sbox[i];
                t.encrypt[i] = (multiply(s, 2) << 24) | (s << 16) |
                        (s << 8) | multiply(s, 3);
                const quint32 r = t.inverseSbox[i];
                t.decrypt[i] = (multiply(r, 14) << 24) | (multiply(r, 9) << 16) |
                        (multiply(r, 13) << 8) | multiply(r, 11);
            }
            return t;
        }();
        return s_tables;
    }

    /// ShiftRows moves the bytes by Shift columns per row: 1 to encrypt and 3,
    /// i.e. backwards by 1, to decrypt.
    template<int Shift>
    static void transform(char* pBlock,
            const Key& key,
            const std::array<quint32, 256>& table,
            const std::array<quint8, 256>& sbox) {
        std::array<quint32, 4> state;
        for (int i = 0; i < 4; ++i) {
            state[i] = qFromBigEndian<quint32>(pBlock + 4 * i) ^ key[i];
        }
        for (int round = 1; round < kRounds; ++round) {
            std::array<quint32, 4> next;
            for (int i = 0; i < 4; ++i) {
                next[i] = table[state[i] >> 24] ^
                        rotateRight(table[(state[(i + Shift) % 4] >> 16) & 0xff], 8) ^
                        rotateRight(table[(state[(i + 2) % 4] >> 8) & 0xff], 16) ^
                        rotateRight(table[state[(i + 3 * Shift) % 4] & 0xff], 24) ^
                        key[4 * round + i];
            }
            state = next;
        }
        for (int i = 0; i < 4; ++i) {
            const quint32 word = (quint32{sbox[state[i] >> 24]} << 24) |
                    (quint32{sbox[(state[(i + Shift) % 4] >> 16) & 0xff]} << 16) |
                    (quint32{sbox[(state[(i + 2) % 4] >> 8) & 0xff]} << 8) |
                    quint32{sbox[state[(i + 3 * Shift) % 4] & 0xff]};
            qToBigEndian(word ^ key[4 * kRounds + i], pBlock + 4 * i);
        }
    }

    Key m_encryptionKey;
    Key m_decryptionKey;
};

/// Encrypts and decrypts single pages.
class Codec {
  public:
    Codec(const QByteArray& passphrase, const QByteArray& salt)
            : m_salt(salt),
              m_key(QPasswordDigestor::deriveKeyPbkdf2(
                      QCryptographicHash::Sha512,
                      passphrase,
                      salt,
                      kKeyIterations,
                      kKeySize)),
              m_macKey(deriveMacKey(m_key, salt)),
              m_aes(m_key) {
    }

    void decryptPage(QByteArray* pPage, quint32 pageNumber) const {
        const int start = firstByte(pageNumber);
        const int size = kPageSize - kReservedBytes - start;
        const char* pIv = pPage->constData() + kPageSize - kReservedBytes;
        const QByteArray storedMac = pPage->right(kMacSize);
        if (mac(*pPage, pageNumber) != storedMac) {
            throw std::runtime_error("wrong passphrase or corrupt page");
        }
        QByteArray iv(pIv, kIvSize);
        m_aes.decryptCbc(pPage->data() + start, size, iv.constData());
        if (pageNumber == 1) {
            std::memcpy(pPage->data(), kMagic, kSaltSize);
        }
    }

    void encryptPage(QByteArray* pPage, quint32 pageNumber) const {
        const int start = firstByte(pageNumber);
        const int size = kPageSize - kReservedBytes - start;
        std::array<quint32, kIvSize / sizeof(quint32)> iv;
        QRandomGenerator::system()->fillRange(iv.data(), iv.size());
        char* pData = pPage->data();
        std::memcpy(pData + kPageSize - kReservedBytes, iv.data(), kIvSize);
        m_aes.encryptCbc(pData + start, size, pData + kPageSize - kReservedBytes);
        const QByteArray newMac = mac(*pPage, pageNumber);
        std::memcpy(pData + kPageSize - kMacSize, newMac.constData(), kMacSize);
        if (pageNumber == 1) {
            std::memcpy(pData, m_salt.constData(), kSaltSize);
        }
    }

  private:
    static int firstByte(quint32 pageNumber) {
        return pageNumber == 1 ? kSaltSize : 0;
    }

    static QByteArray deriveMacKey(const QByteArray& key, const QByteArray& salt) {
        QByteArray macSalt = salt;
        for (char& byte : macSalt) {
            byte ^= kMacSaltMask;
        }
        return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha512,
                key,
                macSalt,
                kMacKeyIterations,
                kKeySize);
    }

    /// Covers the encrypted content, the IV and the page number.
    QByteArray mac(const QByteArray& page, quint32 pageNumber) const {
        const int start = firstByte(pageNumber);
        QMessageAuthenticationCode code(QCryptographicHash::Sha512, m_macKey);
        code.addData(page.constData() + start, kPageSize - kMacSize - start);
        const quint32 littleEndianNumber = qToLittleEndian(pageNumber);
        code.addData(reinterpret_cast<const char*>(&littleEndianNumber),
                sizeof(littleEndianNumber));
        return code.result();
    }

    const QByteArray m_salt;
    const QByteArray m_key;
    const QByteArray m_macKey;
    const Aes256 m_aes;
};

QByteArray readPage(QFile* pFile, qint64 offset) {
    QByteArray page;
    if (pFile->seek(offset)) {
        page = pFile->read(kPageSize);
    }
    if (page.size() != kPageSize) {
        throw std::runtime_error("truncated database");
    }
    return page;
}

void writePage(QFile* pFile, const QByteArray& page, quint32 pageNumber) {
    if (!pFile->seek(qint64{kPageSize} * (pageNumber - 1)) ||
            pFile->write(page) != page.size()) {
        throw std::runtime_error(pFile->errorString().toStdString());
    }
}

void openOrThrow(QFile* pFile, QIODevice::OpenMode mode) {
    if (!pFile->open(mode)) {
        throw std::runtime_error(pFile->errorString().toStdString());
    }
}

/// The pages found in all committed transactions of a write-ahead log.
struct WriteAheadLog {
    /// Page number -> offset in the file
    QHash<quint32, qint64> pageOffsets;
    quint32 pageCount = 0;
};

/// See https://www.sqlite.org/fileformat2.html#walformat
WriteAheadLog readWriteAheadLog(QFile* pFile) {
    WriteAheadLog log;
    const QByteArray header = pFile->read(kWalHeaderSize);
    if (header.size() != kWalHeaderSize) {
        return log;
    }
    const auto word = [](const QByteArray& bytes, int index) {
        return qFromBigEndian<quint32>(bytes.constData() + 4 * index);
    };
    const quint32 magic = word(header, 0);
    if ((magic & 0xfffffffe) != 0x377f0682 || word(header, 2) != kPageSize) {
        return log;
    }
    const bool bigEndianSums = magic & 1;
    quint32 sum1 = 0;
    quint32 sum2 = 0;
    const auto addToSums = [&](const char* pData, int size) {
        for (int i = 0; i < size; i += 8) {
            const auto read = [&](int offset) {
                return bigEndianSums
                        ? qFromBigEndian<quint32>(pData + offset)
                        : qFromLittleEndian<quint32>(pData + offset);
            };
            sum1 += read(i) + sum2;
            sum2 += read(i + 4) + sum1;
        }
    };
    addToSums(header.constData(), 24);
    if (sum1 != word(header, 6) || sum2 != word(header, 7)) {
        return log;
    }

    QHash<quint32, qint64> uncommitted;
    while (true) {
        const QByteArray frame = pFile->read(kWalFrameHeaderSize);
        const qint64 pageOffset = pFile->pos();
        const QByteArray page = pFile->read(kPageSize);
        if (page.size() != kPageSize) {
            break;
        }
        // Frames with other salts are left over from before the last checkpoint
        if (word(frame, 2) != word(header, 4) || word(frame, 3) != word(header, 5)) {
            break;
        }
        addToSums(frame.constData(), 8);
        addToSums(page.constData(), kPageSize);
        if (sum1 != word(frame, 4) || sum2 != word(frame, 5)) {
            break;
        }
        uncommitted.insert(word(frame, 0), pageOffset);
        if (word(frame, 1) != 0) {
            log.pageCount = word(frame, 1);
            log.pageOffsets.insert(uncommitted);
            uncommitted.clear();
        }
    }
    return log;
}

QByteArray fileState(const QString& path) {
    const QFileInfo info(path);
    QByteArray state = QByteArray::number(info.size()) + ' ' +
            QByteArray::number(info.lastModified().toMSecsSinceEpoch());
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        state += file.read(kWalHeaderSize);
    }
    return state;
}

void decryptOnce(const QString& encryptedPath,
        const QString& plainPath,
        const QByteArray& passphrase) {
    QFile source(encryptedPath);
    openOrThrow(&source, QIODevice::ReadOnly);
    QFile target(plainPath);
    openOrThrow(&target, QIODevice::ReadWrite | QIODevice::Truncate);

    WriteAheadLog log;
    QFile walFile(encryptedPath + QStringLiteral("-wal"));
    if (walFile.exists()) {
        openOrThrow(&walFile, QIODevice::ReadOnly);
        log = readWriteAheadLog(&walFile);
    }

    // The salt in the main file remains valid when page 1 is in the log
    const Codec codec(passphrase, readPage(&source, 0).first(kSaltSize));
    const auto pageCount = log.pageCount != 0
            ? log.pageCount
            : static_cast<quint32>(source.size() / kPageSize);
    for (quint32 pageNumber = 1; pageNumber <= pageCount; ++pageNumber) {
        const auto it = log.pageOffsets.constFind(pageNumber);
        QByteArray page = it != log.pageOffsets.constEnd()
                ? readPage(&walFile, it.value())
                : readPage(&source, qint64{kPageSize} * (pageNumber - 1));
        codec.decryptPage(&page, pageNumber);
        if (pageNumber == 1) {
            // The log has been merged, so leave the WAL mode
            page[18] = 1;
            page[19] = 1;
        }
        writePage(&target, page, pageNumber);
    }
    if (!target.flush()) {
        throw std::runtime_error(target.errorString().toStdString());
    }
}

} // anonymous namespace

void decryptDatabase(const QString& encryptedPath,
        const QString& plainPath,
        const QByteArray& passphrase) {
    const auto currentState = [&]() -> QByteArray {
        return fileState(encryptedPath) + fileState(encryptedPath + QStringLiteral("-wal"));
    };
    constexpr int kMaxAttempts = 3;
    for (int attempt = 1;; ++attempt) {
        // Rekordbox may be running and write to the database at any time
        const QByteArray stateBefore = currentState();
        try {
            decryptOnce(encryptedPath, plainPath, passphrase);
            if (currentState() == stateBefore) {
                return;
            }
        } catch (const std::runtime_error&) {
            if (attempt == kMaxAttempts || currentState() == stateBefore) {
                throw;
            }
        }
        if (attempt == kMaxAttempts) {
            throw std::runtime_error("the database is being modified");
        }
    }
}

void createPlainDatabase(const QString& plainPath) {
    // There is no SQL statement to reserve bytes at the end of the pages, but
    // an empty database is a single page that can be written by hand. See
    // https://www.sqlite.org/fileformat2.html
    QByteArray page(kPageSize, 0);
    char* pData = page.data();
    std::memcpy(pData, kMagic, sizeof(kMagic));
    qToBigEndian<quint16>(kPageSize, pData + 16);
    pData[18] = 1; // rollback journal
    pData[19] = 1;
    pData[20] = kReservedBytes;
    pData[21] = 64; // fixed payload fractions
    pData[22] = 32;
    pData[23] = 32;
    qToBigEndian<quint32>(1, pData + 24); // change counter
    qToBigEndian<quint32>(1, pData + 28); // number of pages
    qToBigEndian<quint32>(1, pData + 40); // schema cookie
    qToBigEndian<quint32>(4, pData + 44); // schema format
    qToBigEndian<quint32>(1, pData + 56); // UTF-8
    qToBigEndian<quint32>(1, pData + 92); // the change counter again
    // The schema table: an empty leaf page
    pData[100] = 13;
    qToBigEndian<quint16>(kPageSize - kReservedBytes, pData + 105);

    QFile file(plainPath);
    openOrThrow(&file, QIODevice::WriteOnly | QIODevice::Truncate);
    writePage(&file, page, 1);
}

void encryptDatabase(const QString& plainPath,
        const QString& encryptedPath,
        const QByteArray& passphrase) {
    QFile source(plainPath);
    openOrThrow(&source, QIODevice::ReadOnly);
    QFile target(encryptedPath);
    openOrThrow(&target, QIODevice::WriteOnly | QIODevice::Truncate);

    std::array<quint32, kSaltSize / sizeof(quint32)> randomSalt;
    QRandomGenerator::system()->fillRange(randomSalt.data(), randomSalt.size());
    const Codec codec(passphrase,
            QByteArray(reinterpret_cast<const char*>(randomSalt.data()), kSaltSize));

    const auto pageCount = static_cast<quint32>(source.size() / kPageSize);
    for (quint32 pageNumber = 1; pageNumber <= pageCount; ++pageNumber) {
        QByteArray page = readPage(&source, qint64{kPageSize} * (pageNumber - 1));
        if (pageNumber == 1 &&
                (!page.startsWith(kMagic) || page[20] != kReservedBytes)) {
            throw std::runtime_error("the database doesn't reserve space for encryption");
        }
        codec.encryptPage(&page, pageNumber);
        writePage(&target, page, pageNumber);
    }
    if (!target.flush()) {
        throw std::runtime_error(target.errorString().toStdString());
    }
}

} // namespace sqlcipher
} // namespace mixxx
