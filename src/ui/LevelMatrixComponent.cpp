#include "ui/ShortcutRouter.h"
#include "ui/LevelMatrixComponent.h"
#include "app/ShortcutKeyInput.h"

#include "ui/UiUtils.h"

#include <cmath>

namespace gocue
{

LevelEdits LevelEdits::between (LevelMatrix before, LevelMatrix after)
{
    // Stored matrices may omit default channels until the first grid edit.
    const int inputs = juce::jmax (before.numInputs(), after.numInputs());
    const int outputs = juce::jmax (before.numOutputs(), after.numOutputs());
    before.resize (inputs, outputs);
    after.resize (inputs, outputs);

    LevelEdits edits;
    for (int o = 0; o < outputs; ++o)
        if (before.outputDb[(size_t) o] != after.outputDb[(size_t) o])
            edits.cells.push_back ({ -1, o, after.outputDb[(size_t) o] });
    for (int i = 0; i < inputs; ++i)
    {
        if (before.inputDb[(size_t) i] != after.inputDb[(size_t) i])
            edits.cells.push_back ({ i, -1, after.inputDb[(size_t) i] });
        for (int o = 0; o < outputs; ++o)
            if (before.crosspointDb[(size_t) i][(size_t) o] != after.crosspointDb[(size_t) i][(size_t) o])
                edits.cells.push_back ({ i, o, after.crosspointDb[(size_t) i][(size_t) o] });
    }
    return edits;
}

void LevelEdits::applyTo (LevelMatrix& live) const
{
    for (const auto& [i, o, db] : cells)
    {
        if (i >= live.numInputs() || o >= live.numOutputs()) continue;
        if (i < 0) live.outputDb[(size_t) o] = db;
        else if (o < 0) live.inputDb[(size_t) i] = db;
        else live.crosspointDb[(size_t) i][(size_t) o] = db;
    }
}

LevelMatrixComponent::LevelMatrixComponent()
{
    ShortcutRouter::setComponentScope (*this, ShortcutScope::levelMatrix);
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (true);
}

LevelMatrixComponent::~LevelMatrixComponent() = default;

void LevelMatrixComponent::setLevels (double newMainDb, const LevelMatrix& newMatrix)
{
    if (dragging || typingEditor != nullptr)
        return;   // the user is editing: keep the local state

    mainDb = newMainDb;
    matrix = newMatrix;
    outputConnected.resize ((size_t) matrix.numOutputs(), true);

    if (selected.isValid() && ! boundsOf (selected).isEmpty())
    {
        // keep the selection if it still exists
    }
    else
    {
        selected = {};
    }

    setSize (getPreferredWidth(), getPreferredHeight());
    repaint();
}

void LevelMatrixComponent::setLabels (const juce::StringArray& inputs, const juce::StringArray& outputs)
{
    inputNames = inputs;
    outputNames = outputs;
    repaint();
}

void LevelMatrixComponent::setOutputConnected (const std::vector<bool>& connected)
{
    outputConnected = connected;
    outputConnected.resize ((size_t) matrix.numOutputs(), true);
    repaint();
}

void LevelMatrixComponent::setLimits (double newMinDb, double newMaxDb)
{
    minDb = juce::jmin (newMinDb, newMaxDb - 1.0);
    maxDb = newMaxDb;
    repaint();
}

void LevelMatrixComponent::setMainVisible (bool visible)
{
    mainVisible = visible;
    repaint();
}

void LevelMatrixComponent::setActiveFlags (const bool* main, const std::vector<char>* inputs, const std::vector<char>* outputs,
                                           const std::vector<std::vector<char>>* crosspoints)
{
    activeMode = main != nullptr;

    if (activeMode)
    {
        mainActive = *main;
        inputActive = inputs != nullptr ? *inputs : std::vector<char>();
        outputActive = outputs != nullptr ? *outputs : std::vector<char>();
        crosspointActive = crosspoints != nullptr ? *crosspoints : std::vector<std::vector<char>>();
    }

    repaint();
}

bool LevelMatrixComponent::isActive (const CellRef& c) const noexcept
{
    if (! activeMode)
        return true;

    switch (c.kind)
    {
        case Kind::main:   return mainActive;
        case Kind::input:  return c.in >= 0 && c.in < (int) inputActive.size() && inputActive[(size_t) c.in] != 0;
        case Kind::output: return c.out >= 0 && c.out < (int) outputActive.size() && outputActive[(size_t) c.out] != 0;
        case Kind::cross:  return c.in >= 0 && c.in < (int) crosspointActive.size() && c.out >= 0
                               && c.out < (int) crosspointActive[(size_t) c.in].size() && crosspointActive[(size_t) c.in][(size_t) c.out] != 0;
        case Kind::none:   break;
    }

    return false;
}

void LevelMatrixComponent::toggleActive (const CellRef& c)
{
    if (! activeMode || ! c.isValid())
        return;

    const bool on = ! isActive (c);

    switch (c.kind)
    {
        case Kind::main:   mainActive = on; break;
        case Kind::input:  if (c.in < (int) inputActive.size()) inputActive[(size_t) c.in] = on ? 1 : 0; break;
        case Kind::output: if (c.out < (int) outputActive.size()) outputActive[(size_t) c.out] = on ? 1 : 0; break;
        case Kind::cross:  if (c.in < (int) crosspointActive.size() && c.out < (int) crosspointActive[(size_t) c.in].size()) crosspointActive[(size_t) c.in][(size_t) c.out] = on ? 1 : 0; break;
        case Kind::none:   break;
    }

    repaint();

    if (onActiveToggled)
        onActiveToggled (c.kind == Kind::main ? 0 : c.kind == Kind::input ? 1 : c.kind == Kind::output ? 2 : 3, c.in, c.out, on);
}

void LevelMatrixComponent::setEdgeLevelsVisible (bool visible)
{
    edgeLevelsVisible = visible;
    repaint();
}

void LevelMatrixComponent::setEditable (bool shouldBeEditable)
{
    editable = shouldBeEditable;

    if (! editable)
    {
        typingEditor.reset();
        dragging = false;
    }

    repaint();
}

int LevelMatrixComponent::getPreferredWidth() const noexcept
{
    return headerWidth + gap + (matrix.numOutputs() + 1) * (cellWidth + gap);
}

int LevelMatrixComponent::getPreferredHeight() const noexcept
{
    return headerHeight + gap + (matrix.numInputs() + 1) * (cellHeight + gap);
}

//==============================================================================
juce::Rectangle<int> LevelMatrixComponent::boundsOf (const CellRef& c) const noexcept
{
    const int x0 = headerWidth + gap;
    const int y0 = headerHeight + gap;

    switch (c.kind)
    {
        case Kind::main:   return { x0, y0, cellWidth, cellHeight };
        case Kind::output: return c.out >= 0 && c.out < matrix.numOutputs() ? juce::Rectangle<int> (x0 + (c.out + 1) * (cellWidth + gap), y0, cellWidth, cellHeight) : juce::Rectangle<int>();
        case Kind::input:  return c.in >= 0 && c.in < matrix.numInputs() ? juce::Rectangle<int> (x0, y0 + (c.in + 1) * (cellHeight + gap), cellWidth, cellHeight) : juce::Rectangle<int>();
        case Kind::cross:  return c.in >= 0 && c.in < matrix.numInputs() && c.out >= 0 && c.out < matrix.numOutputs()
                                  ? juce::Rectangle<int> (x0 + (c.out + 1) * (cellWidth + gap), y0 + (c.in + 1) * (cellHeight + gap), cellWidth, cellHeight)
                                  : juce::Rectangle<int>();
        case Kind::none:   break;
    }

    return {};
}

LevelMatrixComponent::CellRef LevelMatrixComponent::cellAt (juce::Point<int> p) const noexcept
{
    const int x0 = headerWidth + gap;
    const int y0 = headerHeight + gap;

    if (p.x < x0 || p.y < y0)
        return {};

    const int col = (p.x - x0) / (cellWidth + gap);
    const int row = (p.y - y0) / (cellHeight + gap);

    if ((p.x - x0) % (cellWidth + gap) >= cellWidth || (p.y - y0) % (cellHeight + gap) >= cellHeight)
        return {};   // in a gap

    if (col == 0 && row == 0)
        return mainVisible ? CellRef { Kind::main, -1, -1 } : CellRef();

    if (row == 0)
        return edgeLevelsVisible && col - 1 < matrix.numOutputs() ? CellRef { Kind::output, -1, col - 1 } : CellRef();

    if (col == 0)
        return edgeLevelsVisible && row - 1 < matrix.numInputs() ? CellRef { Kind::input, row - 1, -1 } : CellRef();

    if (row - 1 < matrix.numInputs() && col - 1 < matrix.numOutputs())
        return { Kind::cross, row - 1, col - 1 };

    return {};
}

double LevelMatrixComponent::getValue (const CellRef& c) const noexcept
{
    switch (c.kind)
    {
        case Kind::main:   return mainDb;
        case Kind::input:  return matrix.inputDb[(size_t) c.in];
        case Kind::output: return matrix.outputDb[(size_t) c.out];
        case Kind::cross:  return matrix.crosspointDb[(size_t) c.in][(size_t) c.out];
        case Kind::none:   break;
    }

    return 0.0;
}

void LevelMatrixComponent::setValue (const CellRef& c, double db)
{
    switch (c.kind)
    {
        case Kind::main:   mainDb = db; pendingEdits.main = true; return;
        case Kind::input:  matrix.inputDb[(size_t) c.in] = db; break;
        case Kind::output: matrix.outputDb[(size_t) c.out] = db; break;
        case Kind::cross:  matrix.crosspointDb[(size_t) c.in][(size_t) c.out] = db; break;
        case Kind::none:   return;
    }
    pendingEdits.cells.push_back ({ c.in, c.out, db });
}

int LevelMatrixComponent::gangOf (const CellRef& c) const noexcept
{
    switch (c.kind)
    {
        case Kind::main:   return matrix.mainGang;
        case Kind::input:  return matrix.inputGang[(size_t) c.in];
        case Kind::output: return matrix.outputGang[(size_t) c.out];
        case Kind::cross:  return matrix.crosspointGang[(size_t) c.in][(size_t) c.out];
        case Kind::none:   break;
    }

    return 0;
}

void LevelMatrixComponent::setGang (const CellRef& c, int gang) noexcept
{
    switch (c.kind)
    {
        case Kind::main:   matrix.mainGang = gang; break;
        case Kind::input:  matrix.inputGang[(size_t) c.in] = gang; break;
        case Kind::output: matrix.outputGang[(size_t) c.out] = gang; break;
        case Kind::cross:  matrix.crosspointGang[(size_t) c.in][(size_t) c.out] = gang; break;
        case Kind::none:   break;
    }
}

double LevelMatrixComponent::defaultValue (const CellRef& c) const noexcept
{
    return c.kind == Kind::cross ? matrix.defaultCrosspoint (c.in, c.out) : 0.0;
}

double LevelMatrixComponent::clampLevel (double db) const noexcept
{
    if (! std::isfinite (db) || db < minDb)
        return LevelMatrix::silentDb;

    return juce::jlimit (minDb, maxDb, std::round (db * 10.0) / 10.0);
}

void LevelMatrixComponent::forEachCell (const std::function<void (const CellRef&)>& fn) const
{
    if (mainVisible)
        fn ({ Kind::main, -1, -1 });

    if (edgeLevelsVisible)
        for (int o = 0; o < matrix.numOutputs(); ++o)
            fn ({ Kind::output, -1, o });

    for (int i = 0; i < matrix.numInputs(); ++i)
    {
        if (edgeLevelsVisible)
            fn ({ Kind::input, i, -1 });

        for (int o = 0; o < matrix.numOutputs(); ++o)
            fn ({ Kind::cross, i, o });
    }
}

juce::String LevelMatrixComponent::textFor (double db, bool forEditing) const
{
    if (LevelMatrix::isSilent (db) || db < minDb)
        return forEditing ? juce::String() : juce::String::fromUTF8 ("-\xE2\x88\x9E");   // -∞

    const auto text = juce::String (db, 1);
    return forEditing && db > 0.0 ? "+" + text : text;
}

//==============================================================================
void LevelMatrixComponent::paint (juce::Graphics& g)
{
    g.fillAll (Palette::panel);
    g.setFont (Palette::monoFont (Palette::fieldValueSize));

    const int x0 = headerWidth + gap;
    const int y0 = headerHeight + gap;

    // column headers
    for (int o = 0; o < matrix.numOutputs(); ++o)
    {
        const bool connected = o < (int) outputConnected.size() ? outputConnected[(size_t) o] : true;
        const juce::Rectangle<int> r (x0 + (o + 1) * (cellWidth + gap), 0, cellWidth, headerHeight);
        g.setColour (Palette::panel2);
        g.fillRect (r);
        g.setColour (connected ? Palette::muted : Palette::muted.withAlpha (Palette::disabledAlpha));
        const auto name = o < outputNames.size() && outputNames[o].isNotEmpty() ? outputNames[o] : juce::String (o + 1);
        g.drawFittedText (name, r, juce::Justification::centred, 1);

        if (! connected)   // this cue output reaches no device output (Windows Audio: 1-2 only): struck through, "dog ear"
        {
            g.setColour (Palette::fadingOut.withAlpha (0.8f));
            g.drawLine ((float) r.getX() + 10.0f, (float) r.getCentreY(), (float) r.getRight() - 12.0f, (float) r.getCentreY(), 1.5f);
            juce::Path ear;
            ear.addTriangle ((float) r.getRight() - 8.0f, (float) r.getY() + 2.0f, (float) r.getRight() - 1.0f, (float) r.getY() + 2.0f, (float) r.getRight() - 1.0f, (float) r.getY() + 9.0f);
            g.setColour (Palette::fadingOut);
            g.fillPath (ear);
        }
    }

    g.setColour (Palette::dimText);

    if (mainVisible)
    {
        g.setColour (Palette::panel2);
        g.fillRect (0, y0, headerWidth, cellHeight);
        g.setColour (Palette::muted);
        g.drawFittedText (ko ("메인"), juce::Rectangle<int> (0, y0, headerWidth - 4, cellHeight), juce::Justification::centredRight, 1);
    }

    for (int i = 0; i < matrix.numInputs(); ++i)
    {
        const juce::Rectangle<int> r (0, y0 + (i + 1) * (cellHeight + gap), headerWidth - 4, cellHeight);
        g.setColour (Palette::panel2);
        g.fillRect (r.withWidth (headerWidth));
        g.setColour (Palette::muted);
        const auto name = i < inputNames.size() && inputNames[i].isNotEmpty() ? inputNames[i] : ko ("입력 ") + juce::String (i + 1);
        g.drawFittedText (name, r, juce::Justification::centredRight, 1);
    }

    forEachCell ([&] (const CellRef& c)
    {
        const auto r = boundsOf (c);

        if (r.isEmpty())
            return;

        const double value = getValue (c);
        const bool silent = LevelMatrix::isSilent (value) || value < minDb;
        const int gang = gangOf (c);
        const bool litCrosspoint = c.kind == Kind::cross && ! silent && isActive (c);
        juce::Colour fill = litCrosspoint ? Palette::field.overlaidWith (Palette::accent.withAlpha (Palette::crosspointAlpha)) : Palette::field;

        if (! editable)
            fill = fill.withAlpha (Palette::disabledAlpha);

        const bool active = isActive (c);

        if (! active)
            fill = fill.withAlpha (Palette::inactiveCellAlpha);

        // a whole column goes grey when its cue output reaches no device output: the value is kept (it counts
        // again on a wider device) but it does nothing right now. Applied last so nothing lifts it again.
        const bool dead = c.out >= 0 && c.out < (int) outputConnected.size() && ! outputConnected[(size_t) c.out];

        if (dead)
            fill = fill.withAlpha (Palette::deadCellAlpha);

        g.setColour (fill);
        g.fillRect (r);
        g.setColour (Palette::outline);
        g.drawRect (r, 1);
        if (gang > 0)   // keep all eight gang identities without replacing the active crosspoint tint
        {
            g.setColour (Palette::gangColours[(gang - 1) % 8].withAlpha (silent ? Palette::gangSilentAlpha : Palette::gangActiveAlpha));
            g.fillRect (r.getX() + 1, r.getY() + 1, 3, r.getHeight() - 2);
        }

        if (! active)   // hatched: this cell is not part of the fade
        {
            juce::Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (r.reduced (1));
            g.setColour (Palette::dimText.withAlpha (Palette::inactiveCellAlpha));

            for (int hx = r.getX() - r.getHeight(); hx < r.getRight(); hx += 6)
                g.drawLine ((float) hx, (float) r.getBottom(), (float) hx + (float) r.getHeight(), (float) r.getY(), 1.0f);
        }
        else if (activeMode)
        {
            g.setColour (Palette::accent);
            g.fillRect (r.getX() + 2, r.getY() + 2, 4, 4);
        }

        if (c == selected)
        {
            g.setColour (Palette::standby);
            g.drawRect (r.toFloat().reduced (0.5f), Palette::selectionWidth);
        }

        g.setColour (dead ? Palette::dimText.withAlpha (0.35f) : (silent ? Palette::dimText : Palette::text));
        g.setFont (litCrosspoint ? Palette::monoFont (Palette::fieldValueSize).boldened() : Palette::monoFont (Palette::fieldValueSize));
        g.drawFittedText (textFor (value), r.reduced (3, 0), juce::Justification::centred, 1);
    });
}

void LevelMatrixComponent::resized()
{
    if (typingEditor != nullptr)
        typingEditor->setBounds (boundsOf (selected));
}

//==============================================================================
void LevelMatrixComponent::mouseDown (const juce::MouseEvent& e)
{
    if (typingEditor != nullptr)
        commitTyping();

    const auto cell = cellAt (e.getPosition());
    selected = cell;
    repaint();

    if (! cell.isValid() || ! editable)
        return;

    if (e.mods.isPopupMenu())
    {
        showGangMenu (cell);
        return;
    }

    if (activeMode && e.mods.isAltDown())
    {
        if (e.getNumberOfClicks() == 1)   // the second click of a double-click must not toggle it back
            toggleActive (cell);

        return;
    }

    dragCell = cell;
    dragStartValues.clear();
    const int gang = gangOf (cell);

    forEachCell ([&] (const CellRef& c)
    {
        if (c == cell || (gang > 0 && gangOf (c) == gang))
            dragStartValues.push_back ({ c, getValue (c) });
    });

    lastDragDelta = 0.0;
    dragging = false;
}

void LevelMatrixComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragCell.isValid() || ! editable || e.mods.isPopupMenu())
        return;

    const double pixelsPerDb = e.mods.isShiftDown() ? 40.0 : 4.0;
    const double delta = -e.getDistanceFromDragStartY() / pixelsPerDb;

    if (! dragging && std::abs (e.getDistanceFromDragStartY()) < 2)
        return;

    dragging = true;
    applyDelta (delta, false);
}

