////////////////////////////////////////////////////////////////////////////////
///
/// moduleControlFocusTests.cpp
/// ---------------------------
///
///   What the keyboard focus does to a module control: which one is selected,
/// what an LFO takes away from the widget holding it, and what the host is told
/// along the way.
///
///   None of it has a `--render` page. Selection needs a click, a click needs
/// focus, and focus needs a peer -- so every case here puts the editor on the
/// desktop and skips where the window server will not play along.
///
///   The rule the selection cases turn on: it moves when something *takes* it,
/// or when the thing selected is destroyed, and never because the keyboard went
/// somewhere else. \see issue #139, and issue #188 for the gestures that used to
/// ride along with it.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#include "gui/editorHarness.hpp"

/// \note Before anything that names SW::Module: the module chain downcasts a
/// node to it, and this is the header with the complete type.
#include "core/modules/moduleDSPAndGUI.hpp"

#include "gui/editor/auxiliaryComponents.hpp"
#include "gui/modules/moduleControl.hpp"
#include "gui/modules/moduleUI.hpp"
#include "gui/preferences.hpp" // hideCursorOnKnobDrag, for the fourth LFO gesture

#include "le/parameters/lfoImpl.hpp"
#include "le/parameters/parametersUtilities.hpp"
#include "le/spectrumworx/effects/baseParameters.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
//------------------------------------------------------------------------------
namespace
{
using namespace LE;
using namespace LE::SW;

/// \brief What a case says when the screen will not give the window the keyboard.
/// \note The other half, SWTest::noWindow, is shared: every case that puts a
/// component on the desktop needs it, and this file is no longer the only one.
constexpr char keyboardRefused[]{
    "The window server did not hand this window the keyboard -- a locked screen, an unattended "
    "session, or focus-stealing prevention. These cases can only test what focus does if they "
    "are given it."};

/// \brief The editor, on the desktop, so that JUCE will hand out keyboard focus.
///
/// \note `Component::grabKeyboardFocusInternal` returns early on `!isShowing()`,
/// and `isShowing()` walks up to a peer -- so an editor that is merely
/// constructed can never be focused, which is why `sw-show-ui --render` trips
/// JUCE's own `jassert( isShowing() || isOnDesktop() )` and renders anyway. A
/// window is the only way to drive focus, and if this machine has no window
/// server the cases below skip rather than fail.
class DesktopEditor
{
  public:
    explicit DesktopEditor(SWTest::Instance &instance) : instance_(instance)
    {
        instance_.openEditor();
        editor().setVisible();
        editor().addToDesktop(0);
        editor().toFront(true);
    }

    /// \note The editor is destroyed while it is still on the desktop, which is
    /// the order a host closes a window in: the view goes away with the editor
    /// rather than before it. juce::Component's destructor calls
    /// removeFromDesktop() itself.
    ~DesktopEditor() { instance_.closeEditor(); }

    GUI::SpectrumWorxEditor &editor() const { return instance_.editor(); }

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \brief Whether this window was actually given the keyboard.
    ///
    /// \note It asks, rather than inspecting, and the difference is the whole
    /// point. This read `isShowing()`, which answers "is there a window on a
    /// screen" -- but `Component::takeKeyboardFocus` wants more than that:
    ///
    ///     peer->grabFocus();
    ///     if (! peer->isFocused() || currentlyFocusedComponent == this)
    ///         return;                       // focus silently NOT taken
    ///
    /// -- and whether the peer ends up focused is the window manager's to
    /// decide. A locked screen is the case that found this: the window is made,
    /// mapped and showing, `isShowing()` is true, and the lock screen keeps the
    /// keyboard, so every `hasKeyboardFocus()` below is false and the cases fail
    /// on a machine that is working correctly. Focus-stealing prevention and an
    /// unattended session do the same thing.
    ///
    ///   So the question is put the way the cases put it -- grab, then look --
    /// and a no is a skip rather than a failure. The grab is not a side effect
    /// worth hiding from: every case here starts by taking focus anyway.
    ///
    ////////////////////////////////////////////////////////////////////////////
    bool tookTheKeyboard() const
    {
        if (!editor().isShowing())
            return false;
        editor().grabKeyboardFocus();
        return editor().hasKeyboardFocus(true);
    }

  private:
    SWTest::Instance &instance_;
}; // class DesktopEditor

/// \brief A left-button event over \p component, \p offset from its centre. The
/// press is at the centre either way, which is what a slider measures a drag
/// against.
///
/// \note Hand-built and handed straight to `Component::mouseDown()` and friends,
/// which is *half* a mouse: JUCE tracks a gesture in the MouseInputSource, and
/// nothing here touches that, so `isMouseOverOrDragging()` stays false
/// throughout. That is enough for everything below, and the whole mouse is not
/// available: driving `ComponentPeer::handleMouseEvent` -- the entry point the
/// window server itself uses -- was tried and never reaches the component,
/// because `Desktop::findComponentAt` ends at `NSViewComponentPeer::contains`,
/// which is an NSView hit test, and a plain test binary is not an app whose
/// views the window server will hit-test. See the second case for what that
/// costs.
juce::MouseEvent eventOver(juce::Component &component, juce::Point<float> const offset,
                           bool const dragged)
{
    auto const centre(component.getLocalBounds().getCentre().toFloat());
    return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), centre + offset,
                            juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f,
                            0.0f, 0.0f, 0.0f, &component, &component, juce::Time(), centre,
                            juce::Time(), 1, dragged);
}

/// Press, drag, release. The drag is upwards, because the knobs are
/// RotaryVerticalDrag, and far enough to clear setMouseDragSensitivity( 800 ).
void dragKnob(juce::Component &knob)
{
    auto const up(juce::Point<float>(0.0f, -200.0f));
    knob.mouseDown(eventOver(knob, {}, false));
    knob.mouseDrag(eventOver(knob, up, true));
    knob.mouseUp(eventOver(knob, up, true));
}

/// \brief The first effect-specific control of \p moduleUI that is a knob.
///
/// \note By parameter index rather than by walking the children: the widget
/// storage is a compile-time chain of one base class per parameter, so there is
/// no runtime list of controls to iterate.
template <typename Widget> GUI::ModuleControlBase *firstControlOfType(GUI::ModuleUI &moduleUI)
{
    auto const parameters(moduleUI.module().numberOfEffectSpecificParameters());
    for (std::uint8_t index(0); index < parameters; ++index)
    {
        auto &control(moduleUI.effectSpecificParameterControl(index));
        if (dynamic_cast<Widget *>(&control.widget()) != nullptr)
            return &control;
    }
    return nullptr;
}

GUI::ModuleControlBase *firstKnob(GUI::ModuleUI &moduleUI)
{
    return firstControlOfType<GUI::ModuleKnob>(moduleUI);
}

/// \brief The one strip of \p effectName, in slot 0, with nothing selected in it.
GUI::ModuleUI &stripFor(GUI::SpectrumWorxEditor &editor, char const *const effectName)
{
    auto const effect(SWTest::effectByStreamingName(effectName));
    editor.addUserAddedModule(static_cast<std::uint8_t>(effect));
    editor.resyncModuleRack();
    auto *const pModuleUI(editor.regionInSlot(0));
    REQUIRE(pModuleUI != nullptr);
    return *pModuleUI;
}

