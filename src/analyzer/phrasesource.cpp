#include <QCryptographicHash>
#include <QFile>

#include "analyzer/phrasemodel.h"

namespace mixxx {

const PhraseModel& PhraseModel::embedded() {
    static const auto model = [] {
        QFile file(QStringLiteral(":/models/phrase-v1.bin"));
        if (!file.open(QIODevice::ReadOnly)) {
            return PhraseModel({});
        }
        const auto blob = file.readAll();
        if (QCryptographicHash::hash(blob, QCryptographicHash::Sha256)
                        .toHex() !=
                QByteArrayLiteral("74ca6eed864cc5edf7eedaa313f35ffa4a3199aa7900"
                                  "5bb0babd332b70b8db9c")) {
            return PhraseModel({});
        }
        return PhraseModel({reinterpret_cast<const unsigned char*>(blob.constData()),
                static_cast<size_t>(blob.size())});
    }();
    return model;
}

} // namespace mixxx