void LevelMatrixComponent::mouseUp (const juce::MouseEvent&)
{
    if (dragging)
    {
        dragging = false;
        notify (true);
    }

    dragCell = {};
    dragStartValues.clear();
}

void LevelMatrixComponent::forEachInGang (const CellRef& cell, const std::function<void (const CellRef&)>& fn) const
{
    const int gang = gangOf (cell);

    if (gang <= 0)
    {
        fn (cell);
        return;
    }

    forEachCell ([&] (const CellRef& c)
    {
        if (c == cell || gangOf (c) == gang)
            fn (c);
    });
}

void LevelMatrixComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto cell = cellAt (e.getPosition());

    if (! cell.isValid() || ! editable)
        return;

    selected = cell;

    if (activeMode && e.mods.isAltDown())
        return;   // Alt + click already toggled the active state: no level change in this matrix

    const bool unity = e.mods.isAltDown();   // Alt: 0 dB whatever the default (a crosspoint's default may be silence)
    forEachInGang (cell, [this, unity] (const CellRef& c) { setValue (c, unity ? 0.0 : defaultValue (c)); });   // a gang resets together
    repaint();
    notify (true);
}

void LevelMatrixComponent::applyDelta (double deltaDb, bool finished)
{
    for (const auto& [cell, start] : dragStartValues)
    {
        const double base = LevelMatrix::isSilent (start) ? minDb : start;
        double value = base + deltaDb;

        if (LevelMatrix::isSilent (start) && deltaDb <= 0.0)
            value = LevelMatrix::silentDb;   // silence stays silent when dragged down

        setValue (cell, clampLevel (value));
    }

    lastDragDelta = deltaDb;
    repaint();
    notify (finished);
}