/// One press and release over the centre of \p widget.
void clickOnce(juce::Component &widget)
{
    widget.mouseDown(eventOver(widget, {}, false));
    widget.mouseUp(eventOver(widget, {}, false));
}

/// \brief The Gain/Wet/frequency-range strip, found in the tree rather than
/// asked for: the editor hands it out to ModuleUI alone.
GUI::SharedModuleControls *sharedControlsUnder(juce::Component &component)
{
    for (auto *const pChild : component.getChildren())
    {
        if (auto *const pShared = dynamic_cast<GUI::SharedModuleControls *>(pChild))
            return pShared;
        if (auto *const pFound = sharedControlsUnder(*pChild))
            return pFound;
    }
    return nullptr;
}

/// The shared Gain knob -- the one the report's focus was in.
juce::Component &sharedGain(GUI::SharedModuleControls &shared)
{
    namespace Base = Effects::BaseParameters;
    return shared.controlForParameter(LE::Parameters::IndexOf<Base::Parameters, Base::Gain>::value)
        .widget();
}

/// \brief One wheel notch over \p widget, positive being away from the user.
///
/// \note 0.3 rather than 1: GUI::ComboBox counts five notches to a row, and a
/// notch is about what a wheel detent sends. \see
/// tests/gui/discreteParameterTests.cpp, which is where what the wheel *does* to
/// a list is pinned; what this file adds is the half that needs a window.
void scrollOnce(juce::Component &widget, float const deltaY)
{
    juce::MouseWheelDetails wheel{};
    wheel.deltaX = 0;
    wheel.deltaY = deltaY;
    wheel.isReversed = false;
    wheel.isSmooth = false;
    wheel.isInertial = false;

    /// \note Its own event rather than eventOver()'s, which carries the left
    /// button: a wheel with a button held is a drag as far as JUCE is concerned
    /// and GUI::ComboBox declines it, exactly as juce::Slider does.
    auto const centre(widget.getLocalBounds().getCentre().toFloat());
    juce::MouseEvent const event(juce::Desktop::getInstance().getMainMouseSource(), centre,
                                 juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &widget,
                                 &widget, juce::Time(), centre, juce::Time(), 1, false);
    widget.mouseWheelMove(event, wheel);
}
} // anonymous namespace

TEST_CASE("The keyboard starts on the editor's first control", "[gui][accessibility][focus]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    // inside a parent, as the shim has it: juce's tab key needs one
    juce::Component window;
    window.setSize(editor.getWidth(), editor.getHeight());
    auto const show([&window] {
        window.setVisible(true);
        window.addToDesktop(0);
        window.toFront(true);
    });
    SECTION("given to it as it is attached")
    {
        window.addAndMakeVisible(editor);
        show();
    }
    SECTION("given to the window later")
    {
        auto &hidden(static_cast<juce::Component &>(editor));
        hidden.setVisible(false);
        window.addChildComponent(editor);
        show();
        // the window first and then the news of it, as a host's click has it
        window.getPeer()->grabFocus();
        REQUIRE_FALSE(editor.hasKeyboardFocus(true));
        hidden.setVisible(true);
        window.getPeer()->handleFocusGain();
    }
    if (!editor.hasKeyboardFocus(true))
        SKIP(keyboardRefused);

    auto const pTraverser(editor.createKeyboardFocusTraverser());
    auto const order(pTraverser->getAllComponents(&editor));
    REQUIRE(order.size() > 1);
    CHECK(order.front()->hasKeyboardFocus(false));
    CHECK(editor.activeControl() == nullptr);

    // later on the editor takes it to keep it from a strip that is going
    auto *const pPeer(editor.getPeer());
    REQUIRE(pPeer != nullptr);

    editor.grabKeyboardFocus();
    CHECK(editor.hasKeyboardFocus(false));
    pPeer->handleKeyPress(juce::KeyPress(juce::KeyPress::tabKey));
    CHECK(order.front()->hasKeyboardFocus(false));

    editor.grabKeyboardFocus();
    pPeer->handleKeyPress(
        juce::KeyPress(juce::KeyPress::tabKey, juce::ModifierKeys::shiftModifier, 0));
    CHECK(order.back()->hasKeyboardFocus(false));

    instance.closeEditor();
}

