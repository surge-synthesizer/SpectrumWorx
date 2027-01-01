////////////////////////////////////////////////////////////////////////////////
///
/// accessibilityTests.cpp
/// ----------------------
///
///   What a screen reader is told and what the keyboard does.
///
/// \note Handlers are built off the widget: JUCE only hands one out on a window.
///
/// Copyright (c) 2026 the SpectrumWorx contributors.
/// SPDX-License-Identifier: GPL-3.0-or-later
///
////////////////////////////////////////////////////////////////////////////////
//------------------------------------------------------------------------------
#include "gui/editorHarness.hpp"

// before anything that names SW::Module: the chain downcasts to it
#include "core/modules/moduleDSPAndGUI.hpp"

#include "gui/accessibility/keyboardEdits.hpp"
#include "gui/accessibility/traversal.hpp"
#include "gui/editor/auxiliaryComponents.hpp"
#include "gui/modules/moduleControl.hpp"
#include "gui/modules/moduleUI.hpp"
#include "gui/preset_browser/presetBrowser.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>
//------------------------------------------------------------------------------
namespace
{
//------------------------------------------------------------------------------

using namespace LE;
using namespace LE::SW;
using GUI::ModuleControlBase;
using Editor = GUI::SpectrumWorxEditor;

template <typename Widget> ModuleControlBase *firstControlOfType(GUI::ModuleUI &moduleUI)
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

GUI::ModuleUI &stripWith(Editor &editor, char const *const effect, std::uint8_t const slot = 0)
{
    editor.addUserAddedModule(static_cast<std::uint8_t>(SWTest::effectByStreamingName(effect)));
    editor.resyncModuleRack();
    auto *const pModuleUI(editor.regionInSlot(slot));
    REQUIRE(pModuleUI != nullptr);
    return *pModuleUI;
}

bool hostHeardValueFor(SWTest::Instance const &instance, ParameterID const id)
{
    auto const &edits(instance.hostEdits());
    return std::any_of(edits.begin(), edits.end(), [&](SWTest::HostEdit const &edit) {
        return (edit.kind == SWTest::HostEdit::Kind::Value) && (edit.id == id.binaryValue);
    });
}

juce::KeyPress key(int const code, int const modifiers = 0)
{
    return juce::KeyPress(code, juce::ModifierKeys(modifiers), 0);
}

std::ptrdiff_t positionOf(std::vector<juce::Component *> const &order,
                          juce::Component const &component)
{
    auto const found(std::find(order.begin(), order.end(), &component));
    REQUIRE(found != order.end());
    return found - order.begin();
}

template <typename Widget> Widget *firstDescendantOfType(juce::Component &component)
{
    for (auto *const pChild : component.getChildren())
    {
        if (auto *const pWidget = dynamic_cast<Widget *>(pChild))
            return pWidget;
        if (auto *const pWidget = firstDescendantOfType<Widget>(*pChild))
            return pWidget;
    }
    return nullptr;
}

/// what a screen reader calls the menu that is open
juce::String openMenuName()
{
    auto *const pMenu(juce::Component::getCurrentlyModalComponent());
    REQUIRE(pMenu != nullptr);
    REQUIRE(pMenu->isOnDesktop());
    auto const name(pMenu->getTitle());
    juce::PopupMenu::dismissAllActiveMenus();
    return name;
}

//------------------------------------------------------------------------------
} // anonymous namespace
//------------------------------------------------------------------------------

TEST_CASE("A module knob names itself then its module, and reads its value", "[gui][accessibility]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    stripWith(editor, "Freeze", 0);
    auto &second(stripWith(editor, "Freeze", 1));

    auto *const pControl(firstControlOfType<GUI::ModuleKnob>(second));
    REQUIRE(pControl != nullptr);

    auto const pHandler(pControl->widget().createAccessibilityHandler());
    REQUIRE(pHandler != nullptr);
    CHECK(pHandler->getRole() == juce::AccessibilityRole::slider);
    CHECK(pHandler->getTitle() == juce::String(pControl->name()) + " Module 2");

    auto *const pValue(pHandler->getValueInterface());
    REQUIRE(pValue != nullptr);
    CHECK(pValue->getCurrentValueAsString() == pControl->getValueText());
    CHECK_FALSE(pValue->isReadOnly());

    auto const pStrip(second.createAccessibilityHandler());
    CHECK(pStrip->getRole() == juce::AccessibilityRole::group);
    CHECK(pStrip->getTitle() == "Module 2: " + second.getName());
}

