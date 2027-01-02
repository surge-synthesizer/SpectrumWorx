# Accessibility

What a screen reader is told, what the keyboard does, and the one rule the
modulation display must not break. The code is `src/gui/accessibility/`; the
widgets opt in where they are declared.

## Where the answers come from

The skin paints its own controls, so JUCE's handlers know neither a control's
name nor its reading. Every widget that stands for a parameter is already a
`ParameterMenu`, and that is where both come from:

| | Title | Value |
|---|---|---|
| module knob, shared gain and wet | `Gain Module 2` | the parameter's own text |
| editor knob | the host's name for it | as printed on the knob |
| LED, bypass, LFO switch | `ParameterMenu::accessibleName()` | checked / unchecked |
| trigger | the same | none: a press |
| combo box, LFO sync, waveform, sidechain source | the same, or the box's caption | the selected row |
| LFO sliders, frequency range | the same, following the thumb | the parameter's own text |
| module strip | `Module 2: Freeze`, a group | the effect's description |
| header lines, engine information | the painted text, as labels | |

A spoken name ends with the module, `Wet Module 2` or `LFO Phase Module 2`, so what
tells two controls apart comes first. The groups around them are named too (`Module
2: Freeze`, `Selected Module 2: Freeze`, `LFO for Module 2 - Start Frequency`), but
VoiceOver does not say a group on the way in with the tab key, so no control relies
on it. `accessibleName()` is the spoken name and `parameterName()` the menu's
(`Module 2 - Wet`), which heads the parameter menu and names its type-in field. A
host's parameter names are neither of these.

A time of 1000 ms or more reads in seconds, to three places. `timeText.hpp` does
it for the knobs, the LFO and the host alike, and reads either unit back; a bare
number is milliseconds.

A slider's value interface is the **proportion of its travel**, not the value,
so a screen reader's increment is an even step on a skewed range. The text it
reads is still the parameter's.

## Nothing an LFO does is announced

A screen reader re-reads the focused control on every `valueChanged` event, so
a modulated control that announced its sweep would talk over everything.

- An LFO, a host and a preset write widgets through `setValue()` with
  `dontSendNotification`, which posts nothing.
- `juce::Button::setToggleState()` posts whatever it is told, so the module LED
  keeps its own state rather than juce::Button's. Tested by
  `An LED's value moves without juce::Button announcing it`.
- The header lines are labels with no events at all: a screen reader reads them
  when it arrives on them.
- Only an edit made from the keyboard or a screen reader calls
  `Accessibility::announceValueChange()`.

## Keys

The mapping is sst-jucegui's `AccessibilityKeyboardEditSupport`
(`keyboardEdits.hpp`), so they match Six Sines.

| Key | On a slider or knob | On a toggle | On a combo box |
|---|---|---|---|
| Up / Down | a fortieth of the travel | on / off | next / previous row |
| Shift + Up / Down | a four-hundredth | | |
| Cmd + Up / Down | one step of the parameter | | |
| Left / Right | the same as Down / Up; **choose the thumb** on a two-thumbed slider | | previous / next row |
| Home / End | maximum / minimum | on / off | last / first row |
| Delete | default | | |
| Return | | toggle | open the menu |
| Shift + F10, the menu key | the parameter menu | the parameter menu | the parameter menu |
| Shift + Return | the parameter menu, for its type-in field | | |

The LFO range rings the thumb the keys move while the keyboard is on it, and keeps
to that thumb when the two meet.

LFO Sync and the waveform take the combo box's keys. The sync's N, T and D are where
a mouse presses, not controls of their own: the keyboard and a screen reader see
one box, which also has Free.

A trigger fires on Return. A module strip raises the effect menu on the menu
keys. **Cmd + N** anywhere in the editor opens the navigation menu.

The keyboard selects what it lands on, so tabbing from one module towards the gain
or the LFO selects every module on the way. These go straight there:

| Key | From | To |
|---|---|---|
| Return | a module | its gain |
| Cmd + L, or Edit LFO in its menu | a module control, gain, wet or frequency range | its LFO's switch |
| Cmd + L or Escape | an LFO | the control it modulates |
| Escape | gain, wet or frequency range | the module |

Cmd is Ctrl on Windows and Linux. Escape anywhere else is left to the host.

"Hover shows LFO settings", on the GUI page of the settings, is best turned off
when using a screen reader: with it on, the LFO section shows the LFO of whatever
the mouse happens to be resting on. The keyboard arriving in that section ends a
preview, and none starts while it is there, so it always edits the selected
control's LFO.

In the preset list, Return and Right open a folder and Backspace, Delete and
Left go up one (issue #150). Neither deletes a preset; the Delete button does.

## Tab order

`Traverser` is sst-jucegui's `KeyboardTraverser`: a component carries an order,
and its place is the sum of its own and its ancestors'. So a strip that moves
slot carries its controls with it, and anything with no order of its own sorts
with its nearest ordered ancestor. `SpectrumWorxEditor::TabOrder` lays out the
editor:

1. the panel column: the preset list and its buttons, or the settings tabs and
   the page showing
2. input, output and mix
3. the rack, a strip at a time: its controls top to bottom, bypass, remove, and
   the add button in the slot it would fill
4. the header lines (screen reader only)
5. the selected module's gain, wet and frequency range
6. the selected control's LFO
7. the sidechain source and its lock, undo, redo and the panel button

The first time the keyboard reaches the editor it goes on to the first control in
that order, however late the host hands it over. The editor takes it back itself
when what had it is going away, such as a removed module; the tab key then goes to
the first control and Shift + Tab to the last.

A click still never takes the keyboard where it did not before: newly focusable
widgets set `setMouseClickGrabsKeyboardFocus( false )`. The keyboard selecting a
module control is the same selection a click makes.

The same order serves a screen reader at the editor level. A strip, the shared
controls, the LFO strip and the preset browser are focus containers, so VoiceOver
reads each as a group; the tab key walks straight through them.

## The navigation menu and the focus debugger

Cmd + N lists every place the keyboard can go: the panels, the three knobs,
each strip's controls, the selected module's controls, the LFO and the sidechain
source. Its last entry toggles the focus debugger, a red box over whatever has
the keyboard and a line on stdout with its title and traversal order.

## Menu names

A `GUI::PopupMenu` opens as its own desktop window, and a screen reader reads the
window's title. Every `show...()` takes that name ("Zoom Menu", "Effect Menu"),
and `Theme::preparePopupMenuWindow()` sets it. A submenu takes its parent's name,
JUCE not saying which one is opening.

JUCE gives a window with no title `JucePlugin_Name`, which `libs/CMakeLists.txt`
defines; without it the name is "JUCE Application".

The parameter menus and the navigation menu open inside the editor and have no
window to name. The type-in field in a parameter menu is named after the parameter.

## Not done

- The About page's body text has no label; its links are reachable.
- Moving a module from the keyboard.
- A screen reader's increment on a combo box: it opens the menu instead.
- The preset list's key listener is not reachable from a headless test; the
  model's half is.