TEST_CASE("The keyboard reaches any module's mix and LFO, and comes back",
          "[gui][modules][lfo][accessibility][focus]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto const freeze(static_cast<std::uint8_t>(SWTest::effectByStreamingName("Freeze")));
    editor.addUserAddedModule(freeze);
    editor.addUserAddedModule(freeze);
    editor.resyncModuleRack();
    auto *const pFirst(editor.regionInSlot(0));
    auto *const pSecond(editor.regionInSlot(1));
    REQUIRE(pFirst != nullptr);
    REQUIRE(pSecond != nullptr);

    // through the window, so that a key nothing wants travels as it really does
    auto const press([&editor](int const code, int const modifiers = 0) {
        editor.getPeer()->handleKeyPress(juce::KeyPress(code, modifiers, 0));
    });
    auto const pressEditLFO([&] { press('L', juce::ModifierKeys::commandModifier); });

    auto *const pKnob(firstKnob(*pFirst));
    REQUIRE(pKnob != nullptr);
    auto &knob(pKnob->widget());

    pSecond->grabKeyboardFocus();
    REQUIRE(editor.selectedModule() == pSecond);
    auto *const pShared(sharedControlsUnder(editor));
    REQUIRE(pShared != nullptr);
    auto &gain(sharedGain(*pShared));

    auto const onLFOOf([&editor](GUI::ModuleControlBase const &control) {
        auto const *const pDisplay(editor.lfoDisplay());
        return pDisplay && pDisplay->isFor(control) && (editor.activeControl() == &control) &&
               pDisplay->hasKeyboardFocus(true);
    });

    SECTION("return on a module goes to its gain, and escape back")
    {
        pFirst->grabKeyboardFocus();
        press(juce::KeyPress::returnKey);
        CHECK(gain.hasKeyboardFocus(false));
        CHECK(editor.selectedModule() == pFirst);

        press(juce::KeyPress::escapeKey);
        CHECK(pFirst->hasKeyboardFocus(false));
    }
    SECTION("return on a knob stays there")
    {
        knob.grabKeyboardFocus();
        press(juce::KeyPress::returnKey);
        CHECK(knob.hasKeyboardFocus(false));
    }
    SECTION("command-L goes to a knob's LFO, and escape back")
    {
        knob.grabKeyboardFocus();
        pressEditLFO();
        CHECK(onLFOOf(*pKnob));
        CHECK(editor.selectedModule() == pFirst);

        press(juce::KeyPress::escapeKey);
        CHECK(knob.hasKeyboardFocus(false));
        // nothing above a strip's own knob: escape is the host's
        press(juce::KeyPress::escapeKey);
        CHECK(knob.hasKeyboardFocus(false));
    }
    SECTION("command-L goes back as well, from anywhere in the LFO")
    {
        knob.grabKeyboardFocus();
        pressEditLFO();
        pressEditLFO();
        CHECK(knob.hasKeyboardFocus(false));

        pressEditLFO();
        press(juce::KeyPress::tabKey);
        REQUIRE(onLFOOf(*pKnob));
        REQUIRE_FALSE(editor.lfoDisplay()->enableSwitch().hasKeyboardFocus(false));
        pressEditLFO();
        CHECK(knob.hasKeyboardFocus(false));
    }
    SECTION("command-L goes to the gain's LFO, and escape back out to the module")
    {
        gain.grabKeyboardFocus();
        pressEditLFO();
        CHECK(onLFOOf(GUI::ModuleControlBase::controlForWidget(gain)));
        press(juce::KeyPress::escapeKey);
        CHECK(gain.hasKeyboardFocus(false));
        press(juce::KeyPress::escapeKey);
        CHECK(pSecond->hasKeyboardFocus(false));
    }
    SECTION("command-L on the module itself does nothing")
    {
        pressEditLFO();
        CHECK(pSecond->hasKeyboardFocus(false));
    }
    SECTION("the menu's Edit LFO leaves the keyboard on the LFO")
    {
        auto *const pMenu(dynamic_cast<GUI::ParameterMenu *>(&knob));
        REQUIRE(pMenu != nullptr);
        pMenu->parameterMenuClosed(GUI::ParameterMenu::editLFOItem);
        CHECK(onLFOOf(*pKnob));
        CHECK(editor.selectedModule() == pFirst);

        // dismissed, it goes back to the knob
        pMenu->parameterMenuClosed(0);
        CHECK(knob.hasKeyboardFocus(false));
    }
    SECTION("the mouse resting on another control does not decide whose LFO it is")
    {
        GUI::preferences().setPreviewLFOOnHover(true);
        auto *const pOther(firstKnob(*pSecond));
        REQUIRE(pOther != nullptr);
        auto &other(pOther->widget());

        knob.grabKeyboardFocus();
        other.mouseEnter(eventOver(other, {}, false));
        REQUIRE(editor.displayedControl() == pOther);

        SECTION("by command-L") { pressEditLFO(); }
        SECTION("by the tab key") { editor.lfoDisplay()->enableSwitch().grabKeyboardFocus(); }
        CHECK(onLFOOf(*pKnob));

        // and moving it once there changes nothing
        other.mouseExit(eventOver(other, {}, false));
        other.mouseEnter(eventOver(other, {}, false));
        CHECK(onLFOOf(*pKnob));
        other.mouseExit(eventOver(other, {}, false));
        CHECK(onLFOOf(*pKnob));
    }
}

TEST_CASE("The arrow keys reach both ends of the LFO range, even where they meet",
          "[gui][lfo][accessibility][focus]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto *const pKnob(firstKnob(stripFor(editor, "Freeze")));
    REQUIRE(pKnob != nullptr);
    pKnob->widget().grabKeyboardFocus();
    REQUIRE(editor.lfoDisplay() != nullptr);

    auto &range(editor.lfoDisplay()->range());
    auto const press([&editor](int const code, int const times = 1) {
        for (int count(0); count < times; ++count)
            editor.getPeer()->handleKeyPress(juce::KeyPress(code));
    });
    // the values come back through the LFO's own floats
    auto const same([](double const a, double const b) { return std::abs(a - b) < 0.01; });
    CHECK(range.chosenThumb() == -1);
    range.grabKeyboardFocus();
    CHECK(range.chosenThumb() == 1);

    press(juce::KeyPress::upKey, 4);
    auto const low(range.getMinValue());
    CHECK(low > range.getMinimum());
    CHECK(same(range.getMaxValue(), range.getMaximum()));

    SECTION("the top brought down to the bottom stops there, and goes back up")
    {
        press(juce::KeyPress::rightKey);
        CHECK(range.chosenThumb() == 2);
        press(juce::KeyPress::downKey, 60);
        CHECK(same(range.getMinValue(), low));
        CHECK(same(range.getMaxValue(), low));

        press(juce::KeyPress::upKey, 4);
        CHECK(same(range.getMinValue(), low));
        CHECK(range.getMaxValue() > low + 1);
    }
    SECTION("the bottom brought up to the top leaves the top within reach")
    {
        press(juce::KeyPress::rightKey);
        press(juce::KeyPress::downKey, 4);
        auto const high(range.getMaxValue());
        press(juce::KeyPress::leftKey);
        press(juce::KeyPress::upKey, 60);
        REQUIRE(same(range.getMinValue(), high));

        press(juce::KeyPress::rightKey);
        press(juce::KeyPress::upKey, 2);
        CHECK(same(range.getMinValue(), high));
        CHECK(range.getMaxValue() > high + 1);
    }
}

TEST_CASE("Dragging a knob the LFO owns moves nothing and deselects nothing", "[gui][modules][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    editor.addUserAddedModule(0);
    editor.resyncModuleRack();
    auto *const pModuleUI(editor.regionInSlot(0));
    REQUIRE(pModuleUI != nullptr);

    auto *const pControl(firstKnob(*pModuleUI));
    REQUIRE(pControl != nullptr);
    auto &control(*pControl);
    auto &knob(control.widget());

    // The LFO, on, the way the LFO display's switch sets it.
    control.lfo().parameters().set<Parameters::LFOImpl::Enabled>(true);
    REQUIRE(control.isLFOEnabled());

    auto const valueBefore(control.getValue());

    // The click's own half: ModuleKnob::mouseClickCanGrabFocus is true, so a
    // press on a knob takes the keyboard focus, and taking it is what makes the
    // control the selected one -- which is what puts its LFO on screen.
    knob.grabKeyboardFocus();
    REQUIRE(knob.hasKeyboardFocus(false));
    REQUIRE(editor.activeControl() == &control);

    // The reported case. Against the previous implementation mouseDown disabled
    // the knob, so JUCE handed that focus straight back to the parent and
    // ModuleControlImpl::focusLost's `LE_ASSERT( getWantsKeyboardFocus() )`
    // fired -- SIGINT in a debug build.
    dragKnob(knob);

    // The requirement that disabling was there to meet: the LFO owns this value
    // and the mouse may not move it.
    CHECK(control.getValue() == valueBefore);

    // ...and the three things disabling cost. The control is still live, still
    // focused, and still the selected one -- so its LFO display is still on
    // screen, which is the whole reason for pressing a modulated knob.
    CHECK(knob.isEnabled());
    CHECK(knob.hasKeyboardFocus(false));
    CHECK(editor.activeControl() == &control);
}

