////////////////////////////////////////////////////////////////////////////////
///
/// \file presetDiscoveryTests.cpp
/// ------------------------------
///
///   CLAP preset discovery and preset load: what an indexer is told, and that a
/// preset the host picks from it reaches the engine.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#include "presetDiscovery.hpp"
#include "spectrumWorxCLAP.hpp"
#include "swClapEntryImpl.hpp"

#include "core/modules/moduleDSPAndGUI.hpp" // before anything that names SW::Module
#include "core/automatedModuleChain.hpp"
#include "le/spectrumworx/effects/configuration/effectNames.hpp"
#include "le/spectrumworx/factoryPresets.hpp"
#include "presets/presetHarness.hpp"
#include "testHost.hpp"

#include <clap/clap.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>
//------------------------------------------------------------------------------
namespace
{
//------------------------------------------------------------------------------

constexpr std::uint32_t blockSize{256};
constexpr double sampleRate{48000};

// spelled out: SW_CLAP_ID is private to sw-impl, and hosts key their index on these
constexpr char pluginID[]{"org.surge-synth-team.spectrumworx"};
constexpr char providerID[]{"org.surge-synth-team.spectrumworx.preset-discovery"};

struct Location
{
    std::uint32_t kind;
    std::string location;
};

struct Found
{
    std::string name;
    std::string loadKey;
    std::string description;
    std::vector<std::string> pluginIDs;
};

class TestIndexer
{
  public:
    TestIndexer(char const *const name, char const *const vendor)
    {
        indexer_.clap_version = CLAP_VERSION;
        indexer_.name = name;
        indexer_.vendor = vendor;
        indexer_.indexer_data = this;
        indexer_.declare_filetype = [](auto *const pIndexer, auto *const pFiletype) {
            self(pIndexer).filetypes.emplace_back(pFiletype->file_extension);
            return true;
        };
        indexer_.declare_location = [](auto *const pIndexer, auto *const pLocation) {
            self(pIndexer).locations.push_back(
                {pLocation->kind, pLocation->location ? pLocation->location : ""});
            return true;
        };
        indexer_.declare_soundpack = [](auto *, auto *) { return true; };
        indexer_.get_extension = [](auto *, auto *) -> void const * { return nullptr; };

        receiver_.receiver_data = this;
        receiver_.on_error = [](auto *const pReceiver, auto, auto *) { ++self(pReceiver).errors; };
        receiver_.begin_preset = [](auto *const pReceiver, auto *const name, auto *const key) {
            self(pReceiver).presets.push_back({name ? name : "", key ? key : "", {}, {}});
            return true;
        };
        receiver_.add_plugin_id = [](auto *const pReceiver, auto *const pID) {
            self(pReceiver).presets.back().pluginIDs.emplace_back(pID->id);
        };
        receiver_.set_soundpack_id = [](auto *, auto *) {};
        receiver_.set_flags = [](auto *, auto) {};
        receiver_.add_creator = [](auto *, auto *) {};
        receiver_.set_description = [](auto *const pReceiver, auto *const description) {
            self(pReceiver).presets.back().description = description;
        };
        receiver_.set_timestamps = [](auto *, auto, auto) {};
        receiver_.add_feature = [](auto *, auto *) {};
        receiver_.add_extra_info = [](auto *, auto *, auto *) {};
    }

    TestIndexer(TestIndexer const &) = delete; // holds a pointer to itself
    TestIndexer &operator=(TestIndexer const &) = delete;

    clap_preset_discovery_indexer const *indexer() const { return &indexer_; }
    clap_preset_discovery_metadata_receiver const *receiver() const { return &receiver_; }

    std::vector<std::string> filetypes;
    std::vector<Location> locations;
    std::vector<Found> presets;
    unsigned int errors{0};

  private:
    static TestIndexer &self(clap_preset_discovery_indexer const *const p)
    {
        return *static_cast<TestIndexer *>(p->indexer_data);
    }
    static TestIndexer &self(clap_preset_discovery_metadata_receiver const *const p)
    {
        return *static_cast<TestIndexer *>(p->receiver_data);
    }