bool LevelMatrixComponent::keyPressed (const juce::KeyPress& key)
{
    if (! selected.isValid() || ! editable)
        return false;

    const auto moveTo = [this] (CellRef c)
    {
        if (c.isValid() && ! boundsOf (c).isEmpty())
        {
            selected = c;
            repaint();
        }
    };

    if (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey || key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)
    {
        const int dx = key == juce::KeyPress::leftKey ? -1 : key == juce::KeyPress::rightKey ? 1 : 0;
        const int dy = key == juce::KeyPress::upKey ? -1 : key == juce::KeyPress::downKey ? 1 : 0;

        // grid coordinates: col 0 = main / inputs, row 0 = main / outputs
        int col = selected.kind == Kind::main || selected.kind == Kind::input ? 0 : selected.out + 1;
        int row = selected.kind == Kind::main || selected.kind == Kind::output ? 0 : selected.in + 1;
        col = juce::jlimit (0, matrix.numOutputs(), col + dx);
        row = juce::jlimit (0, matrix.numInputs(), row + dy);

        if (col == 0 && row == 0)
            moveTo (mainVisible ? CellRef { Kind::main, -1, -1 } : selected);
        else if (row == 0)
            moveTo (edgeLevelsVisible ? CellRef { Kind::output, -1, col - 1 } : selected);
        else if (col == 0)
            moveTo (edgeLevelsVisible ? CellRef { Kind::input, row - 1, -1 } : selected);
        else
            moveTo ({ Kind::cross, row - 1, col - 1 });

        return true;
    }

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        forEachInGang (selected, [this] (const CellRef& c) { setValue (c, LevelMatrix::silentDb); });   // a gang mutes together
        repaint();
        notify (true);
        return true;
    }

    if (key == juce::KeyPress::returnKey || key == juce::KeyPress::F2Key)
    {
        beginTyping();
        return true;
    }

    if (ShortcutKeyInput::isLevelMatrixValueKey (key))
    {
        beginTyping (juce::String::charToString (key.getTextCharacter()));
        return true;
    }

    return false;
}

