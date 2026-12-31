#include "library/rekordbox/rekordboxanlzreader.h"

#include <rekordbox_anlz.h>

#include <QFile>
#include <QStringDecoder>
#include <QtDebug>
#include <algorithm>
#include <map>

#include "util/fileinfo.h"
#include "util/sandbox.h"

namespace mixxx {
namespace rekordbox {

namespace {

using anlz_t = rekordbox_anlz_t;

QString fromUtf16Be(const std::string& bytes) {
    // Kaitai uses std::string as single container for all string encodings.
    QString text = QStringDecoder(QStringDecoder::Utf16BE)
                           .decode(QByteArrayView(bytes.data(),
                                   static_cast<qsizetype>(bytes.size())));
    // Strip the trailing NUL
    return text.remove(QChar('\x0'));
}

/// Collects the cues of both files. The same cue is typically found up to
/// three times, with the extended list being the most detailed.
struct CueLists {
    // Extended hot cues replace basic ones in the same slot
    std::map<int, Cue> hotCues;
    std::vector<Cue> basicMemoryCues;
    std::vector<Cue> extendedMemoryCues;
};

template<typename Entry>
std::optional<Cue> readCue(Entry* pEntry) {
    Cue cue;
    cue.startMillis = pEntry->time();
    if (pEntry->type() == anlz_t::CUE_ENTRY_TYPE_LOOP) {
        cue.endMillis = pEntry->loop_time();
        if (*cue.endMillis <= cue.startMillis) {
            return std::nullopt;
        }
    }
    if (pEntry->hot_cue() > 0) {
        cue.hotCueIndex = static_cast<int>(pEntry->hot_cue()) - 1;
    }
    return cue;
}

/// Only basic entries tell whether a loop is active.
bool containsActiveLoop(const std::vector<Cue>& cues, const Cue& loop) {
    return std::any_of(cues.cbegin(), cues.cend(), [&](const Cue& cue) {
        return cue.isActiveLoop && cue.startMillis == loop.startMillis &&
                cue.endMillis == loop.endMillis;
    });
}

void readBasicCues(anlz_t::cue_tag_t* pTag, CueLists* pCues) {
    std::vector<Cue> memoryCues;
    for (const auto& pEntry : *pTag->cues()) {
        auto cue = readCue(pEntry.get());
        if (!cue) {
            continue;
        }
        cue->isActiveLoop = cue->endMillis &&
                pEntry->status() == anlz_t::CUE_ENTRY_STATUS_ACTIVE_LOOP;
        if (cue->hotCueIndex) {
            pCues->hotCues.emplace(*cue->hotCueIndex, *cue);
        } else {
            memoryCues.push_back(*cue);
        }
    }
    if (pCues->basicMemoryCues.empty()) {
        pCues->basicMemoryCues = std::move(memoryCues);
    }
}

void readExtendedCues(anlz_t::cue_extended_tag_t* pTag, CueLists* pCues) {
    for (const auto& pEntry : *pTag->cues()) {
        auto cue = readCue(pEntry.get());
        if (!cue) {
            continue;
        }
        if (!pEntry->_is_null_comment()) {
            cue->label = fromUtf16Be(pEntry->comment());
        }
        if (!cue->hotCueIndex) {
            cue->color = colorFromId(pEntry->color_id());
            pCues->extendedMemoryCues.push_back(*cue);
            continue;
        }
        // Short entries end before the color. Black stands for the default
        // color of the player.
        if (!pEntry->_is_null_color_blue()) {
            const RgbColor color(qRgb(pEntry->color_red(),
                    pEntry->color_green(),
                    pEntry->color_blue()));
            if (color != RgbColor(0)) {
                cue->color = color;
            }
        }
        const auto basic = pCues->hotCues.find(*cue->hotCueIndex);
        cue->isActiveLoop = basic != pCues->hotCues.end() &&
                containsActiveLoop({basic->second}, *cue);
        pCues->hotCues.insert_or_assign(*cue->hotCueIndex, *cue);
    }
}

void readBeatGrid(anlz_t::beat_grid_tag_t* pTag, Analysis* pAnalysis) {
    // Shifting the grid in rekordbox or on a player leaves the beats alone and
    // stores a signed offset in milliseconds in the lower half of this field.
    const auto offsetMillis = static_cast<int16_t>(pTag->_unnamed1() & 0xFFFF);
    pAnalysis->beatMillis.reserve(pTag->beats()->size());
    for (const auto& pBeat : *pTag->beats()) {
        pAnalysis->beatMillis.push_back(
                static_cast<double>(pBeat->time()) + offsetMillis);
    }
}

void readSections(const QByteArray& data, Analysis* pAnalysis, CueLists* pCues) {
    if (data.isEmpty()) {
        return;
    }
    kaitai::kstream stream(data.toStdString());
    anlz_t anlz(&stream);
    for (const auto& pSection : *anlz.sections()) {
        switch (pSection->fourcc()) {
        case anlz_t::SECTION_TAGS_BEAT_GRID:
            // Beatgrids appear to be only correct in the .DAT file, which is
            // read first.
            if (pAnalysis->beatMillis.empty()) {
                readBeatGrid(static_cast<anlz_t::beat_grid_tag_t*>(pSection->body()), pAnalysis);
            }
            break;
        case anlz_t::SECTION_TAGS_CUES:
            readBasicCues(static_cast<anlz_t::cue_tag_t*>(pSection->body()), pCues);
            break;
        case anlz_t::SECTION_TAGS_CUES_2:
            readExtendedCues(static_cast<anlz_t::cue_extended_tag_t*>(pSection->body()), pCues);
            break;
        default:
            break;
        }
    }
}

QByteArray readFile(const QString& path) {
    if (!QFile::exists(path)) {
        return {};
    }
    // Hold sandbox access for the ANLZ file while it is read.
    FileInfo fileInfo(path);
    const auto securityToken = Sandbox::openSecurityToken(&fileInfo, true);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Failed to open" << path << file.errorString();
        return {};
    }
    return file.readAll();
}

Analysis merge(Analysis analysis, CueLists&& cues) {
    for (auto& [index, cue] : cues.hotCues) {
        analysis.cues.push_back(std::move(cue));
    }
    for (Cue& cue : cues.extendedMemoryCues) {
        cue.isActiveLoop = containsActiveLoop(cues.basicMemoryCues, cue);
    }
    auto& memoryCues = cues.extendedMemoryCues.empty()
            ? cues.basicMemoryCues
            : cues.extendedMemoryCues;
    std::stable_sort(memoryCues.begin(),
            memoryCues.end(),
            [](const Cue& lhs, const Cue& rhs) {
                return lhs.startMillis < rhs.startMillis;
            });
    analysis.cues.insert(analysis.cues.end(), memoryCues.begin(), memoryCues.end());
    return analysis;
}

} // anonymous namespace

Analysis readAnlz(const QByteArray& datFile, const QByteArray& extFile) {
    Analysis analysis;
    CueLists cues;
    readSections(datFile, &analysis, &cues);
    readSections(extFile, &analysis, &cues);
    return merge(std::move(analysis), std::move(cues));
}

Analysis readAnlzFiles(const QString& datPath) {
    if (datPath.isEmpty()) {
        return {};
    }
    Analysis analysis;
    CueLists cues;
    for (const QString& path : {datPath, QString(datPath.chopped(3) + QStringLiteral("EXT"))}) {
        try {
            readSections(readFile(path), &analysis, &cues);
        } catch (const std::exception& e) {
            qWarning() << "Failed to read Rekordbox analysis" << path << e.what();
        }
    }
    return merge(std::move(analysis), std::move(cues));
}

} // namespace rekordbox
} // namespace mixxx