    clap_preset_discovery_indexer indexer_{};
    clap_preset_discovery_metadata_receiver receiver_{};
}; // class TestIndexer

clap_preset_discovery_factory const &discoveryFactory()
{
    auto const *const pFactory(static_cast<clap_preset_discovery_factory const *>(
        LE::SW::ClapFirst::getFactory(CLAP_PRESET_DISCOVERY_FACTORY_ID)));
    REQUIRE(pFactory != nullptr);
    return *pFactory;
}

/// a provider, destroyed with the scope
class ScopedProvider
{
  public:
    explicit ScopedProvider(TestIndexer const &indexer)
        : pProvider_(discoveryFactory().create(&discoveryFactory(), indexer.indexer(), providerID))
    {
        REQUIRE(pProvider_ != nullptr);
    }
    ~ScopedProvider() { pProvider_->destroy(pProvider_); }

    ScopedProvider(ScopedProvider const &) = delete; // makes non-copyable
    ScopedProvider &operator=(ScopedProvider const &) = delete;

    clap_preset_discovery_provider const *operator->() const { return pProvider_; }
    clap_preset_discovery_provider const *get() const { return pProvider_; }

  private:
    clap_preset_discovery_provider const *const pProvider_;
}; // class ScopedProvider

std::size_t factoryPresetCount()
{
    std::size_t count{0};
    for (auto const &bank : LE::SW::FactoryPresets::banks())
        count += LE::SW::FactoryPresets::presets(bank).size();
    return count;
}

clap_plugin_preset_load const &presetLoad(clap_plugin const &plugin)
{
    auto const *const pLoad(static_cast<clap_plugin_preset_load const *>(
        plugin.get_extension(&plugin, CLAP_EXT_PRESET_LOAD)));
    REQUIRE(pLoad != nullptr);
    return *pLoad;
}

LE::SW::SpectrumWorxCLAP &implementationOf(clap_plugin const &plugin)
{
    return static_cast<LE::SW::SpectrumWorxCLAP &>(SWTest::editorHostOf(plugin));
}

std::vector<std::string> effectsIn(LE::SW::Program const &program)
{
    std::vector<std::string> effects;
    program.moduleChain().forEach<LE::SW::Engine::ModuleParameters>(
        [&](LE::SW::Engine::ModuleParameters const &module) {
            effects.emplace_back(LE::SW::Effects::effectStreamingName(module.effectTypeIndex()));
        });
    return effects;
}

//------------------------------------------------------------------------------
} // anonymous namespace
//------------------------------------------------------------------------------

