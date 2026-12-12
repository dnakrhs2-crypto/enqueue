#pragma once

#include "app/ProjectHistory.h"
#include "model/CueList.h"
#include "model/ProjectSerializer.h"

#include <functional>

namespace gocue
{

/** The open project: cue list + master plugin state + file / dirty bookkeeping + undo history. */
class ProjectDocument : private CueList::Listener
{
public:
    struct Listener
    {
        virtual ~Listener() = default;
        /** File, name, dirty state or undo history changed (title bar / menu refresh). */
        virtual void documentStateChanged() = 0;
        /** Lists / carts were added, removed, renamed, reconfigured, or another one became active. */
        virtual void containersChanged() {}
        virtual void midiTriggersChanged() {}
        virtual void projectReplaced() {}
        /** Any list's content or playhead changed, independently of the dirty flag. */
        virtual void cueListsChanged() {}
    };

    /** What the document knows about one list / cart besides its cues. */
    struct ContainerInfo
    {
        juce::Uuid id;
        juce::String name;
        bool isCart = false;
        int cartRows = 4, cartCols = 4;
    };

    struct EditOptions
    {
        juce::String coalesceKey;          // non-empty: merge with the previous step of the same key (slider drags)
        bool capturePluginStates = false;  // structural edits: snapshot the live plugin chains too
    };

    ProjectDocument();
    ~ProjectDocument() override;

    CueList cues;   // the *active* list / cart: the table, inspector and GO work on this one
    std::vector<PluginSlotState> masterPlugins;

    //==========================================================================
    // Cue lists and carts. The inactive ones keep their cues (and cursors) aside; switching swaps them into 'cues'.

    int getNumContainers() const noexcept { return (int) containers.size(); }
    int getActiveContainer() const noexcept { return active; }
    /** Read a list by container index without switching the operator's tab. */
    const CueList& listAt (int index) const noexcept { return index == active ? cues : containers[(size_t) index]->list; }
    /** Resolve a saved tab id after a switch or reorder, without activating the tab. */
    CueList* listById (const juce::Uuid& listId) noexcept;
    ContainerInfo getContainerInfo (int index) const;
    bool isActiveCart() const noexcept;
    /** A cart remembers its cursor, but only a list has a standby cue for GO. */
    const Cue* getStandbyCue() const noexcept { return isActiveCart() ? nullptr : cues.getPlayhead(); }
    /** Makes another list / cart the active one (its cues move into 'cues'). Not an undo step by itself. */
    void setActiveContainer (int index);
    /** Appends a list or cart (not activated). Returns its index. */
    int addContainer (const juce::String& name, bool isCart);
    /** Removes a list / cart (the last one cannot go; removing the active one activates its neighbour). */
    bool removeContainer (int index);
    /** Moves the list / cart at 'from' so that it ends up at index 'to' (0 .. count - 1); the others keep their order and
        the active list stays the same list. Returns false, changing nothing, for a bad index or the same place. */
    bool moveContainer (int from, int to);
    void renameContainer (int index, const juce::String& name);
    void setContainerCart (int index, bool isCart, int rows, int cols);
    /** The list a cue lives in (the active one is checked first), or nullptr. 'indexOut' gets the cue's index. */
    CueList* listContaining (const juce::Uuid& id, int* indexOut = nullptr) noexcept;
    const CueList* listContaining (const juce::Uuid& id, int* indexOut = nullptr) const noexcept;
    /** Container index of the list a cue lives in, -1 when unknown. */
    int containerOf (const juce::Uuid& id) const noexcept;
    const Cue* findCueAnywhere (const juce::Uuid& id) const noexcept;
    /** Every list (the active one first), for scans (hotkeys, wall clock). */
    void forEachList (const std::function<void (CueList&)>& fn);
    /** Ids of every cue in a container (the active one included). */
    std::vector<juce::Uuid> cueIdsOf (int container) const;
    /** Project-wide uniqueness: numbers and hotkeys must not repeat across lists / carts. */
    bool isNumberTaken (const juce::String& number, const juce::Uuid& exceptId) const;
    /** Legacy numbers can repeat across tabs. Resolve uniquely on the active tab first, then project-wide. */
    const Cue* findCueByNumber (const juce::String& number, bool* ambiguous = nullptr) const;
    juce::String nextCueNumber (int insertIndex) const;
    bool isHotkeyTaken (const juce::String& hotkey, const juce::Uuid& exceptId) const;
    struct CueMidiTrigger { juce::Uuid id; MidiTrigger trigger; bool armed = true; };
    std::vector<CueMidiTrigger> getMidiTriggers() const;
    juce::Result setMidiTriggers (const juce::Uuid&, MidiTriggers); // rejects new project-wide conflicts; undoable
    /** Called right before the active list is swapped out (commit pending edits). */
    std::function<void()> onBeforeContainerSwitch;
    std::vector<AudioPatch> patches;   // never empty; patches[0] is the default
    WorkspaceSettings settings;

