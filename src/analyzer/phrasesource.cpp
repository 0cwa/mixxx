#include "analyzer/phrasemodel.h"

#include <QCryptographicHash>
#include <QFile>

namespace mixxx {

const PhraseModel& PhraseModel::embedded() {
    static const auto model = [] {
        QFile file(QStringLiteral(":/models/phrase-v1.bin"));
        if (!file.open(QIODevice::ReadOnly)) {
            return PhraseModel({});
        }
        const auto blob = file.readAll();
        if (QCryptographicHash::hash(blob, QCryptographicHash::Sha256).toHex() !=
                QByteArrayLiteral("d58fa53f667453064d019edc25d51dbb698e7fe8d799b30ec2d5dbba52dd60d2")) {
            return PhraseModel({});
        }
        return PhraseModel({reinterpret_cast<const unsigned char*>(blob.constData()),
                static_cast<size_t>(blob.size())});
    }();
    return model;
}

}
