////////////////////////////////////////////////////////////////////////////////
///
/// \file timeText.hpp
/// ------------------
///
/// Milliseconds as text: seconds from 1000 ms up, and either unit read back.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#ifndef timeText_hpp__3D7A52E8_0C64_4B1F_9F2B_86E15A0D47C3
#define timeText_hpp__3D7A52E8_0C64_4B1F_9F2B_86E15A0D47C3
//------------------------------------------------------------------------------
#include "le/utility/lexicalCast.hpp"

#include <optional>
#include <span>
#include <string_view>

namespace LE::Parameters
{

inline constexpr char millisecondUnit[]{" ms"};
inline constexpr char secondUnit[]{" s"};

inline bool isMilliseconds(char const *const unit)
{
    return unit && (std::string_view(unit) == millisecondUnit);
}

/// \brief Rewrites \p number in seconds if \p unit is milliseconds and it is long enough.
/// \return the unit to print after it
inline char const *scaleTimeText(std::span<char> const number, char const *const unit)
{
    if (!isMilliseconds(unit))
        return unit;
    auto const milliseconds(Utility::parseNumber(number.data()));
    if (!milliseconds || (*milliseconds < 1000))
        return unit;
    // three places, so a whole millisecond survives being typed back
    Utility::lexical_cast(*milliseconds / 1000, 3, number, Utility::TrailingZeros::keep);
    return secondUnit;
}

/// \brief The milliseconds \p text means: "5.5 s", "5500 ms" and "5500" are one time.
inline std::optional<double> parseMilliseconds(char const *const text)
{
    auto const number(Utility::parseNumber(text));
    if (!number)
        return {};

    std::string_view unit(text);
    while (!unit.empty() && ((unit.back() == ' ') || (unit.back() == '.')))
        unit.remove_suffix(1);
    auto const isLetter(
        [](char const c) { return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z')); });
    auto start(unit.size());
    while (start && isLetter(unit[start - 1]))
        --start;
    unit.remove_prefix(start);

    // every spelling of seconds starts with an s, and none of milliseconds does
    bool const inSeconds(!unit.empty() && ((unit.front() == 's') || (unit.front() == 'S')));
    return inSeconds ? (*number * 1000) : *number;
}

} // namespace LE::Parameters

#endif // timeText_hpp