TEST_CASE("A control's spoken name ends with its module", "[gui][accessibility]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    stripWith(editor, "Freeze", 0);
    auto &second(stripWith(editor, "Freeze", 1));
    auto *const pControl(firstControlOfType<GUI::ModuleKnob>(second));
    REQUIRE(pControl != nullptr);
    second.activate();
    pControl->select();
    editor.moduleControlActivated(*pControl, 0.0, 1.0, 0.0);
    REQUIRE(editor.lfoDisplay() != nullptr);

    // everything in the strip, the shared controls and the LFO
    std::vector<juce::Component *> groups{&second, editor.lfoDisplay()};
    auto *const pShared(firstDescendantOfType<GUI::SharedModuleControls>(editor));
    REQUIRE(pShared != nullptr);
    groups.push_back(pShared);

    juce::StringArray spoken;
    for (auto *const pGroup : groups)
    {
        CHECK(pGroup->createAccessibilityHandler()->getTitle().contains("Module 2"));
        for (auto *const pChild : pGroup->getChildren())
            if (dynamic_cast<GUI::ParameterMenu *>(pChild) != nullptr)
                spoken.add(pChild->createAccessibilityHandler()->getTitle());
    }

    INFO(spoken.joinIntoString(", "));
    for (auto const &name : spoken)
    {
        CHECK(name.endsWith(" Module 2"));
        CHECK_FALSE(name.startsWith("Module"));
        CHECK_FALSE(name.contains(" - "));
    }
    for (char const *const name :
         {"Bypass", "Gain", "Wet", "Frequency Range", "LFO Enable", "LFO Period", "LFO Phase",
          "LFO Wave", "LFO Range Min", "LFO sync to notes"})
    {
        INFO(name);
        CHECK(spoken.contains(juce::String(name) + " Module 2"));
    }
    CHECK(spoken.contains(juce::String(pControl->name()) + " Module 2"));

    // while the menus keep the whole of it
    CHECK(pControl->parameterMenuName() == "Module 2 - " + juce::String(pControl->name()));
    CHECK(editor.lfoDisplay()->phase().parameterName() ==
          pControl->parameterMenuName() + " - LFO Phase");
}

TEST_CASE("The arrow keys edit a module knob and the host hears it", "[gui][accessibility]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    auto &strip(stripWith(editor, "Freeze"));
    auto *const pControl(firstControlOfType<GUI::ModuleKnob>(strip));
    REQUIRE(pControl != nullptr);
    pControl->select();

    auto &knob(dynamic_cast<juce::Slider &>(pControl->widget()));
    knob.setValue(knob.getMinimum(), juce::dontSendNotification);
    auto const before(pControl->getValue());
    instance.hostEdits().clear();

    CHECK(pControl->widget().keyPressed(key(juce::KeyPress::upKey)));
    CHECK(pControl->getValue() > before);
    CHECK(hostHeardValueFor(instance, pControl->parameterMenuID()));

    SECTION("home goes to the top of the range")
    {
        CHECK(pControl->widget().keyPressed(key(juce::KeyPress::homeKey)));
        CHECK(knob.getValue() >= knob.getMaximum() - knob.getInterval());
    }
}

TEST_CASE("A knob an LFO drives refuses the keyboard", "[gui][accessibility][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    auto &strip(stripWith(editor, "Freeze"));
    auto *const pControl(firstControlOfType<GUI::ModuleKnob>(strip));
    REQUIRE(pControl != nullptr);
    pControl->select();
    editor.setLFOEnabled(*pControl, true);
    REQUIRE(pControl->isLFOEnabled());

    auto const before(pControl->getValue());
    CHECK(pControl->widget().keyPressed(key(juce::KeyPress::upKey)));
    CHECK(pControl->getValue() == before);

    auto const pHandler(pControl->widget().createAccessibilityHandler());
    CHECK(pHandler->getValueInterface()->isReadOnly());
}

