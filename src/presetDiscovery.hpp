////////////////////////////////////////////////////////////////////////////////
///
/// \file presetDiscovery.hpp
/// -------------------------
///
///   CLAP preset discovery: the factory banks compiled into the binary and the
/// user's preset folder, indexed for a host's own browser.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#ifndef presetDiscovery_hpp__8C41F2A7_3D95_4B60_A2E8_51F7D0C934B6
#define presetDiscovery_hpp__8C41F2A7_3D95_4B60_A2E8_51F7D0C934B6
//------------------------------------------------------------------------------
#include <clap/clap.h>

#include <optional>
#include <string>
#include <string_view>

namespace LE::SW::PresetDiscovery
{

clap_preset_discovery_factory const *factory();

/// \brief The load key a factory preset is indexed under: `"<bank>/<preset>"`.
std::string factoryLoadKey(std::string_view bank, std::string_view preset);

struct FactoryPresetName
{
    std::string bank;
    std::string preset;
};

/// \brief factoryLoadKey() read back, split at the last slash since a bank may nest.
std::optional<FactoryPresetName> parseFactoryLoadKey(char const *loadKey);

} // namespace LE::SW::PresetDiscovery

#endif // presetDiscovery_hpp