TEST_CASE("The preset discovery factory is offered under both ids", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;

    auto const *const current(LE::SW::ClapFirst::getFactory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
    auto const *const compat(
        LE::SW::ClapFirst::getFactory(CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT));
    REQUIRE(current != nullptr);
    CHECK(current == compat);

    auto const &factory(discoveryFactory());
    REQUIRE(factory.count(&factory) == 1);
    auto const *const pDescriptor(factory.get_descriptor(&factory, 0));
    REQUIRE(pDescriptor != nullptr);
    CHECK(std::strcmp(pDescriptor->id, providerID) == 0);
    CHECK(factory.get_descriptor(&factory, 1) == nullptr);

    TestIndexer const indexer("Test Host", "Test Vendor");
    CHECK(factory.create(&factory, indexer.indexer(), "no.such.provider") == nullptr);
}

TEST_CASE("Preset discovery declares the factory banks and the user folder",
          "[clap][presets][discovery]")
{
    SWTest::Entry const entry;

    TestIndexer indexer("Test Host", "Test Vendor");
    ScopedProvider const provider(indexer);
    REQUIRE(provider->init(provider.get()));

    REQUIRE(indexer.filetypes.size() == 1);
    CHECK(indexer.filetypes[0] == std::string(LE::SW::FactoryPresets::extension));

    REQUIRE(indexer.locations.size() == 2);
    CHECK(indexer.locations[0].kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN);
    CHECK(indexer.locations[1].kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE);
    CHECK_FALSE(indexer.locations[1].location.empty());
}

TEST_CASE("Every factory preset is indexed under a key that loads it", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;

    TestIndexer indexer("Test Host", "Test Vendor");
    ScopedProvider const provider(indexer);
    REQUIRE(provider->init(provider.get()));
    REQUIRE(provider->get_metadata(provider.get(), CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr,
                                   indexer.receiver()));

    REQUIRE(indexer.presets.size() == factoryPresetCount());
    REQUIRE_FALSE(indexer.presets.empty());

    std::set<std::string> keys;
    for (auto const &preset : indexer.presets)
    {
        INFO("preset '" << preset.name << "' key '" << preset.loadKey << "'");
        CHECK(keys.insert(preset.loadKey).second);
        CHECK_FALSE(preset.description.empty());
        REQUIRE(preset.pluginIDs.size() == 1);
        CHECK(preset.pluginIDs[0] == pluginID);

        auto const parsed(LE::SW::PresetDiscovery::parseFactoryLoadKey(preset.loadKey.c_str()));
        REQUIRE(parsed);
        CHECK(static_cast<bool>(LE::SW::FactoryPresets::load(parsed->bank, parsed->preset)));
    }
}

TEST_CASE("A nested bank's load key splits at the last slash", "[clap][presets][discovery]")
{
    auto const key(LE::SW::PresetDiscovery::factoryLoadKey("Outer/Inner", "Name"));
    auto const parsed(LE::SW::PresetDiscovery::parseFactoryLoadKey(key.c_str()));
    REQUIRE(parsed);
    CHECK(parsed->bank == "Outer/Inner");
    CHECK(parsed->preset == "Name");

    CHECK_FALSE(LE::SW::PresetDiscovery::parseFactoryLoadKey(nullptr));
    CHECK_FALSE(LE::SW::PresetDiscovery::parseFactoryLoadKey(""));
    CHECK_FALSE(LE::SW::PresetDiscovery::parseFactoryLoadKey("NoSlash"));
    CHECK_FALSE(LE::SW::PresetDiscovery::parseFactoryLoadKey("/Name"));
    CHECK_FALSE(LE::SW::PresetDiscovery::parseFactoryLoadKey("Bank/"));
}

TEST_CASE("A user preset file is indexed by its name", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;

    TestIndexer indexer("Test Host", "Test Vendor");
    ScopedProvider const provider(indexer);
    REQUIRE(provider->init(provider.get()));

    auto const file(std::filesystem::path(SW_PRESET_FIXTURE_DIR) / "Voices" / "Robokid.swp");
    REQUIRE(std::filesystem::is_regular_file(file));
    REQUIRE(provider->get_metadata(provider.get(), CLAP_PRESET_DISCOVERY_LOCATION_FILE,
                                   file.u8string().c_str(), indexer.receiver()));
    REQUIRE(indexer.presets.size() == 1);
    CHECK(indexer.presets[0].name == "Robokid");
    CHECK(indexer.presets[0].loadKey.empty());
    REQUIRE(indexer.presets[0].pluginIDs.size() == 1);

    auto const missing(std::filesystem::path(SW_PRESET_FIXTURE_DIR) / "No Such Preset.swp");
    CHECK_FALSE(provider->get_metadata(provider.get(), CLAP_PRESET_DISCOVERY_LOCATION_FILE,
                                       missing.u8string().c_str(), indexer.receiver()));
    CHECK(indexer.errors == 1);
    CHECK(indexer.presets.size() == 1);
}

TEST_CASE("Preset discovery survives repeated create and destroy", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;

    for (int cycle(0); cycle < 3; ++cycle)
    {
        INFO("cycle " << cycle);
        TestIndexer indexer("Test Host", "Test Vendor");
        ScopedProvider const provider(indexer);
        REQUIRE(provider->init(provider.get()));
        REQUIRE(provider->get_metadata(provider.get(), CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
                                       nullptr, indexer.receiver()));
        CHECK(indexer.presets.size() == factoryPresetCount());
    }
}

TEST_CASE("Preset discovery refuses the hosts whose indexers crash", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;

    struct Case
    {
        char const *name;
        char const *vendor;
        bool initialises;
    };
    auto const c(GENERATE(Case{"Test Host", "Test Vendor", true}, Case{"Test Host", nullptr, true},
                          Case{nullptr, nullptr, true}, Case{"Test Host", "PreSonus", false},
                          Case{"Test Host", "FENDER Musical Instruments", false},
                          Case{"Studio One by presonus", nullptr, false},
                          Case{"Fender Studio", "Test Vendor", false}));

    INFO("name '" << (c.name ? c.name : "(null)") << "' vendor '"
                  << (c.vendor ? c.vendor : "(null)") << "'");
    TestIndexer indexer(c.name, c.vendor);
    ScopedProvider const provider(indexer);
    CHECK(provider->init(provider.get()) == c.initialises);
    if (!c.initialises)
        CHECK(indexer.locations.empty());
}

////////////////////////////////////////////////////////////////////////////////
// clap_plugin_preset_load
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("A factory preset the host picks reaches the engine", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;
    SWTest::ScopedProblemCounter const quiet;
    SWTest::ActivePlugin plugin(sampleRate, blockSize);

    auto const banks(LE::SW::FactoryPresets::banks());
    REQUIRE_FALSE(banks.empty());
    auto const bank(banks.front());
    auto const presets(LE::SW::FactoryPresets::presets(bank));
    REQUIRE_FALSE(presets.empty());
    auto const key(LE::SW::PresetDiscovery::factoryLoadKey(bank, presets.front()));

    auto &implementation(implementationOf(*plugin));
    auto &host(SWTest::editorHostOf(*plugin));
    REQUIRE(effectsIn(implementation.program()).empty());
    REQUIRE_FALSE(host.canUndo());

    REQUIRE(presetLoad(*plugin).from_location(&*plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
                                              nullptr, key.c_str()));

    auto const expected(effectsIn(host.programMain()));
    REQUIRE_FALSE(expected.empty());

    // the engine's copy hears it only once the audio side drains the queue
    plugin.flush();
    CHECK(effectsIn(implementation.program()) == expected);

    auto const &loaded(host.loadedPreset());
    CHECK(loaded.name == juce::String(presets.front()));
    CHECK(loaded.location == LE::SW::GUI::PanelState::PresetLocation::factory);
    CHECK(loaded.bank == juce::String(bank));
    CHECK(loaded.file.empty());
    CHECK_FALSE(loaded.modified.load());

    CHECK(host.canUndo());
    CHECK(std::string(host.undoName()) == "Load preset");
}

TEST_CASE("A user preset file the host picks reaches the engine", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;
    SWTest::ScopedProblemCounter const quiet;
    SWTest::ActivePlugin plugin(sampleRate, blockSize);

    auto const file(std::filesystem::path(SW_PRESET_FIXTURE_DIR) / "Voices" / "Robokid.swp");
    REQUIRE(std::filesystem::is_regular_file(file));

    auto &implementation(implementationOf(*plugin));
    auto &host(SWTest::editorHostOf(*plugin));
    REQUIRE(presetLoad(*plugin).from_location(&*plugin, CLAP_PRESET_DISCOVERY_LOCATION_FILE,
                                              file.u8string().c_str(), nullptr));

    auto const expected(effectsIn(host.programMain()));
    REQUIRE_FALSE(expected.empty());
    plugin.flush();
    CHECK(effectsIn(implementation.program()) == expected);

    auto const &loaded(host.loadedPreset());
    CHECK(loaded.name == "Robokid");
    CHECK(loaded.location == LE::SW::GUI::PanelState::PresetLocation::user);
    CHECK(loaded.file == file);
}

TEST_CASE("A preset load the plugin cannot satisfy changes nothing", "[clap][presets][discovery]")
{
    SWTest::Entry const entry;
    SWTest::ScopedProblemCounter const quiet;
    SWTest::ActivePlugin plugin(sampleRate, blockSize);
    auto const &load(presetLoad(*plugin));

    CHECK_FALSE(load.from_location(&*plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr,
                                   "No Such Bank/No Such Preset"));
    CHECK_FALSE(
        load.from_location(&*plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, nullptr));
    CHECK_FALSE(load.from_location(
        &*plugin, CLAP_PRESET_DISCOVERY_LOCATION_FILE,
        (std::filesystem::path(SW_PRESET_FIXTURE_DIR) / "nope.swp").u8string().c_str(), nullptr));
    CHECK_FALSE(
        load.from_location(&*plugin, CLAP_PRESET_DISCOVERY_LOCATION_FILE, nullptr, nullptr));

    auto &host(SWTest::editorHostOf(*plugin));
    CHECK(effectsIn(host.programMain()).empty());
    CHECK(host.loadedPreset().name.isEmpty());
    CHECK_FALSE(host.canUndo());
}