TEST_CASE("An LFO switches every gesture that would move the knob under it", "[gui][modules][lfo]")
{
    // \note The other side of the case above, and it is the switches rather than
    // a second drag. Moving an unmodulated knob is what proves the first case
    // blocks something -- but a value only moves through
    // ModuleKnob::valueChanged(), which asserts isMouseOverOrDragging(), and no
    // synthesised event sets that (see the note on eventOver). What can be said
    // without a real mouse is that the three gestures agree with each other: the
    // drag joined the wheel and the double click, which is the whole change.
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    editor.addUserAddedModule(0);
    editor.resyncModuleRack();
    auto *const pModuleUI(editor.regionInSlot(0));
    REQUIRE(pModuleUI != nullptr);

    auto *const pControl(firstKnob(*pModuleUI));
    REQUIRE(pControl != nullptr);
    auto &control(*pControl);
    auto &knob(dynamic_cast<juce::Slider &>(control.widget()));

    REQUIRE(!control.isLFOEnabled());

    // \note Selecting it first: the wheel is off on an unselected knob whatever
    // the LFO says -- moduleControlDeactivated() switches it off so that
    // scrolling the rack does not move whatever it passes over -- and
    // moduleControlActivated() is what asks syncMouseWheelAndLFOState().
    knob.grabKeyboardFocus();
    REQUIRE(editor.activeControl() == &control);

    CHECK(knob.isScrollWheelEnabled());
    CHECK(knob.isDoubleClickReturnEnabled());

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \note The fourth gesture, and it was the odd one out until 16.08.2026.
    /// Pressing a knob hands the mouse over to it -- cursor hidden, movement
    /// unbounded -- and that was asked of the preference alone, not of whether
    /// there was a drag to hand it over *for*. On an LFO'd knob there is not:
    /// `mouseDrag` returns at the top and the value cannot move. So the cursor
    /// went invisible for a gesture that did nothing, and JUCE put it back inside
    /// the knob's bounds on release rather than where the press had been --
    /// which is the jump in issue #82.
    ///
    /// \note The preference is *set* rather than assumed, and put back after.
    /// `GUI::preferences()` is one object for the process, so whether it happens
    /// to be on here depends on which cases ran first -- and the knob answers
    /// `false` when it is off for a reason that has nothing to do with the LFO,
    /// which would leave this passing without testing anything. Asserting it
    /// first caught exactly that: the case passed alone and failed in the full
    /// suite, behind preferencesTests.cpp.
    ///
    ////////////////////////////////////////////////////////////////////////////
    struct HideCursorPreference
    {
        bool const previous{GUI::preferences().hideCursorOnKnobDrag()};
        HideCursorPreference() { GUI::preferences().setHideCursorOnKnobDrag(true); }
        ~HideCursorPreference() { GUI::preferences().setHideCursorOnKnobDrag(previous); }
    } const hideCursor;

    REQUIRE(GUI::preferences().hideCursorOnKnobDrag());
    auto &asKnob(dynamic_cast<GUI::Knob &>(control.widget()));
    CHECK(asKnob.hidesCursorWhileDragging());

    auto const valueBefore(control.getValue());

    control.lfo().parameters().set<Parameters::LFOImpl::Enabled>(true);
    control.lfoStateChanged();

    CHECK(!knob.isScrollWheelEnabled());
    CHECK(!knob.isDoubleClickReturnEnabled());
    CHECK(!asKnob.hidesCursorWhileDragging());
    // ...and the third, which used to be spelt setEnabled( false ) inside
    // mouseDown and is now a return at the top of mouseDrag.
    dragKnob(knob);
    CHECK(control.getValue() == valueBefore);
    CHECK(knob.isEnabled());
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note T3.2. The LFO display and the shared module controls are children of
/// the *editor*, not of the strip, and each holds a raw `ModuleUI *` into one.
/// `detachFrom()` is what drops them before the strip is freed -- and it used to
/// decide by asking the editor which control was *active* and which module was
/// *selected*, rather than asking those two widgets what they were pointing at.
///
///   The two are not the same the moment a control is deactivated: deactivation
/// clears the editor's records and leaves the widgets alive, deliberately, so
/// that moving between controls does not destroy and rebuild them. So a control
/// deselected before its module was removed left both widgets behind, pointing
/// into freed memory, still parented and still painted -- `ModuleKnob::paint`
/// reads `moduleUI().pModule_` straight through the hole.
///
/// \note **Selecting the other strip is what deselects here.** This read
/// `editor.grabKeyboardFocus()` while a focus loss still deselected; it no longer
/// does, and the state has to be reached the way a user reaches it. Selecting
/// another *module* retires the LFO strip without re-pointing it -- the display
/// is disabled and still holds the first strip's control -- which is exactly the
/// mismatch this case is about. \see issue #139.
///
///   This is the 608f0773 bug class over again: a guard keyed on the wrong
/// pointer. An `-fsanitize=address` build reports the paint below as a
/// heap-use-after-free on a freed `ModuleUI`.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("A strip removed after its control was deactivated leaves nothing pointing at it",
          "[gui][modules][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());

    // Two modules, so that removing one leaves a rack to go on painting.
    editor.addUserAddedModule(0);
    editor.addUserAddedModule(0);
    editor.resyncModuleRack();
    auto *const pFirstStrip(editor.regionInSlot(0));
    REQUIRE(pFirstStrip != nullptr);
    REQUIRE(editor.regionInSlot(1) != nullptr);

    // Selecting a control is what builds the LFO display and points the shared
    // controls at this strip.
    auto *const pControl(firstKnob(*pFirstStrip));
    REQUIRE(pControl != nullptr);
    pControl->widget().grabKeyboardFocus();
    REQUIRE(pControl->widget().hasKeyboardFocus(false));
    REQUIRE(editor.activeControl() == pControl);

    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \note And then deselecting it, which is the step that made the old guards
    /// answer no. The editor forgets which control was active; the LFO display
    /// pointing into this strip is only *disabled*, its destruction deferred in
    /// case the user is on their way to another control.
    ///
    ////////////////////////////////////////////////////////////////////////////
    editor.regionInSlot(1)->grabKeyboardFocus();
    REQUIRE(editor.activeControl() == nullptr);
    REQUIRE(editor.selectedModule() == editor.regionInSlot(1));

    // ...and the state this case exists to test, asserted rather than assumed: a
    // widget still pointing into the strip while the editor's records do not. It
    // is what makes the removal below reach the guard at all.
    REQUIRE(editor.lfoDisplay() != nullptr);
    REQUIRE(editor.lfoDisplay()->pointsInto(*pFirstStrip));

    // The strip goes. detachFrom() runs from in here.
    editor.removeModule(*pFirstStrip);
    editor.resyncModuleRack();
    CHECK(editor.regionInSlot(1) == nullptr);

    /// \note And the paint that used to read the freed strip. Into an image
    /// rather than to a screen, which is what makes it something a test can do
    /// at all -- and it reaches the same `paint()` on the same components.
    juce::Image canvas(juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
    {
        juce::Graphics graphics(canvas);
        editor.paintEntireComponent(graphics, true);
    }

    CHECK(editor.regionInSlot(0) != nullptr);
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note The shared controls' own version of the case above, and it crashes
/// rather than reads freed memory. `detachFrom()` destroys them while the
/// keyboard focus is still *inside* them, and JUCE answers a focused component
/// going away by handing the focus to the next thing that will take it -- which,
/// two strips down from the editor, is another `ModuleUI`. That is a synchronous
/// `focusGained` -> `activate()` -> `moduleActivated()`, from inside
/// `std::optional::reset()`.
///
///   And `reset()` destroys the value *before* it clears the engaged flag
/// (libc++ `__optional_destruct_base::reset`), so `sharedModuleControls_` still
/// answers `has_value()` at that moment: `moduleActivated()` takes the else
/// branch, calls `updateForActiveModule()`, and writes `gain_` -- whose
/// `juce::Slider` destructor has already run and nulled its Pimpl.
///
///     0  juce::Slider::Pimpl::setValue
///     1  SharedModuleControls::updateForActiveModule
///     2  SpectrumWorxEditor::moduleActivated
///     3  ModuleUI::focusGained
///     ...
///     8  juce::Component::removeChildComponent
///     9  juce::Component::~Component
///    10  SpectrumWorxEditor::detachFrom
///    11  SpectrumWorxEditor::resyncModuleRack
///
/// \note Two strips, and the *second* one removed: with one strip there is no
/// other `ModuleUI` for the focus to land on and nothing re-enters.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("Removing the strip the shared controls are focused in activates nothing",
          "[gui][modules][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());

    editor.addUserAddedModule(0);
    editor.addUserAddedModule(0);
    editor.resyncModuleRack();
    auto *const pSecondStrip(editor.regionInSlot(1));
    REQUIRE(editor.regionInSlot(0) != nullptr);
    REQUIRE(pSecondStrip != nullptr);

    // Selecting a control in the second strip is what builds the shared controls
    // and points them at it.
    auto *const pControl(firstKnob(*pSecondStrip));
    REQUIRE(pControl != nullptr);
    pControl->widget().grabKeyboardFocus();
    REQUIRE(editor.sharedModuleControlsActive());

    // ...and then the click on Gain, which moves the focus out of the strip and
    // into the shared controls while leaving the strip selected.
    auto *const pShared(sharedControlsUnder(editor));
    REQUIRE(pShared != nullptr);
    auto &gain(sharedGain(*pShared));
    gain.grabKeyboardFocus();
    REQUIRE(gain.hasKeyboardFocus(false));
    REQUIRE(editor.sharedModuleControlsActiveAndFocused());
    REQUIRE(editor.selectedModule() == pSecondStrip);

    // The eject button's path, and the crash.
    editor.removeModule(*pSecondStrip);
    editor.resyncModuleRack();

    CHECK(editor.regionInSlot(1) == nullptr);
    CHECK(editor.regionInSlot(0) != nullptr);

    // Nothing was activated on the way out: the strip that was selected is gone
    // and no other one was made selected in its place.
    CHECK(editor.selectedModule() == nullptr);
    CHECK(editor.activeControl() == nullptr);
    CHECK(!editor.sharedModuleControlsActive());

    /// \note And the rack still paints, which is what the case above pins for
    /// the deactivated-first path.
    juce::Image canvas(juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
    {
        juce::Graphics graphics(canvas);
        editor.paintEntireComponent(graphics, true);
    }
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note Issue #65. A module control has to be selected before it may be
/// changed, and taking the selection used to be the whole of the first press --
/// so a button took two clicks to toggle once and a trigger fired on the second.
/// Both cases below press exactly once.
///
/// \note They need a real window for the same reason the two above do: the
/// selection *is* the keyboard focus, and JUCE will not hand focus to a
/// component with no peer.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("One press on a module button selects it and toggles it", "[gui][modules]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    // TuneWorx, because its twelve semitone toggles are the LED buttons the
    // report was about -- \see the Boolean arm of Detail::WidgetForParameterAux.
    auto &moduleUI(stripFor(editor, "TuneWorx"));

    auto *const pControl(firstControlOfType<GUI::ModuleLEDTextButton>(moduleUI));
    REQUIRE(pControl != nullptr);
    auto &control(*pControl);
    auto &button(control.widget());

    REQUIRE(editor.activeControl() != &control);
    auto const valueBefore(control.getValue());

    clickOnce(button);

    // It selected -- which is what puts the control's LFO on screen...
    CHECK(editor.activeControl() == &control);
    CHECK(button.hasKeyboardFocus(false));
    // ...and it toggled, which is the half that used to need a second press.
    CHECK(control.getValue() != valueBefore);
}

TEST_CASE("One press on a module trigger selects it and fires it", "[gui][modules]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    // Freeze, whose two triggers are "Freeze" and "Melt": a trigger that fires
    // on the second press is one that did nothing when it was pressed.
    auto &moduleUI(stripFor(editor, "Freeze"));

    auto *const pControl(firstControlOfType<GUI::TriggerButton>(moduleUI));
    REQUIRE(pControl != nullptr);
    auto &control(*pControl);
    auto &button(control.widget());

    REQUIRE(editor.activeControl() != &control);
    REQUIRE(control.getValue() == 0);

    /// \note The press alone, with no release: TriggerButton is
    /// `setTriggeredOnMouseDown( true )`, so that is the whole gesture.
    button.mouseDown(eventOver(button, {}, false));

    CHECK(editor.activeControl() == &control);
    CHECK(control.getValue() != 0);
}

TEST_CASE("One press on a module combo box selects it and opens its menu", "[gui][modules]")
{
    ////////////////////////////////////////////////////////////////////////////
    ///
    /// \note The third widget, and the one the first pass at issue #65 missed:
    /// `Detail::WidgetForParameterAux` maps Boolean to an LED, Trigger to a
    /// button and **Enumerated to a combo box**, and only the first two were
    /// fixed. A combo box is the same complaint in a different shape -- the
    /// first press selected the control and swallowed itself, so the menu took
    /// two clicks.
    ///
    /// \note The modal component count rather than a screenshot: the menu is
    /// asynchronous and there is no message loop in a test binary, but the
    /// component is made and entered into a modal state where the menu is shown,
    /// which is the half this case is about.
    ///
    /// \note It read `ComboBox::menuActive()` until 21.08.2026, and the flag is
    /// no longer set because the box no longer drops a bare list of values: both
    /// buttons raise the *parameter's* menu, which is that list plus the LFO
    /// switch, the default and the host's entries. \see
    /// DiscreteParameter::mouseDown() and issue #93. What the case claims has not
    /// moved -- one press, selected and a menu up -- only what answers it.
    ///
    ////////////////////////////////////////////////////////////////////////////
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    // Swappah, whose Target and Swap order are the enumerations the report named.
    auto &moduleUI(stripFor(editor, "Swappah"));

    auto *const pControl(firstControlOfType<GUI::DiscreteParameter>(moduleUI));
    REQUIRE(pControl != nullptr);
    auto &control(*pControl);
    auto &comboBox(dynamic_cast<GUI::ComboBox &>(control.widget()));

    REQUIRE(editor.activeControl() != &control);
    REQUIRE(juce::Component::getNumCurrentlyModalComponents() == 0);

    comboBox.mouseDown(eventOver(comboBox, {}, false));

    // It selected -- which is what puts the control's LFO on screen...
    CHECK(editor.activeControl() == &control);
    // ...and the menu is up, which used to need a second press.
    CHECK(juce::Component::getNumCurrentlyModalComponents() == 1);

    /// \note And it is the parameter's menu rather than a bare list of values.
    /// The parameter menu names the editor as its parent, so that the type-in
    /// field a knob has can take the keyboard; a list of values is a desktop
    /// window of its own. Whose child it is is which menu it is.
    auto *const pMenu(juce::Component::getCurrentlyModalComponent(0));
    REQUIRE(pMenu != nullptr);
    CHECK(static_cast<juce::Component const &>(editor).isParentOf(pMenu));

    /// \note Before the editor goes. Its destructor dismisses menus itself, but
    /// a menu left up here would outlive the case rather than the editor.
    juce::PopupMenu::dismissAllActiveMenus();
}

////////////////////////////////////////////////////////////////////////////////
///
/// Selection is not a gesture
/// --------------------------
///
///   `moduleControlActivated()` opens a host automation gesture and
/// `moduleControlDectivated()` closes one, and both are reached from
/// `ModuleControlImpl::focusGained`/`focusLost` -- so *selecting* a control,
/// which is a local matter of which LFO the strip shows, tells the host a
/// parameter is being edited. Nothing has to be dragged.
///
///   The cost is issue #188: a host with MIDI learn armed takes the first
/// parameter it hears about, and moving the selection from one control to
/// another emits the outgoing control's gesture end *before* the incoming one's
/// begin. So the parameter learned is the one the user selected and walked away
/// from, not the one they then dragged.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("Selecting a control does not tell the host it is being edited",
          "[gui][modules][automation]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    editor.addUserAddedModule(0);
    editor.addUserAddedModule(0);
    editor.resyncModuleRack();

    auto *const pFirstStrip(editor.regionInSlot(0));
    auto *const pSecondStrip(editor.regionInSlot(1));
    REQUIRE(pFirstStrip != nullptr);
    REQUIRE(pSecondStrip != nullptr);

    auto *const pSelected(firstKnob(*pFirstStrip));
    auto *const pDragged(firstKnob(*pSecondStrip));
    REQUIRE(pSelected != nullptr);
    REQUIRE(pDragged != nullptr);

    auto const selectedID(editor.moduleControlID(*pSelected).binaryValue);
    auto const draggedID(editor.moduleControlID(*pDragged).binaryValue);
    REQUIRE(selectedID != draggedID);

    // "Select a knob and dont edit it" -- the press's focus half, which is what
    // makes a control the selected one. \see the note in the first case.
    pSelected->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pSelected);

    // Where the host's Learn is armed: everything before this the host has
    // already heard and acted on, so only what follows can be learned.
    instance.hostEdits().clear();

    // "Drag another knob" -- the reaching for it, which is all the gestures are
    // about: they come from the focus move and not from the drag, and no
    // synthesised drag can move a value anyway. \see the note on eventOver().
    pDragged->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pDragged);

    // "Do we get an event for the first knob" -- the question the issue asks, and
    // no is the only answer a host can use. A knob that was merely selected is
    // not being edited.
    for (auto const &edit : instance.hostEdits())
        CHECK(edit.id != selectedID);

    // ...and the sharper half: nothing at all was said. The mechanism was a
    // gesture pair rather than a value change to self, and both ends of it have
    // gone with the selection that raised them.
    CHECK(instance.hostEdits().empty());
}

