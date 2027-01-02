////////////////////////////////////////////////////////////////////////////////
///
/// lfoDisplayTests.cpp
/// -------------------
///
///   The LFO panel's own edits, and whether they reach the audio thread.
///
///   The panel had no test of any kind, and the shape of what it hid is worth
/// stating: **every widget on it wrote the LFO the strip holds, and that stopped
/// being the engine's LFO when the editor was bound to `programMain_`.** All seven
/// sub-parameters go through `EditorHost::editParameter` now, which moves both
/// copies; Waveform and SyncTypes had no `ParameterID` until issue #159 and took
/// a `ToEngine::SetUnexportedLFOParameter` of their own, and the N/T/D buttons
/// were not converted with the waveform popup: they called `LFO::addSyncType()`
/// straight onto the main thread's module, so a sync-mode change moved the
/// display and the saved state and nothing anybody could hear.
///
///   So what these cases assert is not "the parameter changed" -- it did, that
/// was never the bug -- but **that a message was queued for the engine**. The
/// harness's `toEngine()` is a real ring, which makes that an ordinary read.
///
/// \note No window and no peer, unlike moduleControlFocusTests.cpp: nothing here
/// needs focus. `moduleControlActivated()` is public and is what builds the
/// panel, and a button is driven by `setToggleState( …, sendNotificationSync )`
/// rather than by a synthesised click -- `setClickingTogglesState( true )` means
/// a real click does exactly that and then notifies.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#include "gui/editorHarness.hpp"

/// \note Before anything that names SW::Module, as elsewhere: the module chain
/// downcasts a node to it and this is the header with the complete type.
#include "core/modules/moduleDSPAndGUI.hpp"

#include "core/threading/messages.hpp"
#include "gui/modules/moduleControl.hpp"
#include "gui/modules/moduleUI.hpp"
#include "gui/painters/backgroundPainter.hpp"
#include "gui/preferences.hpp"

