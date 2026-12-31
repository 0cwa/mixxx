#pragma once

#include <QHash>
#include <QString>
#include <array>
#include <vector>

#include "library/rekordbox/rekordboxlibrary.h"

/// Conventions shared by the databases that are exported for players.
namespace mixxx {
namespace rekordbox {

/// Marks a track as analyzed by a recent version, so that rekordbox doesn't
/// ask to analyze it again.
constexpr quint32 kContentLink = 0x000c0700;

/// Names that are stored in a table of their own and referred to by id. The
/// ids start at 1, with 0 standing for an empty name.
class NameTable {
  public:
    void insert(const QString& name);
    quint32 id(const QString& name) const;
    const std::vector<QString>& names() const {
        return m_names;
    }

  private:
    QHash<QString, quint32> m_ids;
    std::vector<QString> m_names;
};

struct ExportNames {
    explicit ExportNames(const Library& library);

    NameTable artists;
    NameTable albums;
    NameTable genres;
    NameTable keys;
};

/// Limits a text to a length that is safe for the rows of export.pdb, which
/// can't be larger than a page.
QString truncated(const QString& text);

QString fileName(const QString& path);

/// The code for the audio format, or 0 if it isn't supported by players.
int fileType(const QString& path);

/// The id of the color that comes closest, or 0 for no color.
int colorToId(const RgbColor::optional_t& color);

/// The index of the hot cue color that comes closest, or 0 for no color.
int hotCueColorToIndex(const RgbColor::optional_t& color);

/// The color rekordbox displays for hot cues without a color of their own.
int defaultHotCueColorIndex(int hotCueIndex, bool isLoop);

/// The names of the colors with the ids 1 to 8
extern const std::array<QString, 8> kColorNames;

/// Entries of the menus on a player.
struct MenuItem {
    int id;
    int kind;
    const char* name;
};
extern const std::array<MenuItem, 27> kMenuItems;

/// The markers around the name request a translation.
QString menuItemName(const MenuItem& item);

/// Entries that can be selected for browsing or sorting.
struct MenuCategory {
    int id;
    int menuItemId;
    /// 0 for hidden entries
    int position;
};
extern const std::array<MenuCategory, 22> kMenuCategories;
extern const std::array<MenuCategory, 17> kMenuSorts;

/// Directory of the analysis files below the root of the device. Players
/// derive it from the path of the audio file.
QString analysisDirectory(const QString& audioPath);

/// Replaces characters that are not allowed on FAT file systems and limits
/// the length.
QString toFatName(const QString& name, int maxLength);

} // namespace rekordbox
} // namespace mixxx
