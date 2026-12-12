#include "LiveMixI18nShots.h"
#include "LiveMixCollabTestHelpers.h"
#include "livemix017/r5/RecorderChecks.h"
#include "ui/PluginManagerWindow.h"
#include "ui/PluginScanListComponent.h"
#include "ui/CollabWindow.h"
#include "ui/BackupDialog.h"
#include "BackupServer.h"
#include "PluginPreset.h"
#include "ui/Widgets.h"

// LiveMixI18nShotsBackup.cpp's isolated build of the production dialog. Exercise
// its actual login callback, close handler and settings, without a network or
// Windows credential store. Only the two external boundaries are stand-ins.
namespace gocue::audit1212_backup
{
using namespace gocue::livemix;
namespace Palette = gocue::livemix::Palette;

struct LiveMixSettings : livemix::LiveMixSettings
{
    using livemix::LiveMixSettings::LiveMixSettings;
    juce::String saved;
    juce::String getBackupPassword() const { return saved; }
    void setBackupPassword (const juce::String& value) { saved = value; }
};

struct WebDavBackup : livemix::WebDavBackup
{
    int logins = 0;
    bool waitForReply = false;
    std::function<void()> pending;
    juce::Result signIn (const Target& request, SignInDone reply)
    {
        const bool ok = request.accountId == "auditor" && request.accountPassword == "demo-only";
        if (ok) ++logins;
        const auto completeSignIn = [reply, ok] { reply (ok, ok ? "OK" : "Denied", {}, false); };
        if (waitForReply) pending = completeSignIn;
        else juce::MessageManager::callAsync (completeSignIn);
        return juce::Result::ok();
    }
};

namespace BackupServer
{
bool isConfigured() { return true; }
WebDavBackup::Target target (const juce::String& id, const juce::String& password)
{
    WebDavBackup::Target t;
    t.baseUrl = "https://example.invalid";
    t.share = "/audit";
    t.accountId = id;
    t.accountPassword = password;
    return t;
}
}
namespace BackupDialog
{
using Callbacks = livemix::BackupDialog::Callbacks;
using livemix::BackupDialog::fileColumnText;
void show (MixDocument&, LiveMixSettings&, WebDavBackup&, juce::Component*, Callbacks);
void closeIfOpen();
}
}
#define livemix audit1212_backup
#include "../livemix/src/ui/BackupDialog.cpp"
#undef livemix

#include "PluginRuntimeTestSupport.h"   // includes windows.h
#include <winioctl.h>

namespace gocue::tests
{
namespace
{
using namespace livemix;
namespace rc = livemix::recording::checks;

template <typename T>
T& child (juce::Component& root, const juce::String& text = {})
{
    auto* found = i18nshots::findComponent (root, [&] (juce::Component& c)
    {
        if (! dynamic_cast<T*> (&c)) return false;
        auto* button = dynamic_cast<juce::Button*> (&c);
        return text.isEmpty() || (button && button->getButtonText() == text);
    });
    if (auto* typed = dynamic_cast<T*> (found)) return *typed;
    throw std::runtime_error ("Missing control " + text.toStdString());
}

void click (juce::Button& button)
{
    if (! button.isEnabled() || ! button.isVisible()) throw std::runtime_error ("Unavailable " + button.getButtonText().toStdString());
    button.triggerClick();
    i18nshots::dispatch();
}

// Params is built next to Shell by tests/CMakeLists.txt. It exposes one real
// effect (Drive defaults to half gain), while Shell exposes Alpha/Beta/Gamma.
juce::File singleEffect()
{
    return juce::File (LM_VST3_SHELL).getSiblingFile ("LiveMix Test Params.vst3");
}

struct Plugins
{
    runtime::Fixture files;
    LiveMixSettings settings { files.root.getChildFile ("settings") };
    MixEngine engine { "Local\\LiveMix.AuditL24v." + juce::Uuid().toString() };
    PluginHost& host = engine.getPluginHost();
    MixDocument document { engine };
    std::unique_ptr<livemix::PluginManagerWindow> window;
    rc::Result& check;
    const juce::File state = files.root.getChildFile ("scan-state");