#include "le/parameters/lfoImpl.hpp"
#include "le/parameters/parametersUtilities.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <set>
#include <vector>
//------------------------------------------------------------------------------
namespace
{
//------------------------------------------------------------------------------

using LE::Parameters::LFO;
using LE::Parameters::LFOImpl;
using LE::SW::GUI::ModuleControlBase;
using LE::SW::Threading::ToEngine;

constexpr std::uint8_t
    syncTypesIndex(LE::Parameters::IndexOf<LFOImpl::Parameters, LFOImpl::SyncTypes>::value);
constexpr std::uint8_t
    waveformIndex(LE::Parameters::IndexOf<LFOImpl::Parameters, LFOImpl::Waveform>::value);

/// \brief Whether two renders of the same widget differ anywhere.
///
/// \note Pixels rather than a colour: what a case here asks is that a drawing
/// followed something, and naming a colour would pin the palette instead. Same
/// rule as knobPaintingTests.cpp.
bool differsFrom(juce::Image const &a, juce::Image const &b)
{
    if ((a.getWidth() != b.getWidth()) || (a.getHeight() != b.getHeight()))
        return true;
    for (int y(0); y < a.getHeight(); ++y)
        for (int x(0); x < a.getWidth(); ++x)
            if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
                return true;
    return false;
}

/// \brief The first module control in \p component's subtree, which is a knob on
/// the module strip and therefore something an LFO can be attached to.
ModuleControlBase *firstControl(juce::Component &component)
{
    for (auto *const pChild : component.getChildren())
    {
        if (auto *const pControl = dynamic_cast<ModuleControlBase *>(pChild))
            return pControl;
        if (auto *const pFound = firstControl(*pChild))
            return pFound;
    }
    return nullptr;
}

/// \brief Every module control in \p component's subtree.
void allControls(juce::Component &component, std::vector<ModuleControlBase *> &into)
{
    for (auto *const pChild : component.getChildren())
    {
        if (auto *const pControl = dynamic_cast<ModuleControlBase *>(pChild))
            into.push_back(pControl);
        allControls(*pChild, into);
    }
}

/// \brief The button named \p name anywhere under \p component.
///
/// \note By name because that is what `GUI::TextButton` sets from its label, and
/// because the panel's widgets are private members of a private nested class --
/// reaching them through the component tree is what a click does anyway.
juce::Button *buttonNamed(juce::Component &component, juce::StringRef const name)
{
    for (auto *const pChild : component.getChildren())
    {
        if (auto *const pButton = dynamic_cast<juce::Button *>(pChild);
            pButton && (pButton->getName() == name))
            return pButton;
        if (auto *const pFound = buttonNamed(*pChild, name))
            return pFound;
    }
    return nullptr;
}

/// Everything the interface has queued for the engine, drained.
std::vector<ToEngine> drain(LE::SW::Threading::ToEngineQueue &queue)
{
    std::vector<ToEngine> messages;
    ToEngine message;
    while (queue.pop(message))
        messages.push_back(message);
    return messages;
}

////////////////////////////////////////////////////////////////////////////////
///
/// \brief The last edit of LFO sub-parameter \p lfoParameterIndex of module 0's
/// parameter \p moduleParameterIndex.
///
/// \note A `SetBaseParameter` addressed by ParameterID. It was a
/// `SetUnexportedLFOParameter` addressed by index until issue #159: SyncTypes
/// and Waveform had no identifier to be addressed by, so they travelled down a
/// channel of their own. They are ordinary exported parameters now and take the
/// route every other edit takes.
///
////////////////////////////////////////////////////////////////////////////////

std::optional<ToEngine> lastLFOEdit(std::vector<ToEngine> const &messages,
                                    std::uint8_t const moduleParameterIndex,
                                    std::uint8_t const lfoParameterIndex)
{
    LE::SW::ParameterID parameterID;
    parameterID.value.type = LE::SW::ParameterID::LFOParameter;
    parameterID.value._.lfo = {lfoParameterIndex, moduleParameterIndex, /*moduleIndex*/ 0};

    std::optional<ToEngine> found;
    for (auto const &message : messages)
        if ((message.kind == ToEngine::Kind::SetBaseParameter) &&
            (message.setBaseParameter.parameterID == parameterID.binaryValue))
            found = message;
    return found;
}

////////////////////////////////////////////////////////////////////////////////
///
/// \brief An editor with a module in slot 0 and its first control's LFO panel up.
///
////////////////////////////////////////////////////////////////////////////////

class PanelUnderTest
{
  public:
    explicit PanelUnderTest(SWTest::Instance &instance) : instance_(instance)
    {
        instance.openEditor();
        auto &editor(instance.editor());
        editor.addUserAddedModule(0);
        editor.resyncModuleRack();

        auto *const pModuleUI(editor.regionInSlot(0));
        REQUIRE(pModuleUI != nullptr);
        pControl_ = firstControl(*pModuleUI);
        REQUIRE(pControl_ != nullptr);

        /// \note The range the panel's two-value bound slider is laid out over.
        /// An LFO's bounds are normalised, so the control's own units do not come
        /// into it and neither does the effect in the slot.
        editor.moduleControlActivated(*pControl_, 0.0, 1.0, 0.0);

        // Whatever building the strip and the panel queued is not this case's.
        drain(instance.toEngine());
    }

    ModuleControlBase &control() const { return *pControl_; }
    LFO &lfo() const { return pControl_->lfo(); }

    /// \brief Clicks the panel's \p name button, the way a mouse would.
    juce::Button &click(juce::StringRef const name) const
    {
        auto &button(this->button(name));
        button.setToggleState(!button.getToggleState(), juce::sendNotificationSync);
        return button;
    }

    juce::Button &button(juce::StringRef const name) const
    {
        auto *const pButton(buttonNamed(instance_.editor(), name));
        REQUIRE(pButton != nullptr);
        return *pButton;
    }

    bool lit(juce::StringRef const name) const { return button(name).getToggleState(); }

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief One LFO sub-parameter moved the way a host's automation moves it:
    /// the main thread's copy written first, then the editor told.
    ///
    /// \note Which is `SpectrumWorxCLAP::drainEngineEvents()` with the ring
    /// taken out of it -- the two calls it makes for a `BaseParameterChanged`,
    /// in that order, and there is no other way into the panel from outside.
    ///
    ////////////////////////////////////////////////////////////////////////////

    void automate(std::uint8_t const lfoParameterIndex, float const value) const
    {
        LE::SW::ParameterID parameterID;
        parameterID.value.type = LE::SW::ParameterID::LFOParameter;
        parameterID.value._.lfo = {lfoParameterIndex, pControl_->moduleParameterIndex(),
                                   /*moduleIndex*/ 0};
        LE::SW::setParameterIn<LE::Plugins::Protocol::CLAP>(
            instance_.mutableProgram(), parameterID, value, instance_.engine().lfoTimer().timing());
        instance_.editor().parameterChangedElsewhere(parameterID, value);
    }

