#include "library/rekordbox/rekordboxlibrary.h"

#include <array>

namespace mixxx {
namespace rekordbox {

namespace {

// Taken from rbxport (https://github.com/chrisle/rbxport), copyright (c) 2026
// Chris Le, licensed under the GNU General Public License, version 2 or later.
constexpr std::array<QRgb, kMaxHotCueColorIndex + 1> kHotCueColors = {
        0x000000,
        0x0000FF,
        0x001CFF,
        0x0038FF,
        0x0054FF,
        0x0070FF,
        0x008CFF,
        0x00A8FF,
        0x00C4FF,
        0x00E0FF,
        0x00FFFF,
        0x00FFE8,
        0x00FFD1,
        0x00FFBA,
        0x00FFA3,
        0x00FF8C,
        0x00FF75,
        0x00FF5E,
        0x00FF47,
        0x00FF30,
        0x00FF1A,
        0x00FF00,
        0x1AFF00,
        0x33FF00,
        0x4DFF00,
        0x66FF00,
        0x80FF00,
        0x99FF00,
        0xB3FF00,
        0xCCFF00,
        0xE6FF00,
        0xFFFF00,
        0xFFE800,
        0xFFD100,
        0xFFBA00,
        0xFFA300,
        0xFF8C00,
        0xFF7500,
        0xFF5E00,
        0xFF4700,
        0xFF3000,
        0xFF1A00,
        0xFF0000,
        0xFF0017,
        0xFF002E,
        0xFF0045,
        0xFF005C,
        0xFF0073,
        0xFF008A,
        0xFF00A1,
        0xFF00B8,
        0xFF00CF,
        0xFF00E6,
        0xFF00FF,
        0xE600FF,
        0xCC00FF,
        0xB300FF,
        0x9900FF,
        0x8000FF,
        0x6600FF,
        0x4D00FF,
        0x3300FF,
        0x1A00FF,
        0x000000,
        0xFFFFFF,
};

} // anonymous namespace

RgbColor::optional_t colorFromId(int colorId) {
    switch (colorId) {
    case 1: // Pink
        return RgbColor::optional(0xF870F8);
    case 2: // Red
        return RgbColor::optional(0xF80000);
    case 3: // Orange
        return RgbColor::optional(0xF8A030);
    case 4: // Yellow
        return RgbColor::optional(0xF8E331);
    case 5: // Green
        return RgbColor::optional(0x1EE000);
    case 6: // Aqua
        return RgbColor::optional(0x16C0F8);
    case 7: // Blue
        return RgbColor::optional(0x0150F8);
    case 8: // Purple
        return RgbColor::optional(0x9808F8);
    default:
        return RgbColor::nullopt();
    }
}

RgbColor::optional_t hotCueColorFromIndex(int index) {
    // The black entries are placeholders for "no color"
    if (index < 0 || index > kMaxHotCueColorIndex || kHotCueColors[index] == 0) {
        return RgbColor::nullopt();
    }
    return RgbColor::optional(kHotCueColors[index]);
}

} // namespace rekordbox
} // namespace mixxx
