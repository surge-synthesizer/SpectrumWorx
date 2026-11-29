////////////////////////////////////////////////////////////////////////////////
///
/// \file spectrumWorxCLAP.hpp
/// -------------------------
///
/// The CLAP plugin: the audio ports, the state, the editor's host side, and a
/// 286 entry parameter list whose names, ranges and module paths change under
/// the host when a slot's effect is swapped.
///
/// See doc/tech/parameter_system.md for what is being modelled.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#ifndef spectrumWorxCLAP_hpp__1F3B9A44_6C52_4D08_9E17_2AB5C7E0D391
#define spectrumWorxCLAP_hpp__1F3B9A44_6C52_4D08_9E17_2AB5C7E0D391
//------------------------------------------------------------------------------
#include "core/automatedModuleChain.hpp"
#include "core/host_interop/host2PluginImpl.hpp"
#include "core/host_interop/plugin2HostImpl.hpp"
#include "core/modules/moduleDSPAndGUI.hpp"
#include "core/spectrumWorxCore.hpp"
#include "core/threading/messages.hpp"
#include "core/threading/midiMonitor.hpp"
#include "core/threading/valueMailbox.hpp"
#include "external_audio/sample.hpp"
#include "undoHistory.hpp"
#include "gui/editor/editorHost.hpp"
#include "le/spectrumworx/sideChainSource.hpp"

#include "le/plugins/clap/tag.hpp"