    explicit Plugins (rc::Result& r) : check (r)
    {
        host.onKnownPluginsChanged = [this] { settings.setPluginList (host.createKnownPluginsXml().get()); };
        engine.prepare (48000, 256);
        document.applyToEngine();
    }

    juce::File install (const juce::File& source, const juce::String& folder)
    {
        const auto target = files.root.getChildFile (folder).getChildFile (source.getFileName());
        check.require (source.copyDirectoryTo (target), "Copy test VST3 to " + folder.toStdString());
        return target;
    }

    juce::Component& content() { return *window->getContentComponent(); }

    // The real window, folder chooser and worker, as in PluginRuntimeHintTests.
    void start (const juce::File& folder)
    {
        if (! window)
        {
            PluginRuntimeHint::Options options;
            options.runtimeCheck = files.options;
            options.scanStateDirectory = state;
            options.scanExecutable = juce::File (LM_SCAN_WORKER_EXE);
            window = std::make_unique<livemix::PluginManagerWindow> (host, settings, files.root.getChildFile ("presets"), options);
        }
        window->open();
        click (child<juce::Button> (content(), tr ("VST3 스캔")));
        auto* chooser = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
        auto* paths = chooser ? dynamic_cast<juce::FileSearchPathListComponent*> (chooser->getCustomComponent (0)) : nullptr;
        check.require (paths && folder.isAChildOf (files.root) && folder.isDirectory(), "Choose an isolated VST3 directory");
        paths->setPath (juce::FileSearchPath (folder.getFullPathName()));
        chooser->exitModalState (1);   // Scan
        i18nshots::dispatch();
    }

    juce::String finish()
    {
        auto& scanner = child<PluginScanListComponent> (content());
        check.require (runtime::pumpUntil ([&] { return ! scanner.isScanning(); }, 20000), "Scan finished");
        juce::String warning;
        i18nshots::dispatch();
        if (auto* alert = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent()))
        {
            warning = alert->getDescription();
            alert->exitModalState (0);
            i18nshots::dispatch();
        }
        return warning;
    }

    void scan (const juce::File& bundle)
    {
        start (bundle.getParentDirectory());
        const auto warning = finish();
        check.require (warning.isEmpty(), "Unexpected scan warning " + warning.toStdString());
    }

    PluginChain& chain()
    {
        auto* c = engine.getChannelChain (document.getSession().channels.at (0).id);
        if (! c) throw std::runtime_error ("Missing mic chain");
        return *c;
    }

