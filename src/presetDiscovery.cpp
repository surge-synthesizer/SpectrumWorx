////////////////////////////////////////////////////////////////////////////////
///
/// presetDiscovery.cpp
/// -------------------
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#include "presetDiscovery.hpp"

#include "gui/gui.hpp" // presetsFolder
#include "io/jucePath.hpp"
#include "le/spectrumworx/factoryPresets.hpp"
#include "le/spectrumworx/presetStorage.hpp"
#include "le/spectrumworx/presets.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

namespace LE::SW::PresetDiscovery
{
namespace
{
//------------------------------------------------------------------------------

constexpr char providerID[]{SW_CLAP_ID ".preset-discovery"};

constexpr clap_universal_plugin_id pluginID{"clap", SW_CLAP_ID};

struct Provider
{
    clap_preset_discovery_provider provider{};
    clap_preset_discovery_indexer const *indexer{nullptr};
    std::string userFolder;
};

Provider &self(clap_preset_discovery_provider const *const provider)
{
    return *static_cast<Provider *>(provider->provider_data);
}

bool mentionsBlockedVendor(char const *const text)
{
    if (!text)
        return false;
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](unsigned char const c) {
        return static_cast<char>(std::tolower(c));
    });
    return (lower.find("fender") != std::string::npos) ||
           (lower.find("presonus") != std::string::npos);
}

bool init(clap_preset_discovery_provider const *const provider)
{
    auto &p(self(provider));

    // some fender and presonus indexers crash with a provider like this one
    if (mentionsBlockedVendor(p.indexer->vendor) || mentionsBlockedVendor(p.indexer->name))
        return false;

    std::string const extension(FactoryPresets::extension);
    clap_preset_discovery_filetype const filetype{"SpectrumWorx Preset", "", extension.c_str()};
    p.indexer->declare_filetype(p.indexer, &filetype);

    clap_preset_discovery_location const factory{CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT,
                                                 "SpectrumWorx Factory Presets",
                                                 CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    p.indexer->declare_location(p.indexer, &factory);

    // the factory banks are in the binary, so only the user's folder is a file location
    p.userFolder = LE::IO::pathToUTF8(GUI::presetsFolder());
    clap_preset_discovery_location const user{
        CLAP_PRESET_DISCOVERY_IS_USER_CONTENT, "SpectrumWorx User Presets",
        CLAP_PRESET_DISCOVERY_LOCATION_FILE, p.userFolder.c_str()};
    p.indexer->declare_location(p.indexer, &user);
    return true;
}

void destroy(clap_preset_discovery_provider const *const provider) { delete &self(provider); }

/// \note The comment and byline are read from the preset itself, so a parse per preset.
void describe(clap_preset_discovery_metadata_receiver const *const receiver, char *const data,
              std::string const &fallbackDescription)
{
    receiver->add_plugin_id(receiver, &pluginID);

    Preset preset;
    bool const parsed(data && preset.loadFrom(data));

    std::string const comment(parsed ? preset.getComment() : std::string_view{});
    receiver->set_description(receiver,
                              comment.empty() ? fallbackDescription.c_str() : comment.c_str());

    std::string const author(parsed ? preset.author() : std::string_view{});
    if (!author.empty())
        receiver->add_creator(receiver, author.c_str());
}

bool factoryMetadata(clap_preset_discovery_metadata_receiver const *const receiver)
{
    for (auto const &bank : FactoryPresets::banks())
    {
        auto const fallback("A SpectrumWorx '" + bank + "' factory preset");
        for (auto const &preset : FactoryPresets::presets(bank))
        {
            auto const name(bank + '/' + preset);
            auto const key(factoryLoadKey(bank, preset));
            if (!receiver->begin_preset(receiver, name.c_str(), key.c_str()))
                return false;
            receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
            describe(receiver, FactoryPresets::load(bank, preset).get(), fallback);
        }
    }
    return true;
}

bool fileMetadata(char const *const location,
                  clap_preset_discovery_metadata_receiver const *const receiver)
{
    if (!location)
        return false;

    auto const file(LE::IO::utf8ToPath(location));
    auto const data(readPresetFile(file));
    if (!data)
    {
        receiver->on_error(receiver, 0, "Could not read the preset file");
        return false;
    }

    auto const name(LE::IO::pathToUTF8(file.stem()));
    // a file holds one preset, so no load key
    if (!receiver->begin_preset(receiver, name.c_str(), nullptr))
        return false;
    describe(receiver, data.get(), "A SpectrumWorx user preset");
    return true;
}

bool getMetadata(clap_preset_discovery_provider const *, std::uint32_t const locationKind,
                 char const *const location,
                 clap_preset_discovery_metadata_receiver const *const receiver)
{
    try
    {
        if (locationKind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
            return factoryMetadata(receiver);
        if (locationKind == CLAP_PRESET_DISCOVERY_LOCATION_FILE)
            return fileMetadata(location, receiver);
        return false;
    }
    catch (...)
    {
        // behind a C entry point
        return false;
    }
}

void const *getExtension(clap_preset_discovery_provider const *, char const *) { return nullptr; }

constexpr clap_preset_discovery_provider_descriptor descriptor{
    CLAP_VERSION_INIT, providerID, "SpectrumWorx Preset Discovery", SW_VENDOR};

std::uint32_t count(clap_preset_discovery_factory const *) { return 1; }

clap_preset_discovery_provider_descriptor const *
getDescriptor(clap_preset_discovery_factory const *, std::uint32_t const index)
{
    return index == 0 ? &descriptor : nullptr;
}

clap_preset_discovery_provider const *create(clap_preset_discovery_factory const *,
                                             clap_preset_discovery_indexer const *const indexer,
                                             char const *const id)
{
    if (!indexer || !id || (std::strcmp(id, providerID) != 0))
        return nullptr;

    // one per create: the host owns it until destroy
    auto *const p(new Provider{});
    p->indexer = indexer;
    p->provider = {&descriptor, p, init, destroy, getMetadata, getExtension};
    return &p->provider;
}

constexpr clap_preset_discovery_factory discoveryFactory{count, getDescriptor, create};

//------------------------------------------------------------------------------
} // anonymous namespace
//------------------------------------------------------------------------------

clap_preset_discovery_factory const *factory() { return &discoveryFactory; }

std::string factoryLoadKey(std::string_view const bank, std::string_view const preset)
{
    return std::string(bank) + '/' + std::string(preset);
}

std::optional<FactoryPresetName> parseFactoryLoadKey(char const *const loadKey)
{
    if (!loadKey)
        return std::nullopt;
    std::string_view const key(loadKey);
    auto const slash(key.rfind('/'));
    if ((slash == std::string_view::npos) || (slash == 0) || (slash + 1 == key.size()))
        return std::nullopt;
    return FactoryPresetName{std::string(key.substr(0, slash)), std::string(key.substr(slash + 1))};
}

} // namespace LE::SW::PresetDiscovery