void LevelMatrixComponent::focusLost (FocusChangeType)
{
    if (typingEditor != nullptr && ! typingEditor->hasKeyboardFocus (true))
        commitTyping();
}

void LevelMatrixComponent::beginTyping (const juce::String& initial)
{
    if (! selected.isValid())
        return;

    typingEditor = std::make_unique<juce::TextEditor>();
    typingEditor->setInputRestrictions (8, "0123456789.-+");
    typingEditor->setJustification (juce::Justification::centredRight);
    typingEditor->setFont (Palette::monoFont (Palette::fieldValueSize));
    originalText.reset();
    if (initial.isEmpty())   // F2 / Return edits the displayed value. A typed digit starts a replacement.
        originalText = textFor (getValue (selected), true);

    typingEditor->setText (originalText.value_or (initial), false);
    typingEditor->setCaretPosition (typingEditor->getText().length());
    typingEditor->onReturnKey = [this] { grabKeyboardFocus(); commitTyping(); };
    typingEditor->onEscapeKey = [this]
    {
        typingEditor.reset();
        grabKeyboardFocus();
        if (onTypingCancelled) onTypingCancelled();
    };
    typingEditor->onFocusLost = [this] { commitTyping(); };
    addAndMakeVisible (*typingEditor);
    typingEditor->setBounds (boundsOf (selected));
    typingEditor->grabKeyboardFocus();
}