TEST_CASE("The menu keys raise a control's parameter menu, as in Six Sines",
          "[gui][accessibility][menu]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    auto &strip(stripWith(editor, "Freeze"));
    auto *const pControl(firstControlOfType<GUI::ModuleKnob>(strip));
    REQUIRE(pControl != nullptr);

    REQUIRE(juce::Component::getNumCurrentlyModalComponents() == 0);

    SECTION("shift F10")
    {
        CHECK(pControl->widget().keyPressed(
            key(juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier)));
    }
    SECTION("the context menu key")
    {
        CHECK(pControl->widget().keyPressed(key(GUI::Accessibility::contextMenuKeyCode)));
    }

    CHECK(juce::Component::getNumCurrentlyModalComponents() == 1);
    juce::PopupMenu::dismissAllActiveMenus();
}

TEST_CASE("A menu in its own window says which menu it is", "[gui][accessibility][menu]")
{
    if (!SWTest::aWindowCanBeMade())
        SKIP(SWTest::noWindow);

    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor(Editor::PanelPlacement::overlay);
    auto &editor(instance.editor());

    SECTION("a settings combo box")
    {
        editor.showSettings(Editor::interfacePageIndex);
        auto *const pBox(firstDescendantOfType<GUI::TitledComboBox>(editor));
        REQUIRE(pBox != nullptr);
        auto const pHandler(pBox->createAccessibilityHandler());
        CHECK(pHandler->getActions().invoke(juce::AccessibilityActionType::press));
        CHECK(openMenuName() == pHandler->getTitle() + " Menu");
    }
    SECTION("the effect menu")
    {
        editor.showEffectMenuAt(editor.localPointToGlobal(editor.getLocalBounds().getCentre()));
        CHECK(openMenuName() == "Effect Menu");
    }
    SECTION("a submenu of the effect menu")
    {
        editor.showEffectMenuAt(editor.localPointToGlobal(editor.getLocalBounds().getCentre()));
        auto *const pMenu(juce::Component::getCurrentlyModalComponent());
        REQUIRE(pMenu != nullptr);
        for (auto *const pItem : pMenu->getChildren())
        {
            auto const pHandler(pItem->createAccessibilityHandler());
            if (pHandler && pHandler->getActions().invoke(juce::AccessibilityActionType::showMenu))
                break;
        }
        REQUIRE(juce::Component::getCurrentlyModalComponent() != pMenu);
        CHECK(openMenuName() == "Effect Menu");
    }
    SECTION("the sidechain source")
    {
        auto *const pArea(firstDescendantOfType<Editor::SampleArea>(editor));
        REQUIRE(pArea != nullptr);
        auto const pHandler(pArea->createAccessibilityHandler());
        CHECK(pHandler->getActions().invoke(juce::AccessibilityActionType::press));
        CHECK(openMenuName() == "Sidechain Source Menu");
    }
    SECTION("the LFO waveform")
    {
        auto &strip(stripWith(editor, "Freeze"));
        auto *const pControl(firstControlOfType<GUI::ModuleKnob>(strip));
        REQUIRE(pControl != nullptr);
        editor.moduleControlActivated(*pControl, 0.0, 1.0, 0.0);
        REQUIRE(editor.lfoDisplay() != nullptr);
        auto *const pWell(
            firstDescendantOfType<Editor::LFODisplay::WaveformButton>(*editor.lfoDisplay()));
        REQUIRE(pWell != nullptr);
        pWell->setToggleState(!pWell->getToggleState(), juce::sendNotificationSync);
        CHECK(openMenuName() == "LFO Waveform Menu");
    }
}

TEST_CASE("The type-in field in a parameter menu is named after the parameter",
          "[gui][accessibility][menu]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    auto &strip(stripWith(editor, "Freeze"));
    auto *const pControl(firstControlOfType<GUI::ModuleKnob>(strip));
    REQUIRE(pControl != nullptr);
    pControl->widget().keyPressed(key(juce::KeyPress::F10Key, juce::ModifierKeys::shiftModifier));

    auto *const pMenu(juce::Component::getCurrentlyModalComponent());
    REQUIRE(pMenu != nullptr);
    auto *const pField(firstDescendantOfType<juce::TextEditor>(*pMenu));
    REQUIRE(pField != nullptr);
    CHECK(pField->getTitle() == "Module 1 - " + juce::String(pControl->name()));
    juce::PopupMenu::dismissAllActiveMenus();
}