    /// What the waveform well is showing.
    unsigned int waveform() const
    {
        auto *const pPanel(instance_.editor().lfoDisplay());
        REQUIRE(pPanel != nullptr);
        return pPanel->waveformMenu().getSelectedID();
    }

  private:
    SWTest::Instance &instance_;
    ModuleControlBase *pControl_{nullptr};
}; // class PanelUnderTest

//------------------------------------------------------------------------------
} // anonymous namespace
//------------------------------------------------------------------------------

////////////////////////////////////////////////////////////////////////////////
///
/// \note What a knob under an LFO is allowed to quantise, and what it is not.
///
///   A slow LFO on some knobs paints a staircase rather than a sweep, and the
/// question this settles is whether that is the interface losing resolution or
/// the parameter not having it. It is the latter, and the proof is one switch:
/// `ModuleDSP::setEffectParameter` stores into a slot typed by the parameter --
/// `bool`, `std::uint8_t`, `std::int16_t`, `float` -- and **returns the stored
/// value**, so `publishModulatedValues()` puts the already-rounded number in the
/// mailbox. A knob showing three positions for a three-way Direction is showing
/// what the DSP is doing.
///
///   So the invariant worth holding is the narrow one: a **FloatingPoint**
/// parameter must keep most of its sweep. If one of those ever starts snapping
/// to whole units -- a `setRange` given an integer interval, a `Math::convert`
/// to an integral type slipped into the path -- the knob would be inventing a
/// staircase, and that is the regression this catches.
///
/// \note A *small* discrete parameter is checked against its own arithmetic
/// rather than against a fixed list: N legal values must show exactly N. That
/// fails if a rounding rule changes from round-to-nearest to truncation, which
/// drops one end. Wider ones only have to stay a sweep -- an Integer parameter
/// measured in milliseconds is re-ranged to the engine's step time on top of its
/// own unit, so its exact count is the FFT setup's answer and not arithmetic
/// this test should be repeating.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("An LFO sweep keeps every value the parameter actually has", "[gui][lfo][modulation]")
{
    SWTest::HostSideJuce const juce;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    struct Wrong
    {
        juce::String effect, parameter;
        std::size_t distinct, expected;
    };
    std::vector<Wrong> wrong;
    unsigned int continuous{0}, discrete{0};

    constexpr int samples{100};

    /// How many legal values still counts as a switch rather than a range. The
    /// widest genuine enumeration in the effect set is the twelve-key Chromatic.
    constexpr std::size_t smallEnumeration{16};

    for (std::uint8_t effect{0}; effect < LE::SW::Effects::Constants::numberOfEffects; ++effect)
    {
        editor.addUserAddedModule(effect);
        editor.resyncModuleRack();

        auto *const pModuleUI(editor.regionInSlot(0));
        REQUIRE(pModuleUI != nullptr);

        std::vector<ModuleControlBase *> controls;
        allControls(*pModuleUI, controls);

        for (auto *const pControl : controls)
        {
            auto const &info(pControl->info());
            if (!(info.maximum > info.minimum))
                continue;

            std::set<float> distinct;
            for (int step(0); step < samples; ++step)
            {
                auto const t(static_cast<double>(step) / (samples - 1));
                pControl->setValue(
                    static_cast<float>(info.minimum + t * (info.maximum - info.minimum)));
                distinct.insert(pControl->getValue());
            }

            ////////////////////////////////////////////////////////////////////
            ///
            /// \note A discrete parameter is held to its own arithmetic: N legal
            /// values must show as exactly N.
            ///
            /// \note A continuous one is held to a floor rather than to the full
            /// hundred, because some of them *are* quantised and correctly so --
            /// a knob measured in Hz or ms is re-ranged to the engine's bin width
            /// and step time by `quantizeRangeForEngineSetup()`, since the DSP
            /// cannot resolve between two values inside one bin. Those come back
            /// in the eighties. What the floor separates them from is a
            /// continuous parameter snapped to whole units, which is what an
            /// integer interval would do and which lands an order of magnitude
            /// lower -- the coarsest genuinely discrete control here shows 12.
            ///
            ////////////////////////////////////////////////////////////////////
            auto const isContinuous(info.type == LE::Parameters::RuntimeInformation::FloatingPoint);
            (isContinuous ? continuous : discrete)++;

            auto const legalValues(static_cast<std::size_t>(info.maximum - info.minimum) + 1);

            //   A switch or a small enumeration: the count is exact and there is
            // no engine resolution coarse enough to reach it.
            if (!isContinuous && (legalValues <= smallEnumeration))
            {
                if (distinct.size() != legalValues)
                    wrong.push_back(
                        {pModuleUI->description(), info.name, distinct.size(), legalValues});
                continue;
            }

            //   Everything else only has to stay a sweep -- and never has to beat
            // its own resolution: Threshold and SC Gain are whole decibels over
            // plus or minus 24, so forty-nine is all there is of them.
            auto const leastOfASweep(std::min<std::size_t>(samples / 2, legalValues));
            if (distinct.size() < leastOfASweep)
                wrong.push_back(
                    {pModuleUI->description(), info.name, distinct.size(), leastOfASweep});
        }

        editor.removeModule(*pModuleUI);
        editor.resyncModuleRack();
    }

    //   Both kinds are actually present, so neither branch is vacuous.
    CHECK(continuous > 0);
    CHECK(discrete > 0);

    for (auto const &entry : wrong)
        UNSCOPED_INFO(entry.effect << " / " << entry.parameter << ": " << entry.distinct
                                   << " distinct, expected " << entry.expected);
    CHECK(wrong.empty());
}