    float peak()
    {
        juce::AudioBuffer<float> in (1, 256), out (2, 256);
        juce::FloatVectorOperations::fill (in.getWritePointer (0), 0.5f, 256);
        for (int i = 0; i < 20; ++i)
            engine.renderBlock (in.getArrayOfReadPointers(), 1, out.getArrayOfWritePointers(), 2, 256);
        return out.getMagnitude (0, 256);
    }
};

void movedEffect (rc::Result& r)
{
    Plugins p (r);
    const auto oldFile = p.install (singleEffect(), "Old");
    p.scan (oldFile);
    const auto list = p.host.getEffectTypes();
    // JUCE can register the bundle itself or the module in Contents/x86_64-win.
    const auto belongsTo = [] (const juce::PluginDescription& type, const juce::File& bundle)
    {
        const juce::File file (type.fileOrIdentifier);
        return file == bundle || file.isAChildOf (bundle);
    };
    r.require (list.size() == 1 && belongsTo (list[0], oldFile), "Scan original VST3");
    p.window->closeButtonPressed();

    juce::String error;
    auto instance = p.host.createInstance (list[0], p.engine.getSampleRate(), p.engine.getBlockSize(), error);
    r.require (instance != nullptr, "Create VST3 " + error.toStdString());
    p.chain().addPlugin (std::move (instance));
    p.document.markDirty();
    const auto wet = p.peak();
    r.require (std::abs (wet - 0.25f) < 1.0e-6f, "Original effect halves the input");
    const auto session = p.files.root.getChildFile ("Show.livemix");
    r.require (p.document.save (session).wasOk(), "Save session with external effect");
    p.document.newSession();   // close the chain before uninstalling its module
    i18nshots::dispatch();
    r.require (oldFile.deleteRecursively(), "Uninstall just the temporary module");
    const auto newFile = p.install (singleEffect(), "New");
    p.scan (newFile);
    const auto known = p.host.getAllEffectTypes();
    const auto listed = [&] (const juce::File& file)
    {
        return std::any_of (known.begin(), known.end(), [&] (const auto& d)
        {
            return belongsTo (d, file) && PluginHost::keyFor (d) == PluginHost::keyFor (list[0]);
        });
    };
    r.require (listed (newFile) && ! oldFile.exists(), "Same VST3 now registered at new path");
    p.window->closeButtonPressed();

    juce::StringArray warnings, errors;
    r.require (p.document.load (session, &warnings, &errors).wasOk() && p.chain().getNumSlots() == 1, "Reopen saved session");
    const auto& slot = p.chain().getSlot (0);
    const auto peak = p.peak();
    juce::String observed;
    observed << "Listed old/new " << (int) listed (oldFile) << "/1, restored " << (int) (slot.plugin != nullptr)
             << ", input 0.5, before " << wet << ", after " << peak << ", "
             << errors.joinIntoString (" | ").replace (p.files.root.getFullPathName(), "<temp>");
    r.require (slot.plugin && errors.isEmpty() && std::abs (peak - wet) < 1.0e-6f, observed.toStdString());
}

bool rescanShell (rc::Result& r, bool standalone, juce::String& observed)
{
    Plugins p (r);
    const juce::File source (LM_VST3_SHELL);
    auto shell = p.files.plugin (source.getFileName());
    if (standalone)
    {
        // Windows supports both a single .vst3 file and a .vst3 bundle.
        const auto binary = source.getChildFile ("Contents/x86_64-win").getChildFile (source.getFileName());
        r.require (shell.getParentDirectory().createDirectory().wasOk() && binary.copyFileTo (shell),
                   "Install the shell as a single VST3 file");
    }
    else
        shell = p.install (source, "Plugins");
    const auto names = [&]
    {
        juce::StringArray result;
        for (const auto& d : p.host.getAllEffectTypes()) result.add (d.name);
        return result;
    };
    p.scan (shell);
    const auto original = names();
    r.require (original.size() == 3 && original.contains ("Beta"), "Shell exposes three effects");
    auto& table = child<juce::TableListBox> (p.content());
    r.require (table.getTableListBoxModel()->getNumRows() == 3, "Three manager rows");
    table.selectRow (original.indexOf ("Beta"));
    click (child<juce::Button> (p.content(), tr ("목록에서 빼기")));
    r.require (names().size() == 2 && ! names().contains ("Beta") && table.getTableListBoxModel()->getNumRows() == 2, "Remove only Beta");
    const bool samePath = p.host.getAllEffectTypes()[0].fileOrIdentifier == shell.getFullPathName();
    const auto log = p.state.getChildFile ("logs/plugin-scan.log");
    const auto sizeBefore = log.getSize();
    p.scan (shell);   // same directory and unmodified module
    const auto after = names();
    const bool restored = after == original && table.getTableListBoxModel()->getNumRows() == 3;
    observed << (standalone ? " File" : " Bundle") << ": same path " << (int) samePath
             << ", rescanned by worker " << (int) (log.getSize() > sizeBefore) << ", " << after.joinIntoString (", ")
             << " (" << table.getTableListBoxModel()->getNumRows() << " rows).";
    if (standalone)
    {
        const auto replacement = singleEffect().getChildFile ("Contents/x86_64-win").getChildFile (singleEffect().getFileName());
        r.require (replacement.copyFileTo (shell), "Update the installed effects at the same path");
        p.scan (shell);
        r.require (names().size() == 1 && names()[0] == "Alpha", "Drop retired shell classes on a successful scan");
        const auto bytes = log.getSize();
        p.scan (shell);
        r.require (log.getSize() == bytes, "An unchanged single effect skips the worker");
    }
    return restored;
}

void removedEffect (rc::Result& r)
{
    juce::String observed ("Removed Beta from Alpha, Beta, Gamma.");
    const bool bundle = rescanShell (r, false, observed);
    const bool file = rescanShell (r, true, observed);
    r.require (bundle && file, observed.toStdString());
}

void removedAllButOne (rc::Result& r)
{
    Plugins p (r);
    const auto shell = p.install (juce::File (LM_VST3_SHELL), "Plugins");
    const auto names = [&]
    {
        juce::StringArray result;
        for (const auto& d : p.host.getAllEffectTypes()) result.add (d.name);
        return result;
    };
    p.scan (shell);
    auto original = names();
    r.require (original.size() == 3 && original.contains ("Beta") && original.contains ("Gamma"), "Shell exposes three effects");
    auto& table = child<juce::TableListBox> (p.content());
    for (const char* effect : { "Beta", "Gamma" })
    {
        table.selectRow (names().indexOf (effect));
        click (child<juce::Button> (p.content(), tr ("목록에서 빼기")));
    }
    r.require (names().size() == 1 && names()[0] == "Alpha" && table.getTableListBoxModel()->getNumRows() == 1,
               "Only Alpha is left");
    p.scan (shell);   // same directory and unmodified module
    auto after = names();
    original.sort (true);
    after.sort (true);
    r.require (after == original && table.getTableListBoxModel()->getNumRows() == 3,
               ("After the rescan: " + after.joinIntoString (", ")).toStdString());
}

void rememberLogin (rc::Result& r)
{
    rc::Temp temp;
    audit1212_backup::LiveMixSettings settings (temp.path.getChildFile ("settings"));
    audit1212_backup::WebDavBackup server;
    MixEngine engine ("Local\\LiveMix.AuditL24v." + juce::Uuid().toString());
    MixDocument document (engine);
    document.applyToEngine();
    struct Close { ~Close() { audit1212_backup::BackupDialog::closeIfOpen(); } } close;
    const auto open = [&] () -> juce::DialogWindow&
    {
        audit1212_backup::BackupDialog::show (document, settings, server, nullptr, {});
        i18nshots::dispatch();   // complete any auto-login before touching the checkbox
        auto* w = i18nshots::dialogNamed (tr ("온라인 백업"));
        r.require (w && child<juce::Button> (*w, tr ("로그인")).isEnabled(), "Backup login idle");
        return *w;
    };
    const auto dismiss = [&] (juce::DialogWindow& w)
    {
        w.closeButtonPressed();
        i18nshots::dispatch();
        r.require (! i18nshots::dialogNamed (tr ("온라인 백업")), "Window closed");
    };
    const auto remember = [] (juce::Component& c) -> juce::Button& { return child<juce::Button> (c, tr ("이 PC에 기억")); };
    auto& first = open();
    // The login row has the first two editors, then the backup name below it.
    juce::Array<juce::TextEditor*> editors;
    for (auto* c : first.getContentComponent()->getChildren())
        if (auto* editor = dynamic_cast<juce::TextEditor*> (c)) editors.add (editor);
    r.require (editors.size() >= 2 && editors[1]->getPasswordCharacter() != 0, "Login fields");
    editors[0]->setText ("auditor");
    editors[1]->setText ("demo-only");
    click (remember (first));
    click (child<juce::Button> (first, tr ("로그인")));
    r.require (server.logins == 1 && settings.getBackupRememberPassword() && settings.saved.isNotEmpty(), "Remember verified account");
    dismiss (first);
    auto& second = open();
    r.require (server.logins == 2 && remember (second).getToggleState(), "First auto-login finished");
    click (remember (second));
    r.require (! remember (second).getToggleState(), "Remember unchecked");
    dismiss (second);
    auto& third = open();
    const bool checked = remember (third).getToggleState();
    const bool saved = settings.getBackupPassword().isNotEmpty();
    dismiss (third);
    juce::String observed;
    observed << "After unchecking: checked " << (int) checked << ", password retained " << (int) saved
             << ", successful sign-ins " << server.logins << " (expected 2)";
    r.require (! checked && ! saved && server.logins == 2, observed.toStdString());

    auto& fourth = open();
    auto* password = dynamic_cast<juce::TextEditor*> (i18nshots::findComponent (fourth, [] (juce::Component& c)
    {
        auto* editor = dynamic_cast<juce::TextEditor*> (&c);
        return editor && editor->getPasswordCharacter() != 0;
    }));
    r.require (password != nullptr, "Find the password field again");
    password->setText ("not-verified");
    click (remember (fourth));
    r.require (settings.saved.isEmpty(), "Checking the box alone cannot save an unverified password");
    click (remember (fourth));
    password->setText ("demo-only");
    click (child<juce::Button> (fourth, tr ("로그인")));
    click (remember (fourth));
    dismiss (fourth);
    r.require (settings.saved == "demo-only" && settings.getBackupRememberPassword(), "Enable remembering after sign-in");

    server.waitForReply = true;
    audit1212_backup::BackupDialog::show (document, settings, server, nullptr, {});
    i18nshots::dispatch();
    auto* last = i18nshots::dialogNamed (tr ("온라인 백업"));
    r.require (last && server.pending && server.logins == 4, "Auto-login waiting for its response");
    click (remember (*last));
    dismiss (*last);
    server.pending();
    r.require (! settings.getBackupRememberPassword() && settings.saved.isEmpty(), "The late response cannot restore the password");
}

// Model slow storage without changing the worker or the plug-in. The scan
// worker's open of the disposable DLL waits for this Windows file lease to
// be released. Once released the identical shell can be scanned normally.
struct SlowRead
{
    OVERLAPPED request {};
    HANDLE file = INVALID_HANDLE_VALUE;
    bool pending = false;

