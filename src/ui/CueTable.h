#pragma once

#include "app/WaitProgress.h"
#include "app/VolumeCue.h"
#include "audio/AudioEngine.h"
#include "model/CueList.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace gocue
{

/** The cue list table (QLab-style columns): status icons, number, name, file, pre-wait, duration,
    post-wait, continue mode. Multi-selection, a separate playhead marker, quick-edit keys
    (N Q E W C O), inline cell editing, row drag reordering, file drops, a context menu.
    Running cues are tinted (green / yellow paused / orange fading) with a progress bar. */
class CueTable : public juce::Component,
                 private juce::TableListBoxModel,
                 public juce::FileDragAndDropTarget,
                 public juce::DragAndDropTarget,
                 private CueList::Listener
{
public:
    enum ColumnId
    {
        colStatus = 1,
        colNumber,
        colName,
        colFile,
        colPreWait,
        colDuration,
        colPostWait,
        colContinue
    };

    CueTable (CueList& cues, juce::AudioFormatManager& formats, juce::ApplicationCommandManager& commands);
    ~CueTable() override;

    /** Called from a UI timer with the engine's current playback state. */
    void setPlayingCues (std::vector<AudioEngine::PlayingCue> playing, VolumeCue::Badges badges = {});
    /** The waits running now (pre-wait / post-wait / wait cue countdowns, 'nowSeconds' = the controller's clock): the
        pre-wait and post-wait cells count down with a fill, the row is tinted while the cue waits. */
    void setRunningWaits (std::vector<WaitProgress> waits, double nowSeconds);
    /** Show mode: no inline edits, drags or property changes from the table. */
    void setEditable (bool shouldBeEditable);
    bool isEditable() const noexcept { return editable; }
    /** Small / medium / large rows (0..2). */
    void setRowSize (int size);

    /** Invoked with the dropped audio files and the row index they should be inserted at. */
    /** Audio files dropped on the list: inserted at 'insertIndex', or as the last children of the group 'intoGroup' (-1 = none). */
    std::function<void (const juce::StringArray& files, int insertIndex, int intoGroup)> onFilesDropped;
    /** Rows dragged inside the table: move them so the block starts at insertIndex (index before removal). */
    std::function<void (const std::vector<int>& rows, int insertIndex)> onMoveRows;
    /** Rows dropped onto a group row (its middle band): move them into that group as its last children. */
    std::function<void (const std::vector<int>& rows, int groupIndex)> onMoveRowsInto;
    /** An undoable edit of one or more cues. */
    std::function<void (const std::vector<int>& rows, const juce::String& editName, const std::function<void (Cue&)>& mutator)> onEditCues;
    /** A number typed into the 번호 cell: the document renumbers the cue and moves it into numeric order. */
    std::function<void (const juce::Uuid& id, const juce::String& number)> onSetNumber;
    /** Drag diagnostics for the status line: what the table saw (row drag started / files entered / dropped). */
    std::function<void (const juce::String& message)> onStatus;
    /** 'O': edit the notes of a row (in the inspector). */
    std::function<void (int row)> onEditNotes;
    /** 'D': the duration lives in the inspector's time tab. */
    std::function<void (int row)> onEditDuration;
    /** The controller knows which cues have played (for the second colour). */
    std::function<bool (const juce::Uuid& id)> hasPlayed;
    /** The disclosure triangle / Left / Right on a group row. */
    std::function<void (int index, bool collapsed)> onToggleCollapse;
    /** Numbers are unique across every list / cart: the owner checks the whole project (default: this list). */
    std::function<bool (const juce::String& number, const juce::Uuid& exceptId)> isNumberTaken;
    /** A fade / devamp / control target may live in another list: the owner looks it up project-wide (default: this list). */
    std::function<const Cue* (const juce::Uuid& id)> findCue;

    /** Commits a cell edit in progress right now (before the list is swapped for another one). */
    void finishEditing();

    /** Border colour of a group mode (timeline green, playlist orange, start-first blue, random purple). */
    static juce::Colour groupModeColour (GroupMode mode);

    /** Opens the inline editor for a cell (number / name / pre-wait / post-wait). */
    void beginCellEdit (int row, ColumnId column);
    void focusTable();
    /** Fixed table keys from the big view use the existing owner without moving focus on a mere click. */
    bool routeTableKey (const juce::KeyPress& key) { return table.keyPressed (key); }
    void resized() override;
    void paint (juce::Graphics& g) override;
    void paintOverChildren (juce::Graphics& g) override;

private:
    VolumeCue::Badges volumeBadges;
    class CellEditor;

    // TableListBoxModel
    bool mayDragToExternalWindows() const override { return false; }   // an external drag window steals the focus: Esc/Space must stay with the show
    int getNumRows() override;
    void paintRowBackground (juce::Graphics&, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell (juce::Graphics&, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    juce::String getCellTooltip (int rowNumber, int columnId) override;
    void cellClicked (int rowNumber, int columnId, const juce::MouseEvent&) override;
    void cellDoubleClicked (int rowNumber, int columnId, const juce::MouseEvent&) override;
    void selectedRowsChanged (int lastRowSelected) override;
    void backgroundClicked (const juce::MouseEvent&) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rowsToDescribe) override;

    // FileDragAndDropTarget
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    // DragAndDropTarget (rows moved inside the table)
    bool isInterestedInDragSource (const SourceDetails& details) override;
    void itemDragEnter (const SourceDetails& details) override;
    void itemDragMove (const SourceDetails& details) override;
    void itemDragExit (const SourceDetails& details) override;
    void itemDropped (const SourceDetails& details) override;

    // CueList::Listener
    void cueListStructureChanged() override;
    void cueChanged (int index) override;
    void cueSelectionChanged (int index) override;
    void playheadChanged (int index) override;

    const AudioEngine::PlayingCue* findPlaying (const juce::Uuid& id) const;
    const Cue* targetOf (const Cue& cue) const
    {
        const auto id = cue.targetId();
        return id.isNull() ? nullptr : findCue ? findCue (id) : cues.findById (id);
    }
    const WaitProgress* findWait (const juce::Uuid& id, WaitProgress::Kind kind) const;
    /** Any wait of the cue (pre-wait, post-wait or its own wait): the row is tinted. */
    const WaitProgress* anyWait (const juce::Uuid& id) const;
    struct Badge
    {
        juce::String text;
        juce::Colour colour;
        bool filled = false;
    };
    Badge badgeFor (int index) const;
    static juce::String wallClockText (const Cue& cue);
    bool isGroupRunning (int index) const;
    void syncSelectionFromModel();
    /** Rows are the visible cues (collapsed groups hide their subtrees): row <-> model index. */
    void rebuildVisible();
    int modelIndex (int row) const noexcept { return row >= 0 && row < (int) visible.size() ? visible[(size_t) row] : -1; }
    int rowOf (int index) const noexcept;
    int insertionRowForY (int y) const;
    bool handleQuickEditKey (const juce::KeyPress& key);
    void showContextMenu (int row, juce::Point<int> screenPosition);
    void runContextMenuItem (int result, const juce::Uuid& clickedId, const std::vector<juce::Uuid>& ids);
    void showAddMenu (juce::Point<int> screenPosition);
    void addCueItems (juce::PopupMenu& menu);
    /** The group cue under a drag position (its middle band), -1 when the drop goes between rows. */
    int groupAtY (int y) const;
    /** groupAtY for the rows being dragged: -1 as well when the group is one of them or sits inside one of them. */
    int rowDragGroupAtY (int y) const;
    void updateRowDragTarget (int y);
    void cycleContinueMode (int row);
    int insertionIndexForY (int y) const;
    void commitCellEdit (int row, ColumnId column, const juce::String& text);
    void setCellEditRejected (const juce::Uuid& id, ColumnId column, bool rejected);
    std::vector<int> rowsForEdit (int row) const;

    /** juce::ListBox eats Up/Down regardless of modifiers; let Ctrl/Alt combinations reach the command shortcuts,
        and route the quick-edit letters to the owner. */
    struct TableBox : public juce::TableListBox
    {
        std::function<bool (const juce::KeyPress&)> onKey;
        bool keyPressed (const juce::KeyPress& key) override;
    };

    CueList& cues;
    juce::AudioFormatManager& formats;
    juce::ApplicationCommandManager& commands;
    int editGeneration = 0;   // bumps for every cell editor so a stale async commit cannot close a newer one
    TableBox table;
    std::array<int, colContinue + 1> preferredColumnWidths {}, layoutColumnWidths {};
    std::vector<std::pair<juce::Uuid, ColumnId>> rejectedCells;
    std::vector<AudioEngine::PlayingCue> playing;
    std::vector<WaitProgress> waits;
    double waitClock = 0.0;   // the controller clock the waits were read at (their countdowns are drawn against it)
    std::vector<int> visible;
    std::unique_ptr<CellEditor> cellEditor;
    bool dragOver = false;
    int dropGroupIndex = -1;   // a file or row drag hovering a group row: what is dropped joins that group
    std::vector<juce::Uuid> draggedIds;   // the rows a row drag started with (the selection may change under it)
    std::vector<int> draggedIndices() const;
    bool rowDragOver = false;
    int rowDropIndex = -1;
    bool syncingSelection = false;
    bool editable = true;
};

} // namespace gocue