TEST_CASE("A sync mode set in the interface is queued for the engine", "[gui][lfo]")
{
    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \note The regression, and the reason it was invisible: nothing in the
    /// suite had ever read the *engine* side of an LFO after a UI edit. The
    /// display, `paramsValue`, `stateSave` and the preset writer all answer from
    /// the main thread's copy, so every existing case agreed with a change the
    /// audio thread never received.
    ///
    ////////////////////////////////////////////////////////////////////////////
    SWTest::HostSideJuce const juceIsUp;

    SWTest::Instance instance;
    PanelUnderTest const panel(instance);

    // Quarter is the default, so turning it off is the smallest real edit.
    REQUIRE(panel.lfo().hasEnabledSync(LFO::Quarter));
    panel.click(" N ");

    CHECK_FALSE(panel.lfo().hasEnabledSync(LFO::Quarter)); // ...the half that worked
    CHECK(panel.lfo().syncTypes() == LFO::Free);

    auto const queued(lastLFOEdit(drain(instance.toEngine()),
                                  panel.control().moduleParameterIndex(), syncTypesIndex));
    REQUIRE(queued.has_value()); // ...and the half that did not
    /// \note The mask travels as a float, which is what a parameter edit carries;
    /// these are small exact integers in one.
    CHECK(queued->setBaseParameter.value == static_cast<float>(LFO::Free));
}

TEST_CASE("N, T and D are one choice rather than three toggles", "[gui][lfo]")
{
    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \note Issue #111. `SyncType` is a bit mask -- Quarter|Triplet|Dotted,
    /// `Free` being none of them -- and `snapSyncedPeriod()` picks whichever of
    /// the enabled grids lands nearest to the current period. With more than one
    /// enabled that is the quarter grid nearly everywhere, so lighting T or D on
    /// top of N read as "the button does nothing". The panel now selects one
    /// grid at a time.
    ///
    ///   What crosses to the engine is still the whole mask and not a bit: the
    /// engine applies what it is given rather than merging it.
    ///
    ////////////////////////////////////////////////////////////////////////////
    SWTest::HostSideJuce const juceIsUp;

    SWTest::Instance instance;
    PanelUnderTest const panel(instance);

    REQUIRE(panel.lit(" N ")); // Quarter is the default.

    panel.click(" T ");
    {
        auto const queued(lastLFOEdit(drain(instance.toEngine()),
                                      panel.control().moduleParameterIndex(), syncTypesIndex));
        REQUIRE(queued.has_value());
        CHECK(queued->setBaseParameter.value == static_cast<float>(LFO::Triplet));
        CHECK(panel.lfo().syncTypes() == LFO::Triplet);
        CHECK_FALSE(panel.lit(" N ")); // ...and the one that was lit went out
        CHECK(panel.lit(" T "));
        CHECK_FALSE(panel.lit(" D "));
    }

    panel.click(" D ");
    {
        auto const queued(lastLFOEdit(drain(instance.toEngine()),
                                      panel.control().moduleParameterIndex(), syncTypesIndex));
        REQUIRE(queued.has_value());
        CHECK(queued->setBaseParameter.value == static_cast<float>(LFO::Dotted));
        CHECK(panel.lfo().syncTypes() == LFO::Dotted);
        CHECK_FALSE(panel.lit(" T "));
        CHECK(panel.lit(" D "));
    }

    // Clicking the lit one is how Free is reached, as it always was.
    panel.click(" D ");
    {
        auto const queued(lastLFOEdit(drain(instance.toEngine()),
                                      panel.control().moduleParameterIndex(), syncTypesIndex));
        REQUIRE(queued.has_value());
        CHECK(queued->setBaseParameter.value == static_cast<float>(LFO::Free));
        CHECK(panel.lfo().syncTypes() == LFO::Free);
        CHECK_FALSE(panel.lit(" N "));
        CHECK_FALSE(panel.lit(" T "));
        CHECK_FALSE(panel.lit(" D "));
    }
}