////////////////////////////////////////////////////////////////////////////////
///
///   ...and the other half of #188, which is that the gestures are still there.
/// One per edit, where the edit is: the press and the release around a drag, and
/// a bracket of its own around each of the edits that are not one.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("A knob's press and release bracket one host gesture", "[gui][modules][automation]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto &moduleUI(stripFor(editor, "Freeze"));

    auto *const pControl(firstKnob(moduleUI));
    REQUIRE(pControl != nullptr);
    auto &knob(pControl->widget());
    auto const knobID(editor.moduleControlID(*pControl).binaryValue);

    knob.grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);
    instance.hostEdits().clear();

    // \note The press and the release alone. A synthesised drag cannot move a
    // value -- ModuleKnob::valueChanged() asserts isMouseOverOrDragging(), which
    // no hand-built event sets -- and the gesture is not the drag's anyway: JUCE
    // raises startedDragging() from mouseDown and stoppedDragging() from mouseUp.
    clickOnce(knob);

    REQUIRE(instance.hostEdits().size() == 2);
    CHECK(instance.hostEdits()[0].kind == SWTest::HostEdit::Kind::GestureBegin);
    CHECK(instance.hostEdits()[1].kind == SWTest::HostEdit::Kind::GestureEnd);
    CHECK(instance.hostEdits()[0].id == knobID);
    CHECK(instance.hostEdits()[1].id == knobID);
}