#include <clap/helpers/plugin.hh>
#include <sst/clap_juce_shim/clap_juce_shim.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace LE::SW
{

namespace GUI
{
class ModuleUI;
class SpectrumWorxEditor;
} // namespace GUI

struct DawExtraState;

clap_plugin_descriptor const *descriptor();
clap_plugin const *createPlugin(clap_host const *);

static constexpr auto misbehaviourLevel = clap::helpers::MisbehaviourHandler::Ignore;
// not Maximal: it answers every get_value by walking the whole parameter list
static constexpr auto checkingLevel = clap::helpers::CheckingLevel::Minimal;

using PluginHelper = clap::helpers::Plugin<misbehaviourLevel, checkingLevel>;

/// \note SpectrumWorxCore's constructor is protected and Engine::Processor
/// downcasts to it, so the engine cannot exist except as a base of something,
/// and this class is that something.
///
/// \note The two interop bases are what make the parameter model real: the
/// passive one reads a parameter's value, properties and display string out of
/// the current Program, and the active one writes one back, including the module
/// chain's "which effect is in this slot" selector.
class SpectrumWorxCLAP final
    : public PluginHelper,
      public sst::clap_juce_shim::EditorProvider,
      public SpectrumWorxCore,
      public Plugin2HostPassiveInteropImpl<SpectrumWorxCLAP, Plugins::Protocol::CLAP>,
      public Plugin2HostActiveInteropImpl<SpectrumWorxCLAP, Plugins::Protocol::CLAP>,
      public Host2PluginInteropImpl<SpectrumWorxCLAP, Plugins::Protocol::CLAP>,
      public GUI::EditorHost
{
  public:
    using Protocol = Plugins::Protocol::CLAP;
    using PassiveInterop = Plugin2HostPassiveInteropImpl<SpectrumWorxCLAP, Protocol>;
    /// \note What makes this a Plugin2HostInteropControler, which is what the
    /// editor talks to when the user moves something.
    using Notifications = Plugin2HostActiveInteropImpl<SpectrumWorxCLAP, Protocol>;
    using ActiveInterop = Host2PluginInteropImpl<SpectrumWorxCLAP, Protocol>;

    /// \note Both bases and SpectrumWorxCore declare these; say which.
    using ActiveInterop::setParameter;
    using PassiveInterop::getParameter;
    using PassiveInterop::getParameterDisplay;

    friend class Host2PluginInteropImpl<SpectrumWorxCLAP, Protocol>;

    // what the interop templates ask of an Impl

    /// \note ParameterID rather than ParameterIndex, because
    /// SW::ParameterID::binaryValue *is* a clap_id.
    using ParameterSelector = Plugins::ParameterID;

    /// \note The engine's module class, not Engine::ModuleParameters -- the
    /// interop downcasts to this to read a module's parameters, and this is the
    /// one that carries the UI.
    using Module = SW::Module;

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \class UIEdits
    ///
    /// \brief What the editor did, on its way to the host.
    ///
    /// \note A host only accepts parameter changes through the output event
    /// list it hands to process() or flush(), and the editor runs on neither of
    /// those threads, so the edits queue here and drain there. Single producer
    /// (the UI), single consumer (audio), and a full queue drops rather than
    /// blocks -- a priority inversion on the audio thread is the worse trade.
    ///
    ////////////////////////////////////////////////////////////////////////////

    struct UIEdit
    {
        enum class Kind : std::uint8_t
        {
            Value,
            GestureBegin,
            GestureEnd
        };

        clap_id id;
        double value;
        Kind kind;
    }; // struct UIEdit

    using UIEdits = Threading::SPSCQueue<UIEdit, 1024>;

    /// \note The questions the parameter path reaches.
    class HostProxy
    {
      public:
        explicit HostProxy(SpectrumWorxCLAP const &plugin) : plugin_(plugin) {}

        /// \note Flatly no for CLAP: a host learns that setting one parameter
        /// moved another from the CLAP_EVENT_PARAM_VALUE the plugin queues.
        static bool wantsManualDependentParameterNotifications() { return false; }

        /// One parameter moving another -- an LFO bound dragging its partner --
        /// and every parameter the editor itself moves.
        void automatedParameterChanged(ParameterSelector, Plugins::AutomatedParameterValue) const;

        /// A knob drag, which a host records as one undoable automation gesture.
        void automatedParameterBeginEdit(ParameterSelector) const;
        void automatedParameterEndEdit(ParameterSelector) const;

        /// \note The engine's other notion of a gesture: a named block of edits
        /// ("Add module"). CLAP has no call for it, its gestures being per
        /// parameter, so nothing of this reaches the host -- it is what the
        /// plugin's own undo history is cut into steps by. \see issue #101.
        void gestureBegin(char const *description) const;
        void gestureEnd() const;

        /// \note True, meaning "do not push me every parameter of a module that
        /// just changed". The list is fixed (see rebuildParameterIDs), and the
        /// CLAP_PARAM_RESCAN_INFO | TEXT | VALUES sent for a slot's effect
        /// change makes the host re-read the names and values that did move.
        static bool parameterListChanged() { return true; }

        void presetChangeBegin() const;
        void presetChangeEnd() const;

        bool reportNewLatencyInSamples(unsigned int) const;

      private:
        SpectrumWorxCLAP const &plugin_;
    }; // class HostProxy

    HostProxy host() const { return HostProxy{*this}; }

    /// The editor, while one is open, else nullptr.
    GUI::SpectrumWorxEditor *gui() const { return pEditor_; }

    // the strip follows the chain through ToUI::ChainChanged, so filling a slot
    // is the DSP half alone -- building a JUCE component on the audio thread,
    // which is where a host parameter event arrives, is what that avoids

    /// \brief Tells the host its session needs saving again, and nothing else.
    ///
    /// \note The VST program model prefixed a modified program's name with '*'.
    /// CLAP has a host call for it instead, and it is the host's business
    /// whether that means anything.
    void markSessionAsUnsaved() const;

    /// \brief The same, and: somebody has **edited** the preset that is loaded.
    ///
    /// \note Two questions, and they came apart the moment the Save buttons
    /// started reading the second: a preset *arriving* changes the session
    /// without anybody having edited anything. \see LoadedPreset::modified
    void markCurrentProgramAsModified() const;

    /// \brief The edited flag on its own, for a change the host already knows it
    /// has to save.
    ///
    /// \note ext/state.h: "If a parameter value changes, then it is implicit
    /// that the state is dirty". \see issue #219.
    void markCurrentProgramAsEdited() const;

    /// \brief Asks the host for the callback that drains the echo ring.
    ///
    /// \note Coalesced: the drain takes the whole ring, so one outstanding
    /// request covers however many events a block carried.
    void requestEchoDrain();

  public:
    explicit SpectrumWorxCLAP(clap_host const *);
    ~SpectrumWorxCLAP() override;

    /// \brief The plugin's own extensions, which is one: the order an AUv2 host
    /// lays the parameters out in.
    ///
    /// \note clap-wrapper's rather than CLAP's, and only its AUv2 side asks.
    /// \see CLAP_PLUGIN_AUV2_PARAM_ORDERING
    void const *extension(char const *id) noexcept override;

    /// \brief `order[auv2Position] = clapIndex`, by release and then by id.
    bool auv2ParameterOrder(std::size_t *order, std::size_t parameterCount) const noexcept;

    /// Called by the editor, on the UI thread, to drive a slot swap by hand.
    void cycleModuleFromUI(std::uint8_t moduleIndex);
    /// Fires a bare rescan with no state change.
    void requestRescanFromUI();

    /// Which effect is in \p slot, or noModule.
    std::int8_t effectIn(std::uint8_t slot) const;
    /// \note Fixed for the plugin's lifetime -- see rebuildParameterIDs().
    std::uint16_t parameterCount() const
    {
        return static_cast<std::uint16_t>(parameterIDs_.size());
    }

    /// \brief How many messages a full ring has thrown away. \see droppedMessages_
    ///
    /// \note Public because a case that fills a ring has nothing else to assert
    /// on.
    unsigned int droppedMessages() const
    {
        return droppedMessages_.load(std::memory_order_relaxed);
    }

    /// \brief The rate the loaded sample was decoded *for*, or 0 when there is no
    /// sample.
    ///
    /// \note The main thread's record, and what `activate()` compares the host's
    /// rate against to decide whether the sample has to be decoded again. Zero
    /// *with* a file loaded is not "no sample": it means the file was read at its
    /// own rate because there was no engine rate yet, which is the ordinary
    /// session-restore order.
    ///
    /// \note Public for the same reason `droppedMessages()` is: a rate the plugin
    /// merely intended to decode at is not observable anywhere else.
    unsigned int decodedSampleRate() const { return decodedSampleRate_; }

  protected: // GUI::EditorHost
    /// \note All four are trivial: the engine and the notification layer are both
    /// bases of this class. The interface exists because sw-impl links sw-gui, so
    /// the editor cannot name this type.
    SpectrumWorxCore &core() override { return *this; }
    Plugin2HostInteropControler &automation() override { return *this; }

    /// \note `SpectrumWorxCore::program()` is the engine's and is not virtual, so
    /// this deliberately does not overload it -- the two are different objects
    /// with different owners and a name that says which.
    Program &programMain() override { return programMain_; }

    void editParameter(ParameterID, float value) const override;
    bool editSlot(std::uint8_t slot, std::int8_t effectIndex) override;

    bool canUndo() const override { return undoHistory_.canUndo(); }
    bool canRedo() const override { return undoHistory_.canRedo(); }
    char const *undoName() const override { return undoHistory_.undoName(); }
    char const *redoName() const override { return undoHistory_.redoName(); }
    void undo() override;
    void redo() override;
    void editModuleMove(std::uint8_t from, std::uint8_t to) override;

    /// \note The one thing on this interface that only a plugin can answer:
    /// `clap_host_context_menu` needs the `clap_host *`, and the editor has
    /// none. \see sst::clap_juce_shim::populateMenuForClapParam().
    void addHostParameterEntries(ParameterID, juce::PopupMenu &) const override;

    void editorOpened(GUI::SpectrumWorxEditor &) override;
    void editorClosed(GUI::SpectrumWorxEditor &) override;

    bool requestEditorSize(int width, int height) override;
    void editorSizeChanged(int width, int height) override;

    // the external audio file the side channel can be fed from. Loading is
    // synchronous, on the calling thread, which is the message thread at all
    // three call sites: the editor's menu, a preset that names a sample, and
    // activate() re-reading one at a new rate

    fs::path currentSampleFile() const override { return sampleFile_; }
    char const *setNewSample(fs::path const &) override;
    void setSampleNotLoaded(fs::path const &) override;
    bool sampleNotLoaded() const override { return sampleNotLoaded_; }

    SideChainSource sideChainSource() const override { return sideChainSourceMain_; }
    std::uint8_t channelWidth() const override { return channelWidth_; }

    /// \brief What arrived on the note port, for the editor to draw.
    /// \see doc/tech/midi-input.md
    Threading::MIDIMonitor const &midiMonitor() const override { return midiMonitor_; }
    void setSideChainSource(SideChainSource) override;
    /// \note Always false while the load above is synchronous: by the time
    /// anything can ask, it has finished.
    bool isSampleLoadInProgress() const override { return false; }
    void registerSampleLoadedListener(GUI::SpectrumWorxEditor &) override {}
    void deregisterSampleLoadedListener(GUI::SpectrumWorxEditor const &) override {}

    /// \note The CLAP declares its ports outright, so there is no layout to
    /// negotiate at this layer. \see issue #114.
    bool completelyDisableIOChanges() const override { return false; }

    /// \note Held here rather than in the editor because it has to survive both
    /// the panels and the window. \see sessionState(), which puts it in the
    /// project file.
    GUI::PanelState &panelState() override { return panelState_; }
    GUI::LoadedPreset &loadedPreset() override { return loadedPreset_; }
    void markStateModified() const override { markCurrentProgramAsModified(); }

  protected:
    bool init() noexcept override;
    bool activate(double sampleRate, std::uint32_t minFrames,
                  std::uint32_t maxFrames) noexcept override;
    void deactivate() noexcept override;
    clap_process_status process(clap_process const *) noexcept override;
    void reset() noexcept override;
    void onMainThread() noexcept override;

    // clap_plugin_audio_ports
    bool implementsAudioPorts() const noexcept override { return true; }
    std::uint32_t audioPortsCount(bool isInput) const noexcept override;
    bool audioPortsInfo(std::uint32_t index, bool isInput,
                        clap_audio_port_info *) const noexcept override;

    // clap_plugin_configurable_audio_ports. \see doc/tech/how-mono-ports-work.md
    bool implementsConfigurableAudioPorts() const noexcept override { return true; }
    bool configurableAudioPortsCanApplyConfiguration(clap_audio_port_configuration_request const *,
                                                     std::uint32_t count) const noexcept override;
    bool configurableAudioPortsApplyConfiguration(clap_audio_port_configuration_request const *,
                                                  std::uint32_t count) noexcept override;

  private:
    std::optional<std::uint8_t> widthRequestedBy(clap_audio_port_configuration_request const *,
                                                 std::uint32_t count) const noexcept;

  protected:
    // clap_plugin_note_ports. One input, no output: nothing here makes notes.
    // \see doc/tech/midi-input.md
    bool implementsNotePorts() const noexcept override { return true; }
    std::uint32_t notePortsCount(bool isInput) const noexcept override;
    bool notePortsInfo(std::uint32_t index, bool isInput,
                       clap_note_port_info *) const noexcept override;

    // clap_plugin_params
    bool implementsParams() const noexcept override { return true; }
    bool isValidParamId(clap_id) const noexcept override;
    std::uint32_t paramsCount() const noexcept override;
    bool paramsInfo(std::uint32_t index, clap_param_info *) const noexcept override;
    bool paramsValue(clap_id, double *) noexcept override;
    bool paramsValueToText(clap_id, double, char *display, std::uint32_t size) noexcept override;
    bool paramsTextToValue(clap_id, char const *display, double *) noexcept override;
    void paramsFlush(clap_input_events const *, clap_output_events const *) noexcept override;

    // clap_plugin_state. The preset serialisation plus a <dawExtraState> block;
    // see the note above the definitions and doc/tech/streaming_format.md.
    bool implementsState() const noexcept override { return true; }
    bool stateSave(clap_ostream const *) noexcept override;
    bool stateLoad(clap_istream const *) noexcept override;

    // clap_plugin_preset_load, for what presetDiscovery.cpp indexed
    bool implementsPresetLoad() const noexcept override { return true; }
    bool presetLoadFromLocation(std::uint32_t locationKind, char const *location,
                                char const *loadKey) noexcept override;

    /// \brief Takes the side chain's sample back to its start when the host's
    /// transport starts. `[audio-thread]` \see the definition and issue #143.
    void restartSampleOnTransportStart(clap_event_transport const *) noexcept;

    /// \brief The session's non-parameter state -- where the user was in the
    /// panel column -- as a pair of hooks over the `<dawExtraState>` block.
    DawExtraState sessionState();

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief The half of that block which says *which preset is playing*, and
    /// nothing about where the user was looking.
    ///
    /// \note The two halves are separable because undo has to treat them
    /// differently: taking back a preset load has to put the previous preset's
    /// name, bank, file and comment back -- the browser's selection is drawn
    /// from them -- and must not put the panel, the settings tab or the browser
    /// folder back, the user not having asked to be moved. \see issue #101.
    ///
    ////////////////////////////////////////////////////////////////////////////

    DawExtraState loadedPresetState();

    // clap_plugin_latency. Cached at activate(): engineSetup() asserts that the
    // setup is current, and the host may ask at any time.
    bool implementsLatency() const noexcept override { return true; }
    std::uint32_t latencyGet() const noexcept override { return latencyInSamples_; }

    /// \brief Whether the host is Ardour, which does not answer a restart.
    /// \see the fallback in process() and issue #172.
    bool isArdour() const noexcept { return isArdour_; }

    // clap_plugin_gui, entirely by way of the shim
    bool implementsGui() const noexcept override { return clapJuceShim_ != nullptr; }
    ADD_SHIM_IMPLEMENTATION(clapJuceShim_)
    ADD_SHIM_LINUX_TIMER(clapJuceShim_)

    // sst::clap_juce_shim::EditorProvider
    std::unique_ptr<juce::Component> createEditor() override;
    bool registerOrUnregisterTimer(clap_id &, int milliseconds, bool registering) override;
    bool registerOrUnregisterPosixFd(int fd, clap_posix_fd_flags_t, bool registering) override;

  protected: // GUI::EditorHost -- the protocol, as the editor sees it
    Threading::ToEngineQueue &toEngine() const override { return toEngine_; }
    Threading::ValueMailbox const &modulatedValues() const override { return values_; }

  private:
    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief Records that \p pushed was false, and answers it.
    ///
    /// \note Every ring push goes through this, so that "what happens when the
    /// ring is full" has one answer. Publishers that can undo still undo -- this
    /// counts, it does not clean up.
    ///
    ////////////////////////////////////////////////////////////////////////////
    bool pushed(bool wasPushed, char const *what) const;

    /// \brief Applies everything the main thread has asked for, at the top of
    /// process() -- and at `deactivate()`, where this thread owns the engine
    /// instead. `[audio-thread, or main-thread with the engine stopped]`
    void drainCommands();

    /// \brief Frees what the command queue carries without applying it, for the
    /// destructor. `[main-thread]` \see the definition.
    void discardQueuedCommands();

    /// \brief Puts the main thread's spectral parameters back to what the engine
    /// settled on, for when it declined them. `[main-thread]`
    /// \see the definition.
    void resyncSpectralParametersToEngine();

    /// \brief Applies everything the audio thread has reported, on the main
    /// thread. `[main-thread]`
    void drainEngineEvents();
    /// \return whether an echo changed what a slot holds
    bool drainEchoes();

    /// \brief Hands \p pObject back for the main thread to destroy.
    /// `[audio-thread]` \see the definition.
    void retire(Threading::ToUI::Retired, void *pObject);

    /// \brief A base value for `programMain_`, raising `echoesLost_` on a full
    /// ring. `[audio-thread]`, or main with the engine stopped.
    void echo(Threading::ToUI);

    /// \brief Every owned parameter's value, as state. Thread as echo(). \see #198
    void republishParameters();

  public:
    /// \brief The one reference \p module carries, handed back for the main
    /// thread to release. `[audio-thread]`
    ///
    /// \note Public, and named, because `host2PluginImpl.inl` is what calls it --
    /// a header that knows nothing of this plugin or of the protocol, only that
    /// its `Impl` can be given a module it has taken out of the chain.
    void retireModule(Module &module) { retire(Threading::ToUI::Retired::Module, &module); }

  public:
    /// \brief Which of the two things a chain change is.
    ///
    /// \note Exactly the message kind it arrived as: `Threading::publishChain()`
    /// has one caller and it is the preset loader.
    enum struct ChainChange : bool
    {
        presetArrived, ///< a whole chain, from a preset or a session load
        userEdited     ///< a slot filled, emptied or moved
    };

  private:
    /// \brief Says the chain changed shape, and asks the host to re-read the
    /// parameters that describe it. `[audio-thread]`
    void chainChanged(ChainChange);

    /// \brief Says the host's tempo or meter moved, so that the LFO panel can
    /// redraw a period that now means something else. `[audio-thread]`
    void timingChanged();

    /// \brief Installs \p pNewSample (owned, null clears) as the side channel's
    /// source. `[main-thread]`
    ///
    /// \note One message either way: a new sample with the source that goes with
    /// it, or a source on its own, leaving whatever sample is loaded alone.
    /// \param unloadedFile the name kept when a file would not load
    void publishSideChain(Sample *pNewSample, bool replacesSample, SideChainSource,
                          fs::path const &unloadedFile = {});
    void publishSample(Sample *pNewSample);

    /// \brief Decodes \p sampleFile for the engine's current rate and installs
    /// it. `[main-thread]`
    /// \return the reason it did not, or null. Nothing is disturbed on a failure:
    /// whatever was loaded stays loaded.
    char const *decodeAndPublishSample(fs::path const &sampleFile);

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief Writes what the LFOs did this block into the mailbox.
    ///
    /// \note Here rather than in the engine, so that anything which draws can
    /// read the values without having to be on this thread.
    ///
    /// \note Only LFO-driven parameters, and not gated on an editor being open.
    ///
    ////////////////////////////////////////////////////////////////////////////
    void publishModulatedValues();

    /// Applies a parameter event. Returns true if it changed a slot's effect,
    /// i.e. if the host's view of the parameter list is now stale.
    bool handleEvent(clap_event_header const *);

    /// \brief Records a note or controller event and says whether it was one.
    /// `[audio-thread]` \see doc/tech/midi-input.md
    bool handleNoteEvent(clap_event_header const *);
    void requestRescan(clap_param_rescan_flags);
    /// `clap_host_params::request_flush`, if the host has one.
    void requestParameterFlush() const;
    /// Emits param value events for slot selectors the editor moved.
    void flushUIEdits(clap_output_events const *);

    /// CLAP's module path, which is how a host groups a parameter in its
    /// generic panel -- and these group naturally, by module slot.
    void modulePathFor(ParameterID, char (&path)[CLAP_PATH_SIZE]) const noexcept;

    /// \brief The eleven strings modulePathFor() can answer with, built once.
    ///
    /// \note Formatting one used to cost more than the rest of paramsInfo()
    /// together, and REAPER asks for every parameter's info to resolve each id it
    /// reads a value for. \see issue #223
    ///
    /// \note Built rather than written out so the set follows
    /// Constants::maxNumberOfModules without being told.
    void buildModulePaths();
    static std::size_t modulePathIndex(ParameterID) noexcept;
    std::array<std::string, 1u + 2u * SW::Constants::maxNumberOfModules> modulePaths_;

    /// \brief The range a parameter has *right now*, in the effect's own units.
    ///
    /// \note What CLAPEdge normalises against, and deliberately not what
    /// paramsInfo() advertises -- that has to stay put for the plugin's lifetime.
    /// The caller owns the description because the callers are on three different
    /// threads.
    ///
    /// \return whether the slot's effect actually owns this parameter. When it
    /// does not, \p ranges is filled with the maximal description instead, so
    /// there is always a usable scale.
    /// \param program whichever copy the calling thread owns -- `programMain_`
    /// for the three `[main-thread]` callers and the engine's for `handleEvent()`,
    /// which runs under `process()`.
    static bool liveRanges(ParameterID, Plugins::ParameterInformation<Protocol> &, Program const &);

    /// Advances the engine's LFO timer by one piece of the block: from the
    /// host's transport while it is playing, from the piece's length otherwise.
    /// \param offset where this piece starts in the block, which the transport
    /// arm adds to the block's absolute position.
    void updateLFOTiming(clap_process const *, std::uint32_t offset, std::uint32_t frames) noexcept;

    /// Feeds the engine the sidechain port when the host has one connected, and
    /// the main input otherwise -- the engine reads a side channel whenever the
    /// current input mode calls for one and does not check that it is real.
    void runEngine(clap_process const *, std::uint32_t offset, std::uint32_t frames) noexcept;

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief How much of a host block the engine is handed at a time: one hop,
    /// `fftSize / overlapFactor`, which is the rate at which it produces frames
    /// and therefore the finest resolution a parameter change can be heard at.
    ///
    /// \note Unchecked, like the channel count beside it in runEngine(): this is
    /// the audio thread and the spectral setup is only ever swapped by it.
    ///
    ////////////////////////////////////////////////////////////////////////////
    std::uint32_t engineChunkSize() const noexcept;

    /// \brief index -> ParameterID, which is what CLAP's paramsInfo(index) needs
    /// and the model does not offer directly.
    ///
    /// \note Rebuilt whenever the parameter list changes, which is what a rescan
    /// means. Held rather than recomputed because the host walks it by index and
    /// getParameterIDs is O(modules x parameters) each time.
    void rebuildParameterIDs();
    std::vector<Plugins::ParameterID> parameterIDs_;

    /// The engine's own; SpectrumWorxCore only holds a pointer.
    Program program_;

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief The main thread's copy of the same state, and what every
    /// `[main-thread]` call reads.
    ///
    /// \note threading_model.md §2 rule 2. `paramsInfo`, `paramsValue`,
    /// `paramsValueToText` and `stateSave` are all `[main-thread]`, and resolving
    /// a slot by walking `program().moduleChain()` would read the chain rule 1
    /// gives to the audio thread for as long as the plugin is activated -- a
    /// circular list mid-splice, whose root node downcasts as a module.
    ///
    /// \note The two are kept level by the transports that carry every edit: one
    /// made here is applied here and queued over `ToEngine`, and one that arrives
    /// as a host parameter event is applied on the audio thread and echoed back
    /// over `ToUI`. Neither thread reads the other's copy.
    ///
    /// \note All four routes that change this state feed it:
    ///
    ///   - a host parameter event, over the `ToUI` echo;
    ///   - an edit made in the editor, over `EditorHost::editParameter()`, which
    ///     applies here and queues the engine's leg in one call;
    ///   - a slot filled or a module moved, over `editSlot()`/`editModuleMove()`;
    ///   - a preset or a session, whose main-thread half is a first pass of
    ///     `SW::loadPreset` with `onlySetParameters()` -- see
    ///     `presetLoading.cpp`'s `Loader::mainThreadCopy`.
    ///
    /// \note Its modules carry parameters and no spectral storage -- see
    /// `ParametersOnlyModuleInitialiser`. Nothing asks this one for a spectrum.
    ///
    ////////////////////////////////////////////////////////////////////////////

    Program programMain_;

    ////////////////////////////////////////////////////////////////////////////
    //
    // Undo. All of it `[main-thread]`, and none of it known to the engine.
    //
    ////////////////////////////////////////////////////////////////////////////

    UndoHistory undoHistory_;

    /// \brief Whether an edit reaching the model should be remembered.
    ///
    /// \note False while a step is being applied, and while a host restores a
    /// session: neither is something the user did, and the first would record the
    /// undo as a new action and make redo unreachable.
    bool recordingUndoSteps_{true};

    /// \brief The value a parameter held before the gesture now open on it.
    ///
    /// \note Small and flat rather than a map: a gesture is per parameter and
    /// two are open at once only where one widget writes two parameters -- the
    /// frequency range and the LFO's bounds. \see rememberForUndo().
    struct PendingDelta
    {
        ParameterID id;
        float previousValue;
        bool held;
    };
    std::array<PendingDelta, 4> pendingDeltas_{};

    /// \brief programMain_ as a preset, plus which preset it came from -- but
    /// nothing about
    /// where the user was in the interface rides along.
    std::string captureStateForUndo();

    /// \brief Records \p name against the state from before this action, and
    /// makes the state after it the new baseline.
    void recordUndoSnapshot(char const *name);

    /// \brief Remembers \p previousValue if nothing has been remembered for
    /// \p id yet. Called before the model is written, which is the only moment
    /// the old value still exists.
    void rememberForUndo(ParameterID, float previousValue);

    /// \brief Turns what rememberForUndo() held for \p id into a step.
    void recordPendingDelta(ParameterID);

    /// \brief Drops everything held but unclaimed. \see presetChangeEnd().
    void forgetPendingDeltas();

    /// \brief Puts \p record back, and answers with what it replaced.
    UndoHistory::Record applyUndoRecord(UndoHistory::Record const &);

    ////////////////////////////////////////////////////////////////////////////
    //
    // Chain edits, which are undone as commands rather than as a whole state.
    //
    ////////////////////////////////////////////////////////////////////////////

    /// \brief The inverse of every chain edit made since the last one was
    /// recorded, in the order that puts them back.
    ///
    /// \note Accumulated as the edits happen rather than captured when the step
    /// is named, and that is what lets the name arrive *late*: every
    /// `gestureBegin()` in the editor is called after the edit it names, so by
    /// the time one does this list is already complete. \see recordChainEdit().
    std::vector<UndoHistory::ChainCommand> pendingChainInverse_;

    /// \brief What \p slot holds now, with the values that would have to come
    /// back with it.
    UndoHistory::SlotState currentSlotState(std::uint8_t slot) const;

    /// \brief Turns whatever is pending into a step called \p name.
    void recordChainEdit(char const *name);

    /// \brief Carries out \p edit and answers with the edit that would undo it.
    UndoHistory::ChainEdit applyChainEdit(UndoHistory::ChainEdit const &);

    std::atomic<std::uint32_t> pendingRescan_{0};

    /// \note `mark_dirty` is main-thread-only and the interop layer marks the
    /// program modified for any automated change, including one that arrived as a
    /// parameter event in process(). Mutable because marking tells the host
    /// something and changes nothing about the plugin.
    mutable std::atomic<bool> pendingMarkDirty_{false};

    /// \brief An echo is on the ring and the main thread has not been woken.
    ///
    /// \note Its own flag since issue #225. The wake-up used to arrive as a side
    /// effect of `markSessionAsUnsaved()`'s deferral, so when a parameter write
    /// stopped announcing itself the echo sat there: the interface did not move
    /// and `paramsValue` answered from a `programMain_` blocks behind the engine.
    /// Draining the ring is not the same errand as telling the host to save.
    std::atomic<bool> pendingEchoDrain_{false};

    /// \brief An echo was refused, so `programMain_` is behind by parameters nobody
    /// can name. A flag cannot overflow. \see drainEngineEvents(), issue #198
    std::atomic<bool> echoesLost_{false};

    /// What the editor moved, waiting for a process() or flush() to carry it to
    /// the host.
    ///
    /// \note Mutable because `HostProxy` holds the plugin by const reference and
    /// its members are const: telling the host something changes nothing about
    /// what the plugin *is*.
    mutable UIEdits uiEdits_;

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief The two rings and the mailbox: everything that crosses between the
    /// main thread and the audio thread.
    ///
    /// \note Owned here rather than by the editor, because `paramsValue`,
    /// `paramsValueToText` and `stateSave` are `[main-thread]` calls a host makes
    /// with the window shut. The editor is handed references, and the mailbox as
    /// a `const &` -- it only ever reads it.
    ///
    /// \see core/threading/messages.hpp, doc/tech/threading_model.md §3.
    ///
    ////////////////////////////////////////////////////////////////////////////

    mutable Threading::ToEngineQueue toEngine_;
    Threading::ToUIQueue toUI_;
    Threading::RetireQueue retire_;
    Threading::ValueMailbox values_;

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief How many messages a full ring has thrown away, ever.
    ///
    ///   Every one is a divergence between the two `Program` copies, or between
    /// one of them and the host, that nothing can put right afterwards -- the
    /// ring is where the information was. A slot change and a chain change are
    /// undone by their publisher, and an echo by a republish; an edit and a gesture
    /// cannot be, because by the time the push fails the other side has moved.
    ///
    ///   1024 deep against a ring drained every block, so a non-zero value means
    /// something is wrong upstream rather than that the user was quick.
    ///
    /// \note Atomic and monotonic: written from whichever thread lost the
    /// message, read by anybody. `pushed()` is the only writer.
    ///
    ////////////////////////////////////////////////////////////////////////////

    mutable std::atomic<unsigned int> droppedMessages_{0};

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief The external audio file feeding the side channel.
    ///
    /// \note Two halves, and the split is the point. `pSample_` belongs to
    /// whichever thread owns the engine and is only ever *swapped*: the message
    /// thread decodes a new one, publishes the pointer, and the old one comes
    /// back through `ToUI::Retire` to be freed off the callback. `sampleFile_`
    /// and `decodedSampleRate_` are the main thread's own record of what it
    /// published, so that `currentSampleFile()` and `activate()`'s re-read at a
    /// new rate answer without touching the audio thread's copy.
    ///
    ////////////////////////////////////////////////////////////////////////////

    Sample *pSample_{nullptr};

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief Whether the host's transport was rolling on the last block, so
    /// that the block it *starts* on can be told from every block after it.
    /// `[audio-thread]`
    ///
    /// \note Only `process()` reads or writes it, and `activate()` clears it so
    /// that a plugin brought up while the transport is already rolling counts
    /// that as a start. \see restartSampleOnTransportStart() and issue #143.
    ///
    ////////////////////////////////////////////////////////////////////////////

    bool transportWasPlaying_{false};
    fs::path sampleFile_;
    unsigned int decodedSampleRate_{0};
    // sampleFile_ is a patch's name for a file that would not load
    bool sampleNotLoaded_{false};

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief What feeds the side channel, split the same way and for the same
    /// reason as the sample above it.
    ///
    /// \note `sideChainSource_` is the engine's and travels in the same message
    /// as a sample swap, so the audio thread never holds a source and a sample
    /// that disagree. `sideChainSourceMain_` is what the interface shows and what
    /// `stateSave` writes, and it is the main thread's outright.
    ///
    ////////////////////////////////////////////////////////////////////////////

    SideChainSource sideChainSource_{defaultSideChainSource};
    SideChainSource sideChainSourceMain_{defaultSideChainSource};

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief Where the user was in the panel column, which is this session's
    /// answer and not this user's. `[main-thread]` \see sessionState() and
    /// issue #129.
    ///
    /// \note It outlives every editor, which is the point: a session restored
    /// into an instance whose window has never been opened has to hold this
    /// until one is opened.
    ///
    ////////////////////////////////////////////////////////////////////////////

    GUI::PanelState panelState_;
    GUI::LoadedPreset loadedPreset_;

    /// What the session said about `loadedPreset_.modified`, until the load ends.
    bool restoredPresetModified_{false};

    /// \note Owned by the shim, which destroys it before this. Cleared on the
    /// editor's own destructor path, so a queued notification cannot reach a
    /// dead component.
    GUI::SpectrumWorxEditor *pEditor_{nullptr};

    double sampleRate_{0};
    /// \note What the host was last told, not merely what the engine runs at:
    /// `activate()` compares against it to decide whether to announce a change.
    std::uint32_t latencyInSamples_{0};
    /// \note Whether it has been told anything at all. \see activate().
    bool hostKnowsLatency_{false};
    bool engineRunning_{false};

    /// \brief How many channels every port carries: 1 or 2, stereo until a host
    /// says otherwise. `[main-thread]`, read by `activate()` and the port info.
    ///
    /// \note Not streamed. A patch does not decide the bus topology, and a host
    /// that wants mono asks for it again on the next load.
    /// \see doc/tech/how-mono-ports-work.md
    std::uint8_t channelWidth_{2};

    /// \brief Written by handleEvent() on the audio thread, read by whoever
    /// draws. Not the engine's: nothing in the DSP reads a note yet.
    Threading::MIDIMonitor midiMonitor_;

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief One outstanding `request_restart` at a time.
    ///
    ///   A preset that moves the FFT size and the overlap factor is two parameter
    /// changes and one restart, and a host that has not got round to it yet does
    /// not need to be asked again. Cleared in deactivate(), which is where the
    /// restart lands.
    ///
    /// \note Atomic, and read through `exchange` at both sites, because "test it
    /// and set it" on a plain `bool` is not one operation. Both routes to a
    /// spectral parameter can run it -- `drainCommands()` on the audio thread and
    /// `HostProxy::presetChangeEnd()` on the main thread -- so two threads could
    /// both read false and both ask, or neither could. The second is the one that
    /// costs: a dropped request leaves the engine running one FFT size while the
    /// parameter reads another, for as long as nothing else asks.
    ///
    ////////////////////////////////////////////////////////////////////////////

    std::atomic<bool> restartRequested_{false};

    /// \see isArdour(). Written in init(), read from process().
    bool isArdour_{false};

    /// \brief Blocks rendered with a restart outstanding and the transport
    /// parked. `[audio-thread]`, reset by deactivate().
    std::uint32_t blocksAwaitingRestart_{0};

    /// \brief What the audio thread did about a restart that never came, for
    /// onMainThread() to finish.
    enum class WithoutARestart : int
    {
        Nothing,
        Applied,
        Failed
    };

    std::atomic<WithoutARestart> appliedWithoutARestart_{WithoutARestart::Nothing};

    /// \brief A `ToUI::ChainChanged` waiting to be acted on. \see drainEngineEvents().
    /// \note An atomic and not a ring message: it carries nothing -- the main
    /// thread recomputes the rack off the model -- so a second of two says what
    /// the first did. The engine only ever sets it, the main thread only ever
    /// clears it, and a flag cannot be dropped the way a full ring drops a
    /// message. \see chainChanged()
    std::atomic<bool> chainChangedPending_{false};

    ////////////////////////////////////////////////////////////////////////////
    ///
    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief Which module parameters were being modulated when the mailbox was
    /// last written, one bit per module parameter index. `[audio-thread]`
    ///
    /// \note So that the block an LFO *stops* in is published too. The sweep
    /// reaches a knob through the mailbox and nothing else does, so without this
    /// the last value the mailbox holds is the last of the sweep -- and the
    /// interface redraws that over whatever switching the LFO off put back, on
    /// its next tick. \see publishModulatedValues() and issue #204.
    ///
    /// \note Keyed by the order `moduleChain().forEach<Module>` visits, which is
    /// what the loop already indexes by. A chain that changes shape can leave a
    /// bit standing against a different module; the cost of that is one parameter
    /// published once more, with the value it already has.
    ///
    ////////////////////////////////////////////////////////////////////////////

    std::array<std::uint32_t, SW::Constants::maxNumberOfModules> modulating_{};

    /// \brief The host's tempo or meter moved and the LFO panel has not redrawn.
    /// \see drainEngineEvents().
    ///
    /// \note A flag rather than a ring message for the reason the chain change
    /// is one, and more so: it carries nothing, and the rate is unlike anything
    /// on the ring -- a host ramping the tempo reports a different bar duration
    /// on every block, some hundreds a second. A message coalesced by the sender
    /// still spends a ring slot and still gives up on a full ring, which left
    /// the panel showing a period in the wrong number of seconds until the tempo
    /// moved again. At a fixed tempo that is never.
    ///
    /// \note Raised on the audio thread and cleared by the drain, so it is an
    /// atomic for the same reason `restartRequested_` is.
    ///
    ////////////////////////////////////////////////////////////////////////////

    std::atomic<bool> timingChangedPending_{false};

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief The window, and whatever it holds.
    ///
    /// \note **Last, and that is the whole reason it is down here.** Members are
    /// destroyed in reverse declaration order, so this one goes first -- and it
    /// owns the editor. An editor that survives to `~SpectrumWorxCLAP`, which is
    /// a host destroying a plugin without closing its window first, then tears
    /// down while everything it reads on the way out is still there: the two
    /// rings it pushes into, `programMain_`, and the `pEditor_` it clears.
    ///
    ////////////////////////////////////////////////////////////////////////////

    std::unique_ptr<sst::clap_juce_shim::ClapJuceShim> clapJuceShim_;
}; // class SpectrumWorxCLAP

} // namespace LE::SW

#endif // spectrumWorxCLAP_hpp
