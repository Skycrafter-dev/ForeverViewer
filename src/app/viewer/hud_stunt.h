#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace foreverviewer {

// Whether the race interface shows a figure message at a race time: from
// the tick after the race announces it (as game captures show it) for
// the race's combo window then (CTrackManiaRaceInterface 0x4c3090 hides it
// at the interface clock plus [race+0x130], the combo window).
inline bool RaceHudStuntMessageVisible(std::uint64_t timeMs, std::uint32_t messageTimeMs,
                                       std::uint32_t comboWindowMs) {
    constexpr std::uint64_t ShownAfterMs = 10u;
    const std::uint64_t shownAt = static_cast<std::uint64_t>(messageTimeMs) + ShownAfterMs;
    return timeMs >= shownAt && timeMs - shownAt < comboWindowMs;
}

// The figure names of the race interface's message (indexed by EFigures).
inline constexpr std::array<const char *, 38> RaceHudStuntFigureNames{
        " ", "Basic Jump", "Flip", "Backflip", "Spin", "Aerial", "Alley Oop", "Roll", "Corkscrew",
        "Spin Off", "Rodeo", "Flip Flap", "Twister", "Free Style", "Spinning Chaos", "Flipping Mix",
        "Rolling Madness", " ", "Basic Wreck", "Flipping Wreck", "Flipping Wreck", "Spinning Wreck",
        "Spinning Wreck", "Spinning Wreck", "Rolling Wreck", "Spinning Wreck", "Spinning Wreck",
        "Flipping Wreck", "Flipping Wreck", "Rolling Wreck", "Rolling Wreck", "Spinning Wreck",
        "Flipping Wreck", "Rolling Wreck", "Time Penalty", "Respawn Penalty", "Grind", " "};

// The race interface's figure message outside Stunts (0x4c2ac0 for a
// race that does not score): none for a basic jump, a wreck, a penalty or a
// grind; otherwise "[<chain>X ][Chained ][Master |Straight ]<figure>
// [ <degrees>]" with one "!" per half turn (at most five).
inline std::optional<std::string> RaceHudStuntMessageText(
        std::uint32_t figure, std::uint32_t degree, bool straightLanding,
        bool reverseLanding, bool masterJump, std::uint32_t chain) {
    if (figure == 1u || figure >= 17u) return std::nullopt;
    std::string text = RaceHudStuntFigureNames[figure];
    if (degree > 0u) {
        text += ' ';
        text += std::to_string(degree);
        text.append(std::min<std::uint32_t>(degree / 180u, 5u), '!');
    }
    if (masterJump)
        text.insert(0, "Master ");
    else if (straightLanding || reverseLanding)
        text.insert(0, "Straight ");
    if (chain > 0u) {
        text.insert(0, "Chained ");
        if (chain > 1u) text.insert(0, std::to_string(chain) + "X ");
    }
    return text;
}

}  // namespace foreverviewer