/// \note A combo box rather than a knob, because a wheel over a knob would need
/// the value to move and no synthesised event can do that. The path is the same
/// one either way -- publishValue() with no drag holding a gesture open.
TEST_CASE("A wheel notch is a whole gesture of its own", "[gui][modules][automation][combo]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto &moduleUI(stripFor(editor, "Swappah"));

    auto *const pControl(firstControlOfType<GUI::DiscreteParameter>(moduleUI));
    REQUIRE(pControl != nullptr);
    auto &comboBox(dynamic_cast<GUI::ComboBox &>(pControl->widget()));

    comboBox.grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);

    auto const before(comboBox.getValue());
    auto const comboID(editor.moduleControlID(*pControl).binaryValue);
    instance.hostEdits().clear();

    scrollOnce(comboBox, -0.3f);
    REQUIRE(comboBox.getValue() != before); // the notch has to have moved a row

    REQUIRE(instance.hostEdits().size() == 3);
    CHECK(instance.hostEdits()[0].kind == SWTest::HostEdit::Kind::GestureBegin);
    CHECK(instance.hostEdits()[1].kind == SWTest::HostEdit::Kind::Value);
    CHECK(instance.hostEdits()[2].kind == SWTest::HostEdit::Kind::GestureEnd);
    for (auto const &edit : instance.hostEdits())
        CHECK(edit.id == comboID);
}

/// \note No window and no mouse: a value typed into the right button menu is the
/// one edit that reaches a control while the control is *not* selected -- the
/// type-in field has the keyboard. \see ModuleControlBase::publishValue().
TEST_CASE("A value typed into the menu is a whole gesture of its own",
          "[gui][modules][automation][menu]")
{
    SWTest::HostSideJuce const juceIsUp;

    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());
    auto &moduleUI(stripFor(editor, "Freeze"));

    auto *const pControl(firstKnob(moduleUI));
    REQUIRE(pControl != nullptr);
    auto const knobID(editor.moduleControlID(*pControl).binaryValue);

    instance.hostEdits().clear();
    REQUIRE(pControl->setValueFromText(pControl->getValueText()));

    REQUIRE(instance.hostEdits().size() == 3);
    CHECK(instance.hostEdits()[0].kind == SWTest::HostEdit::Kind::GestureBegin);
    CHECK(instance.hostEdits()[1].kind == SWTest::HostEdit::Kind::Value);
    CHECK(instance.hostEdits()[2].kind == SWTest::HostEdit::Kind::GestureEnd);
    for (auto const &edit : instance.hostEdits())
        CHECK(edit.id == knobID);
}