    explicit SlowRead (const juce::File& bundle)
    {
        const auto dll = bundle.getChildFile ("Contents/x86_64-win").getChildFile (bundle.getFileName());
        file = CreateFileW (dll.getFullPathName().toWideCharPointer(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        request.hEvent = CreateEventW (nullptr, TRUE, FALSE, nullptr);
        DWORD bytes = 0;
        pending = request.hEvent && ! DeviceIoControl (file, FSCTL_REQUEST_OPLOCK_LEVEL_1, nullptr, 0,
                                                       nullptr, 0, &bytes, &request) && GetLastError() == ERROR_IO_PENDING;
    }
    ~SlowRead()
    {
        if (pending)
        {
            DWORD bytes = 0;
            CancelIoEx (file, &request);
            GetOverlappedResult (file, &request, &bytes, TRUE);
        }
        if (file != INVALID_HANDLE_VALUE) CloseHandle (file);
        if (request.hEvent) CloseHandle (request.hEvent);
    }
};

void cancelScan (rc::Result& r)
{
    Plugins p (r);
    const auto file = p.install (juce::File (LM_VST3_SHELL), "Pending");
    juce::String warning;
    {
        SlowRead slow (file);
        r.require (slow.pending, "Delay the temporary shell's first read");
        p.start (file.getParentDirectory());
        juce::AlertWindow* progress = nullptr;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        r.require (runtime::pumpUntil ([&]
        {
            progress = dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent());
            return progress && progress->getDescription().contains (file.getFileNameWithoutExtension())
                && WaitForSingleObject (slow.request.hEvent, 0) == WAIT_OBJECT_0
                && juce::Time::getMillisecondCounterHiRes() - start >= 1500;
        }), "Progress dialog shows the file under test while it is opening");
        r.require (progress->getNumButtons() == 1, "Progress has a Cancel button");
        click (*progress->getButton (0));
        warning = p.finish();
    }
    const auto log = p.state.getChildFile ("logs/plugin-scan.log").loadFileAsString();
    r.require (log.contains (file.getFullPathName() + "\t" + juce::String::fromUTF8 ("취소") + "\t"),
               "The worker was cancelled, not timed out or crashed: " + log.toStdString());
    const auto blocked = p.host.getKnownPlugins().getBlacklistedFiles().contains (file.getFullPathName());
    p.scan (file);
    r.require (p.host.getAllEffectTypes().size() == 3, "The same unmodified file loads on retry");
    juce::String observed;
    observed << "Scan log cancelled, blacklisted " << (int) blocked << ", retry 3 effects, alert: " << warning.replace ("\n", " ");
    r.require (! blocked && ! warning.contains (file.getFileName()), observed.toStdString());

    const auto empty = p.install (juce::File (LM_VST3_EMPTY), "NoEffects");
    p.start (empty.getParentDirectory());
    r.require (p.finish().contains (empty.getFileName()), "A completed scan returning zero types still warns");
}

void folderCount (rc::Result& r)
{
    Plugins p (r);
    // Populate only the already-known bundled descriptions (installer/gplugins.lock.json).
    // No shipped plug-ins are loaded or scanned from the machine.
    const auto bundled = p.files.root.getChildFile ("Bundled");
    p.host.setBundledPluginsDirectory (bundled);
    juce::KnownPluginList cached;
    for (const auto* name : { "G-1176AE", "G-Atlas", "G-BBTubes", "G-Denoise", "G-EQP1A", "G-LA2A",
                              "G-Limiter", "G-ProC3", "G-ProDS", "G-ProQ4", "G-Timeless3" })
    {
        juce::PluginDescription d;
        d.name = name;
        d.pluginFormatName = "VST3";
        d.fileOrIdentifier = bundled.getChildFile (d.name + ".vst3").getFullPathName();
        d.uniqueId = d.name.hashCode();
        cached.addType (d);
    }
    p.settings.setPluginList (cached.createXml().get());
    p.host.loadKnownPluginsFromXml (p.settings.getPluginList().get());
    r.require (p.host.getAllEffectTypes().size() == 11, "Eleven bundled effects already registered");
    const auto external = p.install (singleEffect(), "External");
    p.scan (external);
    const auto effects = p.host.getAllEffectTypes();
    const auto inFolder = std::count_if (effects.begin(), effects.end(), [&] (const auto& d)
    {
        return juce::File (d.fileOrIdentifier).isAChildOf (external.getParentDirectory());
    });
    r.require (inFolder == 1 && effects.size() == 12, "One scanned effect, twelve total");
    juce::String status;
    r.require (runtime::pumpUntil ([&]
    {
        for (auto* c : p.content().getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (c))
                if (label->isVisible() && label->getText().startsWith (tr ("스캔 끝")))
                    status = label->getText();
        return status.isNotEmpty();
    }), "Scan completion shown");
    const auto expected = trf ("스캔 끝: 플러그인 {0}개 (스캔 창에서 고른 폴더 기준)", juce::String ((int) inFolder));
    const bool labelledTotal = status.contains (tr ("전체")) && status.contains (juce::String (effects.size()));
    r.require (status == expected || labelledTotal, "Selected folder 1, total 12, status: " + status.toStdString());
    const auto empty = p.files.root.getChildFile ("Empty");
    r.require (empty.createDirectory().wasOk(), "Create an empty search folder");
    p.start (empty);
    r.require (p.finish().isEmpty() && p.host.getAllEffectTypes().size() == effects.size(), "Keep previously registered effects");
    auto& scanner = child<PluginScanListComponent> (p.content());
    r.require (scanner.getEffectCount() == 0, "A completed scan of an empty folder found zero effects");
    click (child<juce::Button> (p.content(), tr ("VST3 스캔")));
    auto* chooser = juce::Component::getCurrentlyModalComponent();
    r.require (chooser != nullptr, "Reopen the folder chooser");
    chooser->exitModalState (0);
    r.require (p.finish().isEmpty() && ! scanner.getEffectCount(), "Cancelling the chooser has no completion result");
}

void phoneRebuffer (rc::Result& r)
{
    using namespace collab;
    namespace c = collab::contracts;
    rc::Temp temp;
    LiveMixSettings settings (temp.path.getChildFile ("settings"));
    MixEngine engine ("Local\\LiveMix.AuditL24v." + juce::Uuid().toString());
    CollabSession session (engine, settings);
    auto& audio = engine.getCollab();
    constexpr int block = 480;   // 10 ms of device time
    engine.prepare (48000, block);
    const auto room = collabtest::rosterFor ({ 1, 2 }, 1, 2);
    r.require (validateRoster (room, 1), "Host and a web guest");
    audio.applyRoster (room, 1);

    // LiveMixCollabPlayoutTests' phone uplink: 20 ms bursts of eight 2.5 ms
    // packets. A single 350 ms stall at 5 s, then normal delivery indefinitely.
    std::array<float, framesPerPacket> mono;
    mono.fill (0.25f);
    std::array<uint8_t, c::monoPcm16Bytes> payload;
    packPcm16 (payload.data(), mono.data(), framesPerPacket);
    c::HeaderV2 packet;
    packet.session = room.session;
    packet.origin = 2;
    packet.linkSender = 1;
    packet.streamEpoch = 1;
    packet.rosterRevision = room.revision;
    packet.frames = framesPerPacket;
    packet.payloadBytes = c::monoPcm16Bytes;
    packet.flags = c::Flags::monoPcm16;
    juce::AudioBuffer<float> out (2, block);
    int now = 0, burst = 20;
    // A louder syllable three seconds after the button press gives a separate
    // capture-to-monitor measurement, independent of the reported target.
    constexpr int markerStartMs = 18000;
    double markerDelayMs = -1;
    const auto advance = [&] (int ms)
    {
        for (const int end = now + ms; now < end;)
        {
            now += 10;
            while (burst <= now)
            {
                const int release = burst >= 5000 && burst < 5350 ? 5350 : burst;
                if (release > now) break;
                if (burst == markerStartMs + 20 || burst == markerStartMs + 520)
                {
                    mono.fill (burst == markerStartMs + 20 ? 0.5f : 0.25f);
                    packPcm16 (payload.data(), mono.data(), framesPerPacket);
                }
                for (int i = 0; i < 8; ++i)
                {
                    packet.firstFrame = (uint64_t) packet.seq * framesPerPacket;
                    audio.receiveV2 (packet, payload.data(), (uint64_t) release * 1000000);
                    ++packet.seq;
                }
                burst += 20;
            }
            engine.renderBlock (nullptr, 0, out.getArrayOfWritePointers(), 2, block);
            if (now > markerStartMs && markerDelayMs < 0)
                for (int i = 0; i < block; ++i)
                    if (out.getSample (0, i) > 0.375f)
                    {
                        markerDelayMs = now - 10 - markerStartMs + i * 1000.0 / 48000;
                        break;
                    }
        }
        return audio.getStats();
    };
    const auto normal = advance (4000);
    r.require (normal.state == CollabPlayout::State::playing && normal.targetMs <= 100, "Normal phone playback");
    const auto late = advance (11000);   // over 9 s of clear audio after the stall
    r.require (late.state == CollabPlayout::State::playing && late.targetMs >= 300 && late.targetMs <= 400
               && out.getMagnitude (0, block) > 0.1f, "Phone playing with an elevated target");

    // The panel's production action delegates to the session. Only the room
    // snapshot and incoming packets are supplied offline.
    CollabPanel::Actions actions;
    actions.rebuffer = [&] { session.rebuffer(); };
    CollabPanel panel (settings, actions);
    CollabSession::Snapshot connected;
    connected.state = CollabSession::State::connected;
    connected.roomMode = room.mode;
    connected.isHost = true;
    connected.selfId = 1;
    connected.session = room.session;
    connected.personCount = room.memberCount;
    for (size_t i = 0; i < room.memberCount; ++i)
    {
        auto& person = connected.people[i];
        person.participantId = room.members[i].participantId;
        person.kind = room.members[i].kind;
        person.state = room.members[i].state;
        person.nickname = room.members[i].nickname;
        person.isSelf = person.isHost = i == 0;
        person.slot = (int) i;
    }
    panel.setSize (760, 700);
    panel.setSnapshot (connected);
    click (child<juce::Button> (panel, tr ("다시 맞추기")));
    const auto reset = advance (10);
    const auto resumed = advance (9990);
    r.require (resumed.state == CollabPlayout::State::playing && out.getMagnitude (0, block) > 0.1f, "Playback resumed");
    r.require (markerDelayMs >= 0, "Hear the new syllable after rebuffering");
    int elapsed = 10000;
    while (elapsed < 260000 && audio.getStats().targetMs > 100)
    {
        advance (10);
        elapsed += 10;
    }
    juce::String observed;
    observed << "Target ms before stall " << normal.targetMs << ", before click " << late.targetMs
             << ", after click " << reset.targetMs << ", after 10 s " << resumed.targetMs
             << " (fill " << juce::String (resumed.fillMs, 1) << " ms), marker delay "
             << juce::String (markerDelayMs, 1) << " ms, <=100 ms "
             << (audio.getStats().targetMs > 100 ? "not reached in " : "by ") << elapsed / 1000.0 << " s";
    r.require (resumed.targetMs <= 100, observed.toStdString());
}

class Audit1212L24vTests final : public juce::UnitTest
{
public:
    Audit1212L24vTests() : UnitTest ("Audit1212 L24v", "LiveMix") {}

