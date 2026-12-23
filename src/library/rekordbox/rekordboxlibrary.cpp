#include "library/rekordbox/rekordboxlibrary.h"

namespace mixxx {
namespace rekordbox {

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

} // namespace rekordbox
} // namespace mixxx