    /** Replaces the settings (not an undo step: like QLab, settings sit outside the undo history). */
    void setSettings (const WorkspaceSettings& newSettings);
    /** Renumbers a cue (in whichever list holds it) and moves it to where the number belongs among its siblings. One undo step. */
    void setCueNumber (const juce::Uuid& id, const juce::String& number);
    /** Replaces the audio patches (not an undo step either). An empty list gets the default patch. */
    void setPatches (std::vector<AudioPatch> newPatches);
    /** Called after setPatches() (the inspector recomputes which cue outputs reach the device). */
    std::function<void()> onPatchesChanged;
    const AudioPatch* findPatch (const juce::Uuid& id) const noexcept;
    /** The cue's patch, falling back to the default patch. */
    const AudioPatch& patchForCue (const Cue& cue) const noexcept;
    /** Number of cue outputs of the cue's patch (the level matrix columns). */
    int cueOutputsFor (const Cue& cue) const noexcept { return patchForCue (cue).numCueOutputs; }

    const juce::File& getFile() const noexcept { return file; }
    bool hasFile() const noexcept { return file != juce::File(); }
    bool isDirty() const noexcept { return dirty; }

    /** File name without extension, or a placeholder for unsaved projects. */
    juce::String getDisplayName() const;
    /** e.g. "Enqueue - show.enqueue*" */
    juce::String getWindowTitle() const;

    void newProject();
    /** Parses a project file without touching this document (validate first, then adopt()). */
    static juce::Result parse (const juce::File& projectFile, Project& out, juce::StringArray* warnings = nullptr);
    /** Replaces the document's content with a parsed project (clears the undo history). */
    void adopt (Project project, const juce::File& projectFile);
    /** parse() + adopt() in one step. */
    juce::Result load (const juce::File& projectFile, juce::StringArray* warnings = nullptr);
    /** @param decorate  optional hook that fills in live state (plugin chains) right before writing. */
    juce::Result save (const juce::File& projectFile, const std::function<void (Project&)>& decorate = {});

    void markDirty();
    void markClean();

    Project toProject() const;

    //==========================================================================
    // Undo / redo

    /** Records an undo step named 'name', then runs 'edit', which changes the model through the normal
        CueList / masterPlugins API. Every user edit must go through here. */
    void perform (const juce::String& name, const std::function<void()>& edit, const EditOptions& options = {});

    bool canUndo() const noexcept { return history.canUndo(); }
    bool canRedo() const noexcept { return history.canRedo(); }
    juce::String getUndoName() const { return history.getUndoName(); }
    juce::String getRedoName() const { return history.getRedoName(); }
    bool undo();
    bool redo();
    ProjectHistory& getHistory() noexcept { return history; }
    bool isEditingChains() const noexcept { return editingChains; }

    /** Adds live state (plugin chain states) to a snapshot; only called for capturePluginStates edits. Set by the app. */
    std::function<void (Project&)> snapshotDecorator;
    /** Called after undo / redo with the restored snapshot and the previous model, so only changed live values are reconciled. */
    std::function<void (const ProjectSnapshot&, const Project&)> onSnapshotRestored;
    /** Millisecond clock used for coalescing; tests inject a fake one. */
    std::function<double()> clock;

    ProjectSnapshot makeSnapshot (bool capturePluginStates) const;
    void restoreSnapshot (const ProjectSnapshot& snapshot);
    /** True throughout undo/redo or project replacement, including structure and cursor notifications.
        Pending inspector input must yield to the restored model during this interval. */
    bool isReplacingModel() const noexcept { return replacingModel; }

    void addListener (Listener* l) { listeners.add (l); }
    void removeListener (Listener* l) { listeners.remove (l); }

private:
    void cueListStructureChanged() override
    {
        if (switching)
            return;

        // a paste, a recording, a drop into the active cart: it stays flat (the flatten notifies again, guarded)
        if (! flattening && isActiveCart())
        {
            const juce::ScopedValueSetter<bool> guard (flattening, true);
            cues.flattenGroups();
        }

        markDirty();
        listeners.call ([] (Listener& l) { l.cueListsChanged(); });
        listeners.call ([] (Listener& l) { l.midiTriggersChanged(); });
    }
    bool flattening = false;
    void cueChanged (int) override { markDirty(); listeners.call ([] (Listener& l) { l.cueListsChanged(); l.midiTriggersChanged(); }); }
    void playheadChanged (int) override { listeners.call ([] (Listener& l) { l.cueListsChanged(); }); }
    void notify();
    void notifyContainers();
    /** Puts 'cues' aside into the active container and takes container 'index' into 'cues'. */
    void swapActive (int index);

    struct Container
    {
        ContainerInfo info;
        CueList list;   // the cues while the container is inactive (empty for the active one)
    };

    std::vector<std::unique_ptr<Container>> containers;   // never empty
    int active = 0;
    bool switching = false;
    bool replacingModel = false;
    bool editingChains = false;

    juce::File file;
    bool dirty = false;
    ProjectHistory history;
    juce::ListenerList<Listener> listeners;
};

} // namespace gocue