    void runTest() override
    {
        const auto report = [this] (const rc::Result& result)
        {
            beginTest (juce::String (result.name));
            for (const auto& assertion : result.assertions)
                expect (assertion.first, juce::String (assertion.second));
        };
        rc::run (report, "audit1212 L24v-1: L4-2 재설치한 VST3 효과가 세션에 복원된다", movedEffect);
        rc::run (report, "audit1212 L24v-2: L4-6 셸에서 뺀 효과가 다시 스캔하면 돌아온다", removedEffect);
        rc::run (report, "audit1212 L24v-2b: L4-6 셸 효과를 하나만 남기고 빼도 다시 스캔하면 돌아온다", removedAllButOne);
        rc::run (report, "audit1212 L24v-3: L4-7 기억을 끄고 닫으면 자동 로그인하지 않는다", rememberLogin);
        rc::run (report, "audit1212 L24v-4: L4-8 취소한 스캔을 로드 실패로 알리지 않는다", cancelScan);
        rc::run (report, "audit1212 L24v-5: L4-9 선택 폴더의 효과 수와 전체 등록 수를 구분한다", folderCount);
        rc::run (report, "audit1212 L24v-6: L2-2 다시 맞추면 이전 LTE 지연을 버린다", phoneRebuffer);
    }
};

static Audit1212L24vTests audit1212L24vTests;
} // namespace
} // namespace gocue::tests