void LevelMatrixComponent::commitTyping()
{
    if (typingEditor == nullptr)
        return;

    const auto text = typingEditor->getText().trim();
    typingEditor.reset();

    if (originalText && text == *originalText)
    {
        // The display rounds to tenths and the other members of a gang may have different values.
        if (onTypingCancelled) onTypingCancelled();
        return;
    }

    if (! selected.isValid())
        return;

    double value;

    if (text.isEmpty() || text == "-" || text.containsIgnoreCase ("inf"))
        value = LevelMatrix::silentDb;
    else
    {
        value = text.getDoubleValue();

        if (! text.startsWithChar ('-') && ! text.startsWithChar ('+') && value > 0.0)
            value = -value;   // QLab: a bare number in the matrix means below unity
    }

    const double clamped = clampLevel (value);
    forEachInGang (selected, [this, clamped] (const CellRef& c) { setValue (c, clamped); });   // a typed value goes to the whole gang
    repaint();
    notify (true);
}

void LevelMatrixComponent::showGangMenu (const CellRef& cell)
{
    juce::PopupMenu menu;
    const int current = gangOf (cell);
    menu.addItem (100, ko ("갱 없음"), true, current == 0);
    menu.addSeparator();

    for (int g = 1; g <= LevelMatrix::maxGang; ++g)
        menu.addItem (100 + g, ko ("갱 ") + juce::String (g), true, current == g);

    menu.addSeparator();
    menu.addItem (200, ko ("기본값으로 (더블클릭)"));
    menu.addItem (201, ko ("무음 (-\xE2\x88\x9E)"));

    if (activeMode)
    {
        menu.addSeparator();
        menu.addItem (300, isActive (cell) ? ko ("이 칸 비활성 (페이드에서 제외)") : ko ("이 칸 활성 (페이드에 포함)  — Alt+클릭"));
    }

    juce::Component::SafePointer<LevelMatrixComponent> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (localAreaToGlobal (boundsOf (cell))),
                        [safeThis, cell] (int result)
    {
        if (safeThis == nullptr || result == 0)
            return;

        if (result >= 100 && result <= 100 + LevelMatrix::maxGang)
            safeThis->setGang (cell, result - 100);
        else if (result == 200 || result == 201)
            safeThis->forEachInGang (cell, [grid = safeThis.getComponent(), result] (const CellRef& c)
            {
                grid->setValue (c, result == 200 ? grid->defaultValue (c) : LevelMatrix::silentDb);
            });
        else if (result == 300)
        {
            safeThis->toggleActive (cell);
            return;
        }

        safeThis->repaint();
        safeThis->notify (true);
    });
}

void LevelMatrixComponent::notify (bool finished)
{
    if (onChange)
        onChange (mainDb, matrix, finished, pendingEdits);
    pendingEdits.cells.clear();
    pendingEdits.main = false;
}

} // namespace gocue