////////////////////////////////////////////////////////////////////////////////
///
/// Losing the keyboard is not losing the selection
/// -----------------------------------------------
///
///   Selection moves when something *takes* it, or when the thing selected is
/// destroyed. Nothing else. A focus loss used to retire the LFO strip on the
/// assumption that the keyboard was on its way to another module control -- but
/// the preset pane, a host's automation panel and another application are all
/// places it goes instead, and each of them wiped the display the user had just
/// set up. \see issue #139, and issue #188 for the half of this that reached the
/// host.
///
////////////////////////////////////////////////////////////////////////////////

/// \brief Two strips of \p effectName, in slots 0 and 1.
std::pair<GUI::ModuleUI *, GUI::ModuleUI *> twoStrips(GUI::SpectrumWorxEditor &editor,
                                                      char const *const effectName)
{
    auto const effect(SWTest::effectByStreamingName(effectName));
    editor.addUserAddedModule(static_cast<std::uint8_t>(effect));
    editor.addUserAddedModule(static_cast<std::uint8_t>(effect));
    editor.resyncModuleRack();
    auto *const pFirst(editor.regionInSlot(0));
    auto *const pSecond(editor.regionInSlot(1));
    REQUIRE(pFirst != nullptr);
    REQUIRE(pSecond != nullptr);
    return {pFirst, pSecond};
}

/// \brief Whether the LFO strip is on screen for \p editor.
///
/// \note Enabled rather than present. Retiring one only disables it and posts a
/// message to drop it, so that moving between controls does not destroy and
/// rebuild -- and a test binary has no message loop to run that post. \see
/// SpectrumWorxEditor::retireLFODisplay().
bool lfoStripIsUp(GUI::SpectrumWorxEditor &editor)
{
    auto *const pDisplay(editor.lfoDisplay());
    return (pDisplay != nullptr) && pDisplay->isEnabled();
}

TEST_CASE("A selected control keeps its LFO strip when the keyboard goes elsewhere",
          "[gui][modules][lfo][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto &moduleUI(stripFor(editor, "Freeze"));

    auto *const pControl(firstKnob(moduleUI));
    REQUIRE(pControl != nullptr);

    pControl->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);
    REQUIRE(lfoStripIsUp(editor));

    // Where the keyboard actually goes: the editor itself stands for every widget
    // that is not a module control -- a preset row, a settings box, the window of
    // another plugin entirely.
    editor.grabKeyboardFocus();
    REQUIRE(!pControl->widget().hasKeyboardFocus(false));

    CHECK(editor.activeControl() == pControl);
    CHECK(lfoStripIsUp(editor));
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note The halo is the same claim as the LFO strip, drawn on the control
/// instead of over the rack: both say "this is the one you are editing". It was
/// keyed on the keyboard focus, which stopped being the selection -- so clicking
/// away left a strip on screen naming a knob that had gone plain, and the two
/// halves of one statement disagreed.
///
/// \note Rendered rather than reasoned about, and pixel for pixel: what the
/// widget *decides* is a boolean this file could read off the control, and what
/// it *draws* is the thing that was wrong. \see knobPaintingTests.cpp, which
/// compares two renders of a painter for the same reason.
///
////////////////////////////////////////////////////////////////////////////////

namespace
{
/// One widget, painted into an image of its own at its own size.
juce::Image renderOf(juce::Component &widget)
{
    juce::Image image(juce::Image::ARGB, widget.getWidth(), widget.getHeight(), true,
                      juce::SoftwareImageType{});
    juce::Graphics graphics(image);
    widget.paintEntireComponent(graphics, false);
    return image;
}

/// \note Both sides are renders of the same widget, so there is no size to check.
bool differ(juce::Image const &a, juce::Image const &b)
{
    for (int y(0); y < a.getHeight(); ++y)
        for (int x(0); x < a.getWidth(); ++x)
            if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
                return true;
    return false;
}
} // anonymous namespace

TEST_CASE("The halo stays on the control whose LFO strip is showing",
          "[gui][modules][lfo][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    // Every shape a module control comes in, because each draws its own halo:
    // three of them ask the control and the fourth is a combo box, which has the
    // question put to it. \see ComboBox::showsAsSelected().
    char const *effect{"Freeze"};
    GUI::ModuleControlBase *(*controlIn)(GUI::ModuleUI &){nullptr};

    SECTION("a knob") { controlIn = firstControlOfType<GUI::ModuleKnob>; }
    SECTION("an LED button")
    {
        effect = "TuneWorx";
        controlIn = firstControlOfType<GUI::ModuleLEDTextButton>;
    }
    SECTION("a trigger") { controlIn = firstControlOfType<GUI::TriggerButton>; }
    SECTION("a combo box")
    {
        effect = "Swappah";
        controlIn = firstControlOfType<GUI::DiscreteParameter>;
    }

    auto &editor(window.editor());
    auto const [pFirstStrip, pSecondStrip](twoStrips(editor, effect));

    auto *const pControl(controlIn(*pFirstStrip));
    auto *const pOther(controlIn(*pSecondStrip));
    REQUIRE(pControl != nullptr);
    REQUIRE(pOther != nullptr);

    pControl->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);
    REQUIRE(lfoStripIsUp(editor));
    auto const selected(renderOf(pControl->widget()));

    // The reported case: the keyboard goes to a preset row or a host's panel, the
    // strip stays up -- and so must the halo.
    editor.grabKeyboardFocus();
    REQUIRE(!pControl->widget().hasKeyboardFocus(false));
    REQUIRE(editor.activeControl() == pControl);
    REQUIRE(lfoStripIsUp(editor));
    CHECK(!differ(selected, renderOf(pControl->widget())));

    // ...and it goes when the selection does, which is what says there is a halo
    // in the first render at all.
    pOther->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pOther);
    CHECK(differ(selected, renderOf(pControl->widget())));
}

TEST_CASE("The shared controls survive the keyboard going elsewhere", "[gui][modules][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto &moduleUI(stripFor(editor, "Freeze"));

    moduleUI.grabKeyboardFocus();
    REQUIRE(editor.selectedModule() == &moduleUI);
    REQUIRE(editor.sharedModuleControlsActive());

    // The reported case: Gain lives here, and learning it in a host's panel means
    // clicking away from the plugin and back.
    editor.grabKeyboardFocus();

    CHECK(editor.selectedModule() == &moduleUI);
    CHECK(editor.sharedModuleControlsActive());
}

