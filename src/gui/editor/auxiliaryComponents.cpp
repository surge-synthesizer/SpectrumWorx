////////////////////////////////////////////////////////////////////////////////
///
/// auxiliaryComponents.cpp
/// -----------------------
///
/// Copyright (c) 2011 - 2016. Little Endian Ltd.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#include "auxiliaryComponents.hpp"

#include "core/modules/moduleDSPAndGUI.hpp"
#include "gui/accessibility/traversal.hpp"
#include "spectrumWorxEditor.hpp"

#include "le/math/math.hpp"
#include "le/parameters/parametersUtilities.hpp"
#include "le/parameters/printer.hpp"
#include "le/spectrumworx/effects/baseParameters.hpp"
#include "le/spectrumworx/engine/setup.hpp"
#include "le/utility/parentFromMember.hpp"

namespace LE
{

namespace Parameters
{
class LFOImpl;
}
namespace SW::GUI
{

using Effects::BaseParameters::Bypass;
using Effects::BaseParameters::Gain;
using Effects::BaseParameters::Parameters;
using Effects::BaseParameters::StartFrequency;
using Effects::BaseParameters::StopFrequency;
using Effects::BaseParameters::Wet;

using LE::Parameters::IndexOf;
using LE::Parameters::LFOImpl;

namespace Constants
{
static std::uint8_t const startFrequencyIndex =
    IndexOf<Parameters, StartFrequency>::value - 1 /*Bypass*/;
static std::uint8_t const stopFrequencyIndex =
    IndexOf<Parameters, StopFrequency>::value - 1 /*Bypass*/;
static std::uint8_t const invalidIndex = static_cast<std::uint8_t>(-1);
static std::uint8_t const startFrequencyThumbIndex = 1;
static std::uint8_t const stopFrequencyThumbIndex = 2;
/// \note "No thumb", and -1 rather than invalidIndex: these are thumb indices
/// rather than parameter indices, JUCE spells the absent one -1, and
/// verifyThumbAndParameterIndicies() below switches on -1.
static int const noThumb = -1;
} // namespace Constants

SharedModuleControls::SharedModuleControls(SpectrumWorxEditor &editor)
    : /// \note In order to enable a simple parameter-to-control (index) mapping,
      /// the control widgets must be added to the parent SharedModuleControls
      /// component in the correct order.
      ///                                       (11.02.2014.) (Domagoj Saric)
      gain_(*this, *editor.selectedModule(), 8, 6,
            IndexOf<Parameters, Gain>::value -
                1), //...mrmlj...ModuleControlBase::moduleParameterIndex() excludes bypass...
      wet_(*this, *editor.selectedModule(), 113, 6, IndexOf<Parameters, Wet>::value - 1),
      frequencyRange_(*editor.selectedModule())
{
    gain_.setupForParameter(ModuleKnob::Bipolar, ModuleKnob::smallDiameter, ModuleKnob::Fixed,
                            Gain::discreteValueDistance);
    wet_.setupForParameter(ModuleKnob::Unipolar, ModuleKnob::smallDiameter, ModuleKnob::Fixed,
                           Wet ::discreteValueDistance);

    addToParentAndShow(*this, frequencyRange_);

    setFocusContainerType(FocusContainerType::focusContainer);
    Accessibility::setTraversalOrder(*this, SpectrumWorxEditor::TabOrder::sharedControls);
    Accessibility::setTraversalOrder(gain_, 1);
    Accessibility::setTraversalOrder(wet_, 2);
    Accessibility::setTraversalOrder(frequencyRange_, 3);

    setBounds(116, 120, 174, 119);
    addToParentAndShow(editor.mainArea(), *this);

    updateForEngineSetupChanges(editor.engineSetup());
}

std::unique_ptr<juce::AccessibilityHandler> SharedModuleControls::createAccessibilityHandler()
{
    return Accessibility::makeGroupHandler(*this, [this] {
        auto const *const pModule(editor().selectedModule());
        return pModule ? "Selected " + pModule->accessibleName() : juce::String("Selected Module");
    });
}

void SharedModuleControls::updateForEngineSetupChanges(Engine::Setup const &setup)
{
    frequencyRange_.FrequencyRange::updateForEngineSetupChanges(setup);
    /// \note Gain and Wet are assumed to be non quantized.
    ///                                       (13.02.2014.) (Domagoj Saric)
}

void SharedModuleControls::updateForActiveModule()
{
    LE_ASSERT(editor().selectedModule());

    ModuleUI &moduleUI(*editor().selectedModule());

    gain_.reassignTo(moduleUI);
    wet_.reassignTo(moduleUI);
    frequencyRange_.reassignTo(moduleUI);

    auto const &module(moduleUI.module());

    gain_.ModuleKnob::setValue(module.getBaseParameter(IndexOf<Parameters, Gain>::value));
    wet_.ModuleKnob::setValue(module.getBaseParameter(IndexOf<Parameters, Wet>::value));

    frequencyRange_.setStartValue(
        module.getBaseParameter(IndexOf<Parameters, StartFrequency>::value));
    frequencyRange_.setStopValue(
        module.getBaseParameter(IndexOf<Parameters, StopFrequency>::value));
}

ModuleControlBase &SharedModuleControls::controlForParameter(std::uint8_t const parameterIndex)
{
    using LE::Parameters::IndexOf;
    using namespace Effects::BaseParameters;
    typedef Effects::BaseParameters::Parameters BaseParams;
    switch (parameterIndex)
    {
    case IndexOf<BaseParams, Gain>::value:
        return gain_;
    case IndexOf<BaseParams, Wet>::value:
        return wet_;
    case IndexOf<BaseParams, StartFrequency>::value:
        return frequencyRange_.startControl();
    case IndexOf<BaseParams, StopFrequency>::value:
        return frequencyRange_.stopControl();

    case IndexOf<BaseParams, Bypass>::value:
        LE_UNREACHABLE_CODE();
        LE_DEFAULT_CASE_UNREACHABLE();
    }
}

/// \note Deliberately nothing, and this is the reported case: Gain and Wet live
/// on these controls, so learning one in a host's panel means clicking away from
/// the plugin -- which used to deselect the module and destroy the very knob the
/// user was reaching for. \see ModuleControlImpl::focusLost() and issue #139.
void SharedModuleControls::focusLost(FocusChangeType) {}

void SharedModuleControls::focusOfChildComponentChanged(FocusChangeType const type)
{
    if (!hasFocus())
        SharedModuleControls::focusLost(type);
}

SpectrumWorxEditor &SharedModuleControls::editor()
{
    return Utility::ParentFromOptionalMember<SpectrumWorxEditor, SharedModuleControls,
                                             &SpectrumWorxEditor::sharedModuleControls_, false>()(
        *this);
}

SpectrumWorxEditor const &SharedModuleControls::editor() const
{
    return const_cast<SharedModuleControls &>(*this).editor();
}

SharedModuleControls::FrequencyRange::FrequencyRange(ModuleUI &selectedModule)
    : ModuleControlBase(Constants::invalidIndex, selectedModule),
      parameterIndexForInternalWriteAccess_(Constants::invalidIndex),
      selectedThumb_(Constants::noThumb)
{
    /// \note The removeValueListeners() call that was here went with the fork's
    /// Slider::valueListener(). See the note in the Knob constructor.

    setWantsKeyboardFocus(true);
    FineDrag::keepDragLinear(*this);
    setSliderStyle(juce::Slider::TwoValueHorizontal);
    setTextBoxStyle(juce::Slider::NoTextBox, true, 15, 18);
    setBounds(3, 54, 162, 51);

    // Implementation note:
    //   See the note for the LFODisplay range control in
    // SpectrumWorxEditor.cpp.
    //                                        (07.10.2011.) (Domagoj Saric)
    setRange(StartFrequency::minimum(), StopFrequency::maximum(), 0);
    setStartValue(StartFrequency::minimum());
    setStopValue(StopFrequency ::maximum());
    //...mrmlj...setSkewFactor( ... );
}

void SharedModuleControls::FrequencyRange::setValue(float const value)
{
    LE_ASSERT(canUseWriteAccessIndex());
    switch (parameterIndexForInternalWriteAccess_)
    {
    case Constants::startFrequencyIndex:
        setStartValue(value);
        break;
    case Constants::stopFrequencyIndex:
        setStopValue(value);
        break;
        LE_DEFAULT_CASE_UNREACHABLE();
    }
}

float SharedModuleControls::FrequencyRange::getValue() const
{
    //...mrmlj...see the comment for parameterIndexForInternalWriteAccess_...
    LE_ASSERT(isThisTheGUIThread());
    switch (moduleParameterIndex())
    {
    case Constants::startFrequencyIndex:
        return getStartValue();
    case Constants::stopFrequencyIndex:
        return getStopValue();
        LE_DEFAULT_CASE_UNREACHABLE();
    }
}

void SharedModuleControls::FrequencyRange::updateForEngineSetupChanges(
    Engine::Setup const &engineSetup)
{
    typedef FrequencyRange::param_type value_type;
    value_type const nyquist(engineSetup.sampleRate<value_type>() / 2);
    value_type const intervalForFrequencyKnobs(engineSetup.frequencyRangePerBin<value_type>() /
                                               nyquist);

    using namespace Effects::BaseParameters;
    this->setRange(StartFrequency::minimum(), StartFrequency::maximum(), intervalForFrequencyKnobs);
    this->setSkewFactorFromMidPoint(4000.0f / nyquist);
}

ModuleControlBase &SharedModuleControls::FrequencyRange::selectedControl()
{
    return (selectedThumb_ == Constants::startFrequencyThumbIndex) ? startControl() : stopControl();
}

ModuleControlBase &SharedModuleControls::FrequencyRange::startControl()
{
    parameterIndexForInternalWriteAccess_ = Constants::startFrequencyIndex;
    return *this;
}

ModuleControlBase &SharedModuleControls::FrequencyRange::stopControl()
{
    parameterIndexForInternalWriteAccess_ = Constants::stopFrequencyIndex;
    return *this;
}

// a press chooses its own thumb; the keyboard arrives on the lower one
void SharedModuleControls::FrequencyRange::focusGained(juce::Component::FocusChangeType const cause)
{
    if ((cause != focusChangedByMouseClick) && (selectedThumb_ == Constants::noThumb))
    {
        selectedThumb_ = Constants::startFrequencyThumbIndex;
        repaint();
    }
    reportActiveControl();
}

namespace
{
constexpr char frequencyRangeName[]{"Frequency Range"};
}

juce::String SharedModuleControls::FrequencyRange::accessibleName() const
{
    return editor().moduleParameterAccessibleName(
        module(), (selectedThumb_ == Constants::noThumb) ? frequencyRangeName : name());
}

juce::String SharedModuleControls::FrequencyRange::parameterName() const
{
    if (selectedThumb_ == Constants::noThumb)
        return editor().moduleParameterMenuName(module(), frequencyRangeName);
    return parameterMenuName();
}

// nothing to read with no thumb chosen: the value getters would read Bypass
juce::String SharedModuleControls::FrequencyRange::parameterValueText() const
{
    if (selectedThumb_ == Constants::noThumb)
        return {};
    return getValueText();
}

Accessibility::SliderAccess::Thumb SharedModuleControls::FrequencyRange::keyboardThumb() const
{
    return (selectedThumb_ == Constants::stopFrequencyThumbIndex) ? Thumb::upper : Thumb::lower;
}

void SharedModuleControls::FrequencyRange::chooseKeyboardThumb(Thumb const thumb)
{
    int const chosen((thumb == Thumb::upper) ? Constants::stopFrequencyThumbIndex
                                             : Constants::startFrequencyThumbIndex);
    if (chosen == selectedThumb_)
        return;

    selectedThumb_ = chosen;
    reportActiveControl();
    repaint();
    juce::AccessibilityHandler::postAnnouncement(
        accessibleName() + ", " + parameterValueText(),
        juce::AccessibilityHandler::AnnouncementPriority::medium);
}

void SharedModuleControls::FrequencyRange::applyAccessibleValue(double const value)
{
    if (!parameterEditable() || !pointAtSelectedThumb())
        return;

    if (selectedThumb_ == Constants::startFrequencyThumbIndex)
        juce::Slider::setMinValue(value, juce::dontSendNotification, false);
    else
        juce::Slider::setMaxValue(value, juce::dontSendNotification, false);

    publishValue();
    repaint();
    Accessibility::announceValueChange(*this);
}
/// \note Nothing, for the reason the two knobs beside it give.
void SharedModuleControls::FrequencyRange::focusLost(juce::Component::FocusChangeType) {}

void SharedModuleControls::FrequencyRange::mouseEnter(juce::MouseEvent const &event) noexcept
{
    updateSliderSelection(event);
    juce::Slider::mouseEnter(event);
}

void SharedModuleControls::FrequencyRange::mouseExit(juce::MouseEvent const &event) noexcept
{
    endHover();
    juce::Slider::mouseExit(event);
}

void SharedModuleControls::FrequencyRange::mouseDown(juce::MouseEvent const &event) noexcept
{
    //...mrmlj...LE_ASSERT( hasFocus() == this->isActive() );
    /// \note The thumb first, so that the menu is about the one the press was
    /// nearest rather than the one a hover last left selected.
    notePressAt(event.x);
    verifyThumbAndParameterIndicies();

    if (event.mods.isPopupMenu())
        return showParameterMenu(event);

    fine_.begin(event.position.x);
    juce::Slider::mouseDown(linkThumbsOnAlt(event));
    verifyThumbAndParameterIndicies();
}

/// \note Only the drag needs blocking, and disabling a focused control instead
/// would make JUCE deactivate it. \see ModuleKnob::mouseDown().
void SharedModuleControls::FrequencyRange::mouseDrag(juce::MouseEvent const &event) noexcept
{
    if (event.mods.isPopupMenu())
        return;
    if ((selectedThumb_ != Constants::noThumb) && lfo().enabled())
        return;
    juce::Slider::mouseDrag(refinedDrag(fine_, event));
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note Guarded on the LFO exactly as mouseDrag() above is, and on a thumb
/// being selected for the same reason: with neither there is no parameter for a
/// gesture to be about.
///
/// \note The end asks the control rather than repeating the test. Whether the
/// LFO owns this parameter is a question that can change while the mouse is
/// down -- the right button menu's switch is one way -- and what has to balance
/// is the gesture that was actually opened.
///
////////////////////////////////////////////////////////////////////////////////

void SharedModuleControls::FrequencyRange::startedDragging() noexcept
{
    if ((selectedThumb_ != Constants::noThumb) && !lfo().enabled())
        beginGesture();
}

void SharedModuleControls::FrequencyRange::stoppedDragging() noexcept
{
    if (gestureIsOpen())
        endGesture();
}

void SharedModuleControls::FrequencyRange::mouseMove(juce::MouseEvent const &event) noexcept
{
    updateSliderSelection(event);
    juce::Slider::mouseMove(event);
}

void SharedModuleControls::FrequencyRange::paint(juce::Graphics &g)
{
    juce::Slider::paint(g);
    g.setFont(DrawableText::defaultFont());
    g.setColour(ColourMap::getColour(ColourMap::Text));
    g.drawSingleLineText("Frequency Range", 17, 48);
}

void SharedModuleControls::FrequencyRange::valueChanged() noexcept
{
    LE_ASSERT(editor().selectedModule());
    LE_ASSERT(&this->module() == &editor().selectedModule()->module());
    /// \note juce::Slider might have updated the active thumb within its
    /// juce::Slider::mouseDown() handler before calling valueChanged().
    ///                                       (12.02.2014.) (Domagoj Saric)
    if (this->moduleParameterIndex() != thumbToParameterIndex())
        reportActiveControl();
    verifyThumbAndParameterIndicies();

    moduleParameterChanged();
}

/// \note The control's own module, which is what this always returned. It read
/// it out of `editor().selectedModule()` first and then asserted the two were the
/// same -- so a shipped build dereferenced a pointer that is null whenever
/// nothing is selected, to obtain something it already had. `pointsInto()`'s note
/// says when that is: the editor forgets what is selected before the strip goes.
LFOImpl &SharedModuleControls::FrequencyRange::lfo()
{
    auto &controlModule(this->module());
    LE_ASSERT(editor().selectedModule() == nullptr ||
              (&editor().selectedModule()->module() == &controlModule));
    return controlModule.baseLFO(activeParameterIndex());
}

bool SharedModuleControls::FrequencyRange::pointAtSelectedThumb()
{
    LE_ASSERT(&parent().editor() == &this->editor());

    std::uint8_t const currentParameterIndex(moduleParameterIndex());
    std::uint8_t newParameterIndex;
    char const *pName;
    switch (selectedThumb_)
    {
        using namespace Constants;
        using LE::Parameters::Name;
    case startFrequencyThumbIndex:
        newParameterIndex = startFrequencyIndex;
        pName = Name<StartFrequency>::string_;
        break;
    case stopFrequencyThumbIndex:
        newParameterIndex = stopFrequencyIndex;
        pName = Name<StopFrequency>::string_;
        break;
    default:
        return false;
    }

    if ((editor().activeControl() == this) && (currentParameterIndex != newParameterIndex))
    {
        /// \note DIRTY HACK:
        /// If FrequencyRange is already the active control widget
        /// ModuleControlBase::reportActiveControl() will skip activation even
        /// if FrequencyRange has internally changed the parameter it maps to.
        /// As a quick workaround we clear the active control in order to force
        /// reactivation (and updating of the editor window).
        ///                                   (12.02.2014.) (Domagoj Saric)
        clearActiveControl();
    }

    reassignTo(newParameterIndex);
    setName(pName);
    /// \note The reassignment stands whether or not the selection moved; it used
    /// to be put back, which left a chosen thumb standing for no parameter and
    /// every answer reading parameterInfo( 0 ) -- Bypass. \see issue #203.
    //...mrmlj...resetting the name should not be necessary
    return true;
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note **Whether the keyboard is here decides, except when this widget already
/// holds the selection.** The hack above has just handed it back so that the
/// reassigned parameter can take it, and it is this widget's either way: what
/// moved is which of its two parameters the user is on, and a control that has to
/// re-announce that cannot be made to lose the selection by it. Asking the
/// keyboard there would, the pointer reaching the far thumb long after the
/// keyboard has gone elsewhere -- and `pActiveControl_` left null with the LFO
/// strip still up is a state `displayedControl()` has no answer for.
///
////////////////////////////////////////////////////////////////////////////////

void SharedModuleControls::FrequencyRange::reportActiveControl()
{
    bool const ours(editor().activeControl() == this);
    if (!pointAtSelectedThumb())
        return;

    if (ours)
        activateControl(StartFrequency::minimum(), StartFrequency::maximum(), 0);
    else
        ModuleControlBase::reportActiveControl(StartFrequency::minimum(), StartFrequency::maximum(),
                                               0);
}

/// \note The click's own step with the keyboard left out, as it is for every
/// other control -- \see ModuleControlImpl::select(). What tools/show-ui and a
/// headless case have instead of a press.
void SharedModuleControls::FrequencyRange::select()
{
    if (pointAtSelectedThumb())
        activateControl(StartFrequency::minimum(), StartFrequency::maximum(), 0);
}

/// \note A press chooses a thumb where a hover only marks one, and it chooses
/// under the pointer's feet: the menu is about the thumb the press landed on
/// rather than the one a sweep across the widget last left marked. \see
/// issue #203.
void SharedModuleControls::FrequencyRange::notePressAt(int const position)
{
    int const thumb(thumbNearest(position));
    bool const thumbChanged(thumb != selectedThumb_);
    selectedThumb_ = thumb;
    reportActiveControl();
    if (thumbChanged)
        repaint();
}

void SharedModuleControls::FrequencyRange::reportInactiveControl()
{
    if (ModuleControlBase::reportInactiveControl())
    {
        using Constants::invalidIndex;
        selectedThumb_ = Constants::noThumb;
        reassignTo(invalidIndex);
        parameterIndexForInternalWriteAccess_ = invalidIndex;
    }
}

std::uint8_t SharedModuleControls::FrequencyRange::activeParameterIndex() const
{
    verifyThumbAndParameterIndicies();
    std::uint8_t const indexFromControl(this->moduleParameterIndex());
    LE_ASSERT(thumbToParameterIndex() == indexFromControl);
    return indexFromControl;
}

////////////////////////////////////////////////////////////////////////////////
///
/// \brief Marks the thumb the pointer is nearest, and lends it the LFO strip.
///
///   Neither half is a selection. This used to decline to choose a thumb at all
/// while any other control was selected -- which is the whole of issue #220: the
/// frequency range was the one module control a hover did nothing to, so seeing
/// either frequency's LFO meant giving up whatever knob you had clicked. A thumb
/// is offered whatever else is selected now, and the selection is
/// reportActiveControl()'s question rather than this one's.
///
/// \note The hover is handed back and taken again when the thumb moves, rather
/// than merely repainted. It is the same shape as the DIRTY HACK above and the
/// same reason for it: the editor's preview keys on a *control*, and one control
/// standing for two parameters has to give the strip back before it can be lent
/// the other thumb. \see SpectrumWorxEditor::moduleControlHovered().
///
////////////////////////////////////////////////////////////////////////////////

void SharedModuleControls::FrequencyRange::updateSliderSelection(juce::MouseEvent const &event)
{
    if (int const thumb(thumbNearest(event.x)); thumb != selectedThumb_)
    {
        mouseLeft();
        selectedThumb_ = thumb;
        reportActiveControl();
        repaint();
    }

    mouseEntered(StartFrequency::minimum(), StartFrequency::maximum(), 0);
}

////////////////////////////////////////////////////////////////////////////////
///
/// \note **A marked thumb does not outlive the pointer that marked it.** What
/// the menu is about, what the header reads and which bead wears the halo are all
/// the chosen thumb, and none of the three has an answer once the pointer has
/// gone. A thumb a *press* chose is the exception and keeps both: the slider is
/// then the selected control and the strip is still showing it.
///
////////////////////////////////////////////////////////////////////////////////

void SharedModuleControls::FrequencyRange::endHover()
{
    mouseLeft();

    if (selectedThumb_ == Constants::noThumb)
        return; // nothing marked to unmark

    /// \note A drag holds its thumb too, and it has to: unmarking one leaves the
    /// slider standing for no parameter, and `valueChanged()` would then publish
    /// the edit as the module's Bypass -- issue #203's shape. JUCE does not
    /// re-ask what is under the pointer while a button is down, so this is the
    /// invariant written down rather than a case that has been seen. \see
    /// MouseInputSourceImpl::setPointerState().
    if (isActive() || (getThumbBeingDragged() != Constants::noThumb))
        return;

    // both together: no thumb chosen means no parameter stood for
    selectedThumb_ = Constants::noThumb;
    reassignTo(Constants::invalidIndex);
    repaint();
}

int SharedModuleControls::FrequencyRange::thumbNearest(int const position) const
{
    unsigned int const startPosDistance(
        Math::abs(Math::convert<int>(getPositionOfValue(getMinValue())) - position));
    unsigned int const stopPosDistance(
        Math::abs(Math::convert<int>(getPositionOfValue(getMaxValue())) - position));

    using namespace Constants;
    return (startPosDistance < stopPosDistance) ? startFrequencyThumbIndex
                                                : stopFrequencyThumbIndex;
}

std::uint8_t SharedModuleControls::FrequencyRange::thumbToParameterIndex() const
{
    return static_cast<std::uint8_t>(selectedThumb_ - 1 + Constants::startFrequencyIndex);
}

void SharedModuleControls::FrequencyRange::verifyThumbAndParameterIndicies() const
{
#ifndef NDEBUG
    std::uint8_t expectedParameterIndex;
    switch (selectedThumb_)
    {
    case +1:
        expectedParameterIndex = Constants::startFrequencyIndex;
        break;
    case +2:
        expectedParameterIndex = Constants::stopFrequencyIndex;
        break;
    case -1:
        expectedParameterIndex = Constants::invalidIndex;
        break;
        LE_DEFAULT_CASE_UNREACHABLE();
    }
    std::uint8_t const actualParameterIndex(this->moduleParameterIndex());
    LE_ASSERT_MSG(expectedParameterIndex == actualParameterIndex,
                  "Thumb and parameter indicies out of sync.");
#endif // NDEBUG
}

/// \note `!isThisTheGUIThread() ||` stood in front of this, and it is what the
/// old model looked like written down as a condition: "somebody other than the
/// interface is writing this widget, so the write is one of ours". That somebody
/// was the audio thread, driving a two-thumbed range slider from inside
/// `preProcess()`. Nothing but the interface writes a widget now, so the term is
/// dead -- and it was never a check, it was a description.
///
///   What is left is the honest half: a preset load pushes values into the
/// controls, and that is when a write without a mouse behind it is expected.
bool SharedModuleControls::FrequencyRange::canUseWriteAccessIndex() const
{
    LE_ASSERT(isThisTheGUIThread());
    //...mrmlj...see the comment for parameterIndexForInternalWriteAccess_...
    return editor().presetLoadingInProgress() &&
           (parameterIndexForInternalWriteAccess_ != Constants::invalidIndex);
}

SharedModuleControls &SharedModuleControls::FrequencyRange::parent()
{
    return Utility::ParentFromMember<SharedModuleControls, FrequencyRange,
                                     &SharedModuleControls::frequencyRange_>()(*this);
}

} // namespace SW::GUI

} // namespace LE