/// \note The waveform *edit* is deliberately **not** covered here. Its only entry
/// point is the popup -- `type_.showCenteredAtRight` with a callback -- and a
/// menu is one of the things a headless editor cannot drive. What guards it is
/// that both go through the one `updateParameterAndNotifyHost<>`, which the two
/// cases above exercise; a waveform case would need a real menu and would be
/// measuring JUCE. The other direction -- the well following a parameter moved
/// from outside -- needs no menu and is the case below.

////////////////////////////////////////////////////////////////////////////////
///
/// \note Issue #209, and the shape of it is which widgets were on the list.
/// `updateAutomatableControls()` is where a parameter moved anywhere but on this
/// panel arrives, and it moved five of the LFO's seven sub-parameters: the sync
/// mask and the waveform were left out and travelled only by a press on the
/// panel itself. So a host automating the mask wrote the parameter and moved the
/// period slider that reads it, while N, T and D went on showing the mask before
/// last.
///
/// \note Both directions are already one route -- issue #159 gave these two
/// their `ParameterID`s -- so what this is about is the *display*, not the edit.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("Host automation moves the sync buttons and the waveform", "[gui][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;

    SWTest::Instance instance;
    PanelUnderTest const panel(instance);

    REQUIRE(panel.lit(" N ")); // Quarter is the default.
    REQUIRE(panel.waveform() == unsigned(LFO::Sine));

    panel.automate(syncTypesIndex, static_cast<float>(LFO::Dotted));

    CHECK(panel.lfo().syncTypes() == LFO::Dotted); // ...the half that worked
    CHECK_FALSE(panel.lit(" N "));                 // ...and the half that did not
    CHECK_FALSE(panel.lit(" T "));
    CHECK(panel.lit(" D "));

    panel.automate(waveformIndex, static_cast<float>(LFO::Square));

    CHECK(panel.lfo().waveForm() == LFO::Square);
    CHECK(panel.waveform() == unsigned(LFO::Square));
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note What issue #174 was, and the one thing about the mark worth a case.
///
///   `fillLFOWaveformsMenu()` held its eleven icons in a function-local static,
/// and those are pointers into the artwork cache -- which `SkinLifetime` empties
/// the moment the last editor closes. A second editor never re-ran the
/// initialiser, so all eleven stayed invalid, `Artwork::draw()` returned without
/// drawing, and the well was blank for the rest of the process. Picking another
/// waveform did not help because every one of them was blank.
///
////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
///
/// \note The interface's half of issue #204. The engine puts the parameter back
/// when its LFO is switched off; the widget has to come with it, because what
/// the sweep left on screen came down the value mailbox and nothing in that
/// channel says where the parameter actually is.
///
///   The mailbox is stood in for here rather than driven: `pumpModulatedValues`
/// ends in `control.setValue()` and this is that call, without an audio thread
/// to produce one. What the case is about is what happens *after* it.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("Switching an LFO off puts the knob back where the parameter is", "[gui][lfo]")
{
    SWTest::HostSideJuce const juce;
    SWTest::Instance instance;
    PanelUnderTest const panel(instance);

    auto &editor(instance.editor());
    auto &control(panel.control());

    auto const settled(control.getValue());
    auto const &info(control.info());
    REQUIRE(info.minimum < info.maximum);

    editor.setLFOEnabled(control, true);
    REQUIRE(control.isLFOEnabled());

    // the sweep, as far as the widget is concerned: an end of the travel that
    // the setting is not at
    auto const swept((settled == info.maximum) ? info.minimum : info.maximum);
    control.setValue(swept);
    REQUIRE(control.getValue() == swept);

    editor.setLFOEnabled(control, false);
    REQUIRE_FALSE(control.isLFOEnabled());

    CHECK(control.getValue() == settled);
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note What issue #202 asked for: the well, the mark in it and the arrow
/// beside it are one press. The arrow was the only thing that answered a click
/// and it is 11x17 of a target that reads as 63x30, so the obvious place to
/// aim -- the mark naming the waveform -- did nothing.
///
///   Asked of the component tree rather than of a click, for the reason the note
/// above gives: the press ends in a popup menu, and a menu is what a headless
/// editor cannot drive. Where the press *lands* is the half that changed.
///
////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
///
/// \note The half of issue #221 the panel owns. The parser answers the grid the
/// text named as well as the period; typing a dotted quarter at a quarter-snapped
/// LFO is a request for the dotted grid, and the panel is the only caller with a
/// second parameter to write it into.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("A note typed into the period moves the LFO onto the grid it names", "[gui][lfo][menu]")
{
    SWTest::HostSideJuce const juce;
    SWTest::Instance instance;
    PanelUnderTest const panel(instance);

    auto *const pDisplay(instance.editor().lfoDisplay());
    REQUIRE(pDisplay != nullptr);
    auto &period(pDisplay->period());

    REQUIRE(panel.lfo().syncTypes() == LFO::Quarter);
    REQUIRE(panel.lit(" N "));

    REQUIRE(period.setParameterFromText("1/4D"));

    ///   The mask crossed to the engine, and not merely the panel's own copy:
    /// every LFO sub-parameter takes updateParameterAndNotifyHost<>, which is the
    /// one route the audio thread hears. \see issue #159.
    {
        auto const queued(lastLFOEdit(drain(instance.toEngine()),
                                      panel.control().moduleParameterIndex(), syncTypesIndex));
        REQUIRE(queued.has_value());
        CHECK(queued->setBaseParameter.value == static_cast<float>(LFO::Dotted));
    }

    CHECK(panel.lfo().syncTypes() == LFO::Dotted);
    CHECK_FALSE(panel.lit(" N "));
    CHECK(panel.lit(" D "));
    CHECK(period.parameterValueText() == "1/4D bars");

    // and back, by a note that names the plain grid
    REQUIRE(period.setParameterFromText("1/8"));
    CHECK(panel.lfo().syncTypes() == LFO::Quarter);
    CHECK(panel.lit(" N "));
    CHECK(period.parameterValueText() == "1/8 bars");

    ///   A note already on the lit grid writes no mask at all: the panel asks for
    /// one only when the text names a different one, and a `SyncTypes` write it
    /// did not need would still cost the host a parameter change.
    drain(instance.toEngine());
    REQUIRE(period.setParameterFromText("1/4"));
    CHECK_FALSE(lastLFOEdit(drain(instance.toEngine()), panel.control().moduleParameterIndex(),
                            syncTypesIndex)
                    .has_value());
    CHECK(panel.lfo().syncTypes() == LFO::Quarter);
}

TEST_CASE("The whole waveform well answers a press, not just the arrow", "[gui][lfo]")
{
    SWTest::HostSideJuce const juce;
    SWTest::Instance instance;
    PanelUnderTest const panel(instance);

    auto *const pDisplay(instance.editor().lfoDisplay());
    REQUIRE(pDisplay != nullptr);

    // the pill the artwork draws, in the strip's own coordinates
    using namespace LE::SW::GUI::BackgroundStyle;
    auto const well(juce::Rectangle<float>{lfoWaveformWell.x, lfoWaveformWell.y,
                                           lfoWaveformWell.right - lfoWaveformWell.x,
                                           lfoWaveformWell.bottom - lfoWaveformWell.y}
                        .toNearestInt()
                        .translated(-pDisplay->getX(), -pDisplay->getY()));

    auto *const pPressed(dynamic_cast<juce::Button *>(pDisplay->getComponentAt(well.getCentre())));
    REQUIRE(pPressed != nullptr);

    // the whole pill, and the arrow that sits outside it to the right
    CHECK(pPressed->getBounds().contains(well));
    CHECK(pPressed->getRight() > well.getRight());
}

TEST_CASE("A second editor's LFO well has a mark in it", "[gui][lfo][skin]")
{
    SWTest::HostSideJuce const juce;
    SWTest::Instance instance;

    // an editor that raised an LFO panel and went away, which is what empties
    // the cache the marks live in
    {
        PanelUnderTest const first(instance);
    }
    instance.closeEditor();

    PanelUnderTest const panel(instance);
    auto *const pDisplay(instance.editor().lfoDisplay());
    REQUIRE(pDisplay != nullptr);

    auto const *const pMark(pDisplay->waveformMenu().getSelectedItemIcon());
    REQUIRE(pMark != nullptr);
    CHECK(pMark->isValid());
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note The band a knob wears instead of following the sweep did not follow the
/// bounds at all: with the animation off the widget's *value* never changes, and
/// a repaint had only ever ridden along with one, so the knob kept whatever band
/// it had been built with. \see issue #210.
///
/// \note Rendered rather than inspected: what the knob draws is what the bug was
/// about, and `lfoRangeToDraw()` is its own business.
///
/// \note That the *value* cannot hide the band is not asked here and cannot
/// usefully be: the two arcs shared an outer edge when it could, so even a band
/// entirely under the wedge left a ring of antialiasing behind and every render
/// differed from every other. It is a statement about radii instead. \see
/// knobPaintingTests.cpp.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("A knob follows the LFO bounds while the animation is off", "[gui][lfo][knob]")
{
    SWTest::HostSideJuce const juceIsUp;

    SWTest::Instance instance;
    PanelUnderTest const panel(instance);
    auto &editor(instance.editor());

    LE::SW::GUI::preferences().setShowLFOAnimation(false);
    editor.setLFOEnabled(panel.control(), true);
    REQUIRE(panel.control().isLFOEnabled());

    auto &widget(panel.control().widget());
    auto const drawn([&] {
        juce::Image image(juce::Image::ARGB, widget.getWidth(), widget.getHeight(), true,
                          juce::SoftwareImageType{});
        juce::Graphics graphics(image);
        widget.paintEntireComponent(graphics, false);
        return image;
    });

    auto *const pPanel(editor.lfoDisplay());
    REQUIRE(pPanel != nullptr);
    auto &range(pPanel->range());

    /// \note sendNotificationSync, which is what makes this reachable without a
    /// message loop: juce::Slider calls its listeners from inside the call.
    range.setMinValue(0.1, juce::sendNotificationSync);
    range.setMaxValue(0.4, juce::sendNotificationSync);
    auto const narrow(drawn());

    range.setMaxValue(0.9, juce::sendNotificationSync);
    auto const wide(drawn());
    CHECK(differsFrom(narrow, wide));

    //   ...and the band belongs to the animation switch rather than to the LFO:
    // with the sweep showing, the wedge says everything the band would.
    LE::SW::GUI::preferences().setShowLFOAnimation(true);
    CHECK(differsFrom(wide, drawn()));

    //   The same bounds draw the same knob again, which is what says the check
    // above was about the bounds rather than about something else having moved.
    LE::SW::GUI::preferences().setShowLFOAnimation(false);
    range.setMaxValue(0.4, juce::sendNotificationSync);
    CHECK_FALSE(differsFrom(narrow, drawn()));

    LE::SW::GUI::preferences().setShowLFOAnimation(true);
}

namespace
{
/// what the three letters belong to
juce::Component &syncSelector(PanelUnderTest const &panel)
{
    auto *const pSelector(panel.button(" N ").getParentComponent());
    REQUIRE(pSelector != nullptr);
    REQUIRE(pSelector == panel.button(" T ").getParentComponent());
    REQUIRE(pSelector == panel.button(" D ").getParentComponent());
    return *pSelector;
}

juce::String spokenValue(juce::Component &component)
{
    auto const pHandler(component.createAccessibilityHandler());
    REQUIRE(pHandler->getValueInterface() != nullptr);
    return pHandler->getValueInterface()->getCurrentValueAsString();
}
} // anonymous namespace

TEST_CASE("N, T and D are one stop of the tab key and one four-way choice", "[gui][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    PanelUnderTest const panel(instance);
    auto &selector(syncSelector(panel));

    CHECK(selector.getWantsKeyboardFocus());
    for (auto const *const letter : {" N ", " T ", " D "})
    {
        CHECK_FALSE(panel.button(letter).getWantsKeyboardFocus());
        CHECK_FALSE(panel.button(letter).isAccessible());
    }

    auto const pHandler(selector.createAccessibilityHandler());
    CHECK(pHandler->getRole() == juce::AccessibilityRole::comboBox);
    CHECK(pHandler->getTitle() == "LFO Sync Module 1");
    CHECK(spokenValue(selector) == "Note");

    auto const press([&](int const code, LFO::SyncType const expected, char const *const spoken) {
        INFO(spoken);
        drain(instance.toEngine());
        auto const before(panel.lfo().syncTypes());
        CHECK(selector.keyPressed(juce::KeyPress(code)));
        CHECK(panel.lfo().syncTypes() == expected);
        CHECK(spokenValue(selector) == spoken);
        CHECK(panel.lit(" N ") == (expected == LFO::Quarter));
        CHECK(panel.lit(" T ") == (expected == LFO::Triplet));
        CHECK(panel.lit(" D ") == (expected == LFO::Dotted));
        CHECK(lastLFOEdit(drain(instance.toEngine()), panel.control().moduleParameterIndex(),
                          syncTypesIndex)
                  .has_value() == (before != expected));
    });

    press(juce::KeyPress::upKey, LFO::Triplet, "Triplet");
    press(juce::KeyPress::rightKey, LFO::Dotted, "Dotted");
    press(juce::KeyPress::upKey, LFO::Dotted, "Dotted"); // stops at the end
    press(juce::KeyPress::downKey, LFO::Triplet, "Triplet");
    press(juce::KeyPress::leftKey, LFO::Quarter, "Note");
    press(juce::KeyPress::downKey, LFO::Free, "Free");
    press(juce::KeyPress::downKey, LFO::Free, "Free");
    press(juce::KeyPress::homeKey, LFO::Dotted, "Dotted");
    press(juce::KeyPress::endKey, LFO::Free, "Free");

    // a press lands where the letters are, and nowhere between them
    auto &strip(*instance.editor().lfoDisplay());
    CHECK(strip.getComponentAt(selector.getPosition()) == &panel.button(" N "));
    CHECK(strip.getComponentAt(selector.getPosition().translated(24, 5)) == &strip);
}

TEST_CASE("An old preset's several sync grids light the one in use", "[gui][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    PanelUnderTest const panel(instance);
    auto &selector(syncSelector(panel));
    constexpr std::uint8_t periodIndex(
        LE::Parameters::IndexOf<LFOImpl::Parameters, LFOImpl::PeriodScale>::value);

    // Clutter Dropout: sync="5", three bars
    panel.automate(syncTypesIndex, static_cast<float>(LFO::Quarter | LFO::Dotted));
    panel.automate(periodIndex, 3);
    CHECK_FALSE(panel.lit(" N "));
    CHECK_FALSE(panel.lit(" T "));
    CHECK(panel.lit(" D "));
    CHECK(spokenValue(selector) == "Dotted");

    // moving the period moves on to the nearest grid
    juce::Component &period(instance.editor().lfoDisplay()->period());
    CHECK(period.keyPressed(juce::KeyPress(juce::KeyPress::downKey)));
    CHECK(instance.editor().lfoDisplay()->period().getValue() == 2);
    CHECK(panel.lit(" N "));
    CHECK_FALSE(panel.lit(" D "));

    // Toybox Demons: sync="7", half a bar
    panel.automate(syncTypesIndex, static_cast<float>(LFO::All));
    panel.automate(periodIndex, 0.5f);
    CHECK(panel.lit(" N "));
    CHECK_FALSE(panel.lit(" T "));
    CHECK_FALSE(panel.lit(" D "));

    // showing it edits nothing
    CHECK(panel.lfo().syncTypes() == LFO::All);

    SECTION("a key replaces them all")
    {
        selector.keyPressed(juce::KeyPress(juce::KeyPress::upKey));
        CHECK(panel.lfo().syncTypes() == LFO::Triplet);
    }
    SECTION("a click on another replaces them all")
    {
        panel.click(" D ");
        CHECK(panel.lfo().syncTypes() == LFO::Dotted);
    }
    SECTION("a click on the lit one is free")
    {
        panel.click(" N ");
        CHECK(panel.lfo().syncTypes() == LFO::Free);
    }
}
