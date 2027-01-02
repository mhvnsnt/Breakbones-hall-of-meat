// The texts that are ours and not the game's: what the game never says on a Vita, in its ten languages. A line of
// this kind is written here and nowhere else. The menus that the real ones replace stay French or English.
// Also the letters of the HUD that is drawn without the fonts of the game.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "core/me_language.h"

namespace amr {

enum class MeText : uint8_t {
    Loading, Saving, SaveFailed,
    WallrunHint,  // %1 the jump, %2 the turn
    Cross, Circle, Square, Triangle, Up, Left, Right, LeftStick, RightStick,
    NoVoices, NoChapter, OtherChapter, MainMenu,
    ArrowUp, ArrowLeft, ArrowRight,  // in a sentence, where "right" alone does not say that it is a button
    NewGame, Continue, ChapterFailed, VitaSettings, Graphics, Language, Updates, On, Off, Back, Unlocked, TitleOnly, ReadFailed,
    Retry, PlayOffline, Recovered, NoProgress, NoSettings, NoSaving, ResetFiles,
    Count
};
const char* me_text(MeText text, MeHudLanguage language);
// The codes of the languages in which a native reader has to look at this text, such as "POL HUN".
const char* me_text_to_read(MeText text);

// UTF-8 to the capitals that me_glyph has.
std::u32string me_letters(const std::string& utf8);
// Five columns, the left one is 16. Two rows above the capitals, one below. A question mark for the unknown.
using MeGlyph = std::array<uint8_t, 10>;
MeGlyph me_glyph(char32_t letter);
bool me_has_glyph(char32_t letter);

// The word of the loading picture for the small face of the renderer: ASCII, and 1.. for these letters.
struct MeBannerLetter {
    char32_t letter;
    uint8_t rows[7];
};
constexpr MeBannerLetter kMeBannerLetters[] = {
    {0x00c1, {2, 4, 14, 17, 31, 17, 17}}, {0x00c9, {2, 4, 31, 16, 30, 16, 31}}, {0x00cd, {2, 4, 14, 4, 4, 4, 14}},
    {0x00d6, {10, 0, 14, 17, 17, 17, 14}}, {0x010c, {10, 4, 14, 17, 16, 17, 14}}, {0x0413, {31, 16, 16, 16, 16, 16, 16}},
    {0x0417, {14, 17, 1, 6, 1, 17, 14}}, {0x0423, {17, 17, 17, 15, 1, 1, 14}},
};
const char* me_loading_banner(MeHudLanguage language);

}  // namespace amr