TEST_CASE("An LED's value moves without juce::Button announcing it", "[gui][accessibility][lfo]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    // TuneWorx, whose semitones are LEDs
    auto &strip(stripWith(editor, "TuneWorx"));
    auto *const pControl(firstControlOfType<GUI::ModuleLEDTextButton>(strip));
    REQUIRE(pControl != nullptr);
    auto &button(dynamic_cast<juce::Button &>(pControl->widget()));

    auto const before(pControl->getValue());
    pControl->setValue(before ? 0.0f : 1.0f);

    CHECK(pControl->getValue() != before);
    // juce::Button::setToggleState() is what posts a value change
    CHECK_FALSE(button.getToggleState());

    auto const pHandler(pControl->widget().createAccessibilityHandler());
    CHECK(pHandler->getRole() == juce::AccessibilityRole::toggleButton);
    CHECK(pHandler->getCurrentState().isChecked() == (pControl->getValue() != 0));
}

TEST_CASE("The tab key walks the knobs, then the rack in slot order", "[gui][accessibility]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());

    auto &first(stripWith(editor, "Freeze", 0));
    auto &second(stripWith(editor, "Freeze", 1));

    GUI::Accessibility::Traverser traverser(GUI::Accessibility::Traverser::Purpose::keyboard);
    auto const order(traverser.getAllComponents(&editor));

    auto const &firstKnob(first.effectSpecificParameterControl(0).widget());
    auto const &secondKnob(second.effectSpecificParameterControl(0).widget());

    CHECK(positionOf(order, editor.inKnob()) < positionOf(order, editor.mixKnob()));
    CHECK(positionOf(order, editor.mixKnob()) < positionOf(order, firstKnob));
    CHECK(positionOf(order, firstKnob) < positionOf(order, secondKnob));

    // and a strip that moves takes its controls with it
    editor.applyModuleDrop(0, {Editor::ModuleDrop::swap, 1});
    editor.resyncModuleRack();
    auto const moved(traverser.getAllComponents(&editor));
    CHECK(positionOf(moved, secondKnob) < positionOf(moved, firstKnob));
}

TEST_CASE("The tab key goes into the editor when the editor itself has the keyboard",
          "[gui][accessibility][focus]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor();
    auto &editor(instance.editor());
    stripWith(editor, "Freeze");

    GUI::Accessibility::Traverser traverser(GUI::Accessibility::Traverser::Purpose::keyboard);
    auto const order(traverser.getAllComponents(&editor));
    REQUIRE(order.size() > 1);

    CHECK(traverser.getNextComponent(&editor) == order.front());
    CHECK(traverser.getPreviousComponent(&editor) == order.back());
}

TEST_CASE("The tab key reaches the settings tabs, then the page", "[gui][accessibility][focus]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor(Editor::PanelPlacement::overlay);
    auto &editor(instance.editor());
    editor.showSettings(Editor::aboutPageIndex);

    auto const pTraverser(editor.createKeyboardFocusTraverser());
    auto const order(pTraverser->getAllComponents(&editor));
    REQUIRE(order.size() > 3);
    CHECK(order[0]->getName() == "Engine");
    CHECK(order[1]->getName() == "GUI");
    CHECK(order[2]->getName() == "About");

    // asked of the tab itself, as the tab key does
    CHECK(order[2]->createKeyboardFocusTraverser()->getNextComponent(order[2]) == order[3]);
}

TEST_CASE("Return opens a folder in the preset browser and backspace leaves it",
          "[gui][accessibility][presets]")
{
    SWTest::HostSideJuce const juceIsUp;
    SWTest::Instance instance;
    instance.openEditor(Editor::PanelPlacement::overlay);
    auto &editor(instance.editor());
    editor.showFactoryBank({});

    auto *const pBrowser(editor.presetBrowser());
    REQUIRE(pBrowser != nullptr);

    juce::ListBox *pList(nullptr);
    for (auto *const pChild : pBrowser->getChildren())
        if (auto *const pListBox = dynamic_cast<juce::ListBox *>(pChild))
            pList = pListBox;
    REQUIRE(pList != nullptr);

    auto &model(*pList->getListBoxModel());
    REQUIRE(model.getNumRows() > 0);
    auto const firstBank(model.getNameForRow(0));
    CHECK(firstBank.endsWith(" folder"));

    pList->selectRow(0);
    CHECK(pList->keyPressed(key(juce::KeyPress::returnKey)));
    CHECK(model.getNameForRow(0) != firstBank);

    // juce::ListBox's backspace; the key listener for no selection is out of reach
    model.deleteKeyPressed(pList->getLastRowSelected());
    CHECK(model.getNameForRow(0) == firstBank);
}