TEST_CASE("Selecting a control in another module hands the selection over",
          "[gui][modules][lfo][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto const [pFirstStrip, pSecondStrip](twoStrips(editor, "Freeze"));

    auto *const pFirst(firstKnob(*pFirstStrip));
    auto *const pSecond(firstKnob(*pSecondStrip));
    REQUIRE(pFirst != nullptr);
    REQUIRE(pSecond != nullptr);
    auto &firstKnobWidget(dynamic_cast<juce::Slider &>(pFirst->widget()));

    pFirst->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pFirst);
    REQUIRE(firstKnobWidget.isScrollWheelEnabled());

    pSecond->widget().grabKeyboardFocus();

    CHECK(editor.activeControl() == pSecond);
    CHECK(lfoStripIsUp(editor));

    // \note The half that is not bookkeeping. A control is told it was deselected
    // so that it can turn its wheel off, and nothing else tells it any more --
    // leave this out and scrolling the rack moves whatever it passes over, which
    // is issue #124 back again.
    CHECK(!firstKnobWidget.isScrollWheelEnabled());
}

TEST_CASE("Selecting another module retires the control selection",
          "[gui][modules][lfo][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto const [pFirstStrip, pSecondStrip](twoStrips(editor, "Freeze"));

    auto *const pControl(firstKnob(*pFirstStrip));
    REQUIRE(pControl != nullptr);

    pControl->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);

    // \note The strip's own body rather than one of its controls. The LFO pane
    // would otherwise name the first module while the shared controls and the
    // header name the second.
    pSecondStrip->grabKeyboardFocus();

    CHECK(editor.selectedModule() == pSecondStrip);
    CHECK(editor.activeControl() == nullptr);
    CHECK(!lfoStripIsUp(editor));
}

/// \note What a preset load does to the rack, once per slot -- and the one path
/// that still has to clear a selection, because the thing selected is going away.
/// \see SpectrumWorxEditor::destroyChainGUIs().
TEST_CASE("Dropping the selected module clears both selections", "[gui][modules][lfo][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    auto &moduleUI(stripFor(editor, "Freeze"));

    auto *const pControl(firstKnob(moduleUI));
    REQUIRE(pControl != nullptr);

    pControl->widget().grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);
    REQUIRE(editor.selectedModule() == &moduleUI);
    REQUIRE(editor.sharedModuleControlsActive());

    editor.destroyChainGUIs();

    CHECK(editor.activeControl() == nullptr);
    CHECK(editor.selectedModule() == nullptr);
    CHECK(!editor.sharedModuleControlsActive());
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note The hole the change above opens if nothing is done about it. A control
/// used to be selected only while it held the keyboard, so `mouseExit`'s
/// `reportInactiveControl()` could not reach one the user had clicked -- the
/// `hasDirectFocus()` guard inside answered no. Now a control stays selected
/// after the keyboard has gone to the preset pane, and without a second guard the
/// next sweep of the mouse across it would silently drop the LFO strip.
///
///   The pointer is the right question: it never *selects* a control, so it has
/// no business deselecting one. It was a preference that said so and is now the
/// only behaviour there is. \see issue #139 and issue #210.
///
////////////////////////////////////////////////////////////////////////////////

TEST_CASE("The mouse passing over a clicked control does not deselect it",
          "[gui][modules][lfo][selection]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    // \note A folder of this case's own. The suite points every case at one
    // shared folder, and something in it writes there -- so what this would
    // otherwise see is whatever ran last.
    fs::path const folder(fs::path(SW_TEST_OUTPUT_DIR) / "preferences" / "mouseOverKeepsClicked");
    fs::remove_all(folder);
    GUI::setPreferencesFolder(folder);

    auto &editor(window.editor());
    auto &moduleUI(stripFor(editor, "Freeze"));

    auto *const pControl(firstKnob(moduleUI));
    REQUIRE(pControl != nullptr);
    auto &knob(pControl->widget());

    knob.grabKeyboardFocus();
    REQUIRE(editor.activeControl() == pControl);

    editor.grabKeyboardFocus(); // the preset pane, a host panel, another app
    REQUIRE(editor.activeControl() == pControl);

    // ...and the pointer wanders across the knob on its way somewhere else.
    knob.mouseEnter(eventOver(knob, {}, false));
    knob.mouseExit(eventOver(knob, {}, false));

    CHECK(editor.activeControl() == pControl);
    CHECK(lfoStripIsUp(editor));
}

////////////////////////////////////////////////////////////////////////////////
//
// The settings panel and the keyboard
// -----------------------------------
//
////////////////////////////////////////////////////////////////////////////////
///
///   juce::TabbedComponent brings a newly shown page `toFront( true )`, which
/// walks the keyboard into the first control on it. On the Interface page that
/// is a text box, so opening the page put a blinking caret in a field nobody had
/// asked to type in -- and Return did not let go of it again. \see issue #56.
///
////////////////////////////////////////////////////////////////////////////////

namespace
{
/// \brief The Author box, which is the only juce::TextEditor the settings panel
/// has.
juce::TextEditor &authorBoxOf(GUI::SpectrumWorxEditor &editor)
{
    std::vector<juce::TextEditor *> boxes;
    std::function<void(juce::Component &)> walk([&](juce::Component &parent) {
        for (auto *const pChild : parent.getChildren())
        {
            if (auto *const pBox = dynamic_cast<juce::TextEditor *>(pChild))
                boxes.push_back(pBox);
            walk(*pChild);
        }
    });
    walk(editor);
    REQUIRE(boxes.size() == 1);
    return *boxes.front();
}
} // anonymous namespace

TEST_CASE("Opening a settings page leaves the keyboard on the tab",
          "[gui][settings][accessibility]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    editor.showSettings(GUI::SpectrumWorxEditor::enginePageIndex);
    editor.showSettings(GUI::SpectrumWorxEditor::interfacePageIndex);

    // the caret is the thing: nothing on the page may have the keyboard
    CHECK_FALSE(authorBoxOf(editor).hasKeyboardFocus(false));

    auto *const pFocused(juce::Component::getCurrentlyFocusedComponent());
    REQUIRE(pFocused != nullptr);
    CHECK(dynamic_cast<juce::TabBarButton *>(pFocused) != nullptr);
}

TEST_CASE("Return lets go of the Author box", "[gui][settings][accessibility]")
{
    SWTest::HostSideJuce const juceIsUp;

    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::Instance instance;
    DesktopEditor const window(instance);
    if (!window.tookTheKeyboard())
        SKIP(keyboardRefused);

    auto &editor(window.editor());
    editor.showSettings(GUI::SpectrumWorxEditor::interfacePageIndex);

    auto &author(authorBoxOf(editor));
    author.grabKeyboardFocus();
    REQUIRE(author.hasKeyboardFocus(false));

    /// \note The handler called by hand rather than through a synthesised key:
    /// juce::TextEditor::returnPressed() *posts*, and a test binary has no
    /// message loop to deliver it. \see PresetBrowser::commentChanged() for the
    /// same dodge, and TitledTextBox, which is public for this reason.
    author.setText("Martin Walker", juce::dontSendNotification);
    auto *const pBox(dynamic_cast<GUI::TitledTextBox *>(author.getParentComponent()));
    REQUIRE(pBox != nullptr);
    pBox->returnKeyPressed();

    CHECK_FALSE(author.hasKeyboardFocus(false));
}
