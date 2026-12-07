#include "ControlDispatcher.h"
#include "ControlPluginParams.h"
#include "ControlPluginParamsFixture.h"
#include "MixDocument.h"
#include "MuteGroups.h"
#include "TestGainPlugin.h"

namespace gocue::tests
{
using namespace livemix;

class ControlPluginParamsTests : public juce::UnitTest
{
    using P = ControlProtocol;
    using Kind = P::ChainKind;
    struct Rig
    {
        MixEngine engine;
        MixDocument doc { engine };
        MuteGroups groups { doc };
        ControlState state { ControlState::capture (doc, groups, false) };
        juce::Uuid instance;
        bool busy = false;
        ControlDispatcher dispatcher { doc, groups, state, instance, [] { return false; }, {}, [this] { return busy; } };
        Rig() { engine.prepare (48000.0, 256); doc.applyToEngine(); }
        juce::var run (P::CommandArgs args)
        {
            const auto result = dispatcher.dispatch ({ "2", instance, doc.getSessionGeneration(), {}, std::move (args) });
            const auto wire = std::visit ([] (const auto& r) { return P::encode (r); }, result);
            if (const auto* bytes = std::get_if<std::string> (&wire)) return juce::JSON::parse (*bytes);
            return {};
        }
        float render()
        {
            juce::AudioBuffer<float> in (2, 256), out (2, 256);
            for (int c = 0; c < 2; ++c) juce::FloatVectorOperations::fill (in.getWritePointer (c), 0.8f, 256);
            for (int i = 0; i < 4; ++i)
                engine.renderBlock (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 256);
            return out.getSample (0, 255);
        }
    };

    P::PluginAddress address (const P::ChainRef& chain, const PluginChain& inserts, int index)
    {
        const auto& slot = inserts.getSlot (index);
        return { chain, { slot.state.slotId.toString(), slot.plugin->getName() } };
    }

    void parameterMetadata()
    {
        beginTest ("get and watch omit unknown VST2 defaults, and previews keep only plugin-supplied text");
        Rig rig;
        auto& chain = rig.engine.getMasterChain();
        chain.addPlugin (std::make_unique<Vst2ParamFixture>());
        if (! addParamFixture (*this, rig.engine, chain)) return;
        const auto vst2 = address ({ Kind::master, {} }, chain, 0);
        const auto vst3 = address ({ Kind::master, {} }, chain, 1);
        const P::PluginTarget gain { vst2, { "0", {} } }, trim { vst2, { "1", {} } }, mode { vst3, { "9", {} } };

        const auto gainInfo = rig.run (P::GetPluginParam { gain, std::vector<double> { 0.5, 0.75 } })["result"]["param"];
        expect (! gainInfo.hasProperty ("defaultValue"));
        expectEquals (gainInfo["text"].toString(), juce::String ("0 dB"));
        expect (gainInfo["texts"] == juce::var (juce::StringArray { "", "" }));
        const auto trimInfo = rig.run (P::GetPluginParam { trim, std::vector<double> { 0.75, 0.5, 0 } })["result"]["param"];
        expectEquals ((double) trimInfo["defaultValue"], 0.5);
        expect (trimInfo["texts"] == juce::var (juce::StringArray { "", "Unity", "" }));
        expect (trimInfo["choices"] == juce::var (juce::StringArray { "0.00", "Unity", "1.00" }));
        const auto modeInfo = rig.run (P::GetPluginParam { mode })["result"]["param"];
        expect (modeInfo.hasProperty ("defaultValue"));
        expectEquals ((double) modeInfo["defaultValue"], 0.0);

        // A VST3 names every value itself: its own "0.00" (0 dB of a 0-40 dB drive) is kept although it reads like
        // the normalized number JUCE's VST2 host makes up.
        struct Drive : juce::HostedAudioProcessorParameter
        {
            float value = 0;
            juce::String getParameterID() const override { return "drive"; }
            juce::String getName (int) const override { return "Drive"; }
            juce::String getLabel() const override { return "dB"; }
            float getValue() const override { return value; }
            void setValue (float v) override { value = v; }
            float getDefaultValue() const override { return 0; }
            juce::String getText (float v, int) const override { return juce::String (v * 40, 2); }
            float getValueForText (const juce::String& s) const override { return s.getFloatValue() / 40; }
        };
        struct Vst3Drive final : TestGainPlugin
        {
            Vst3Drive() : TestGainPlugin (1.0f) { addHostedParameter (std::make_unique<Drive>()); }
            void fillInPluginDescription (juce::PluginDescription& d) const override
            {
                TestGainPlugin::fillInPluginDescription (d);
                d.pluginFormatName = "VST3";
            }
        };
        chain.addPlugin (std::make_unique<Vst3Drive>());
        const P::PluginTarget drive { address ({ Kind::master, {} }, chain, 2), { "drive", {} } };
        const auto driveInfo = rig.run (P::GetPluginParam { drive, std::vector<double> { 0, 0.5 } })["result"]["param"];
        expect (driveInfo["texts"] == juce::var (juce::StringArray { "0.00", "20.00" }));

        ControlPluginParams::Watch watch ({ { { "gain", gain }, { "trim", trim }, { "mode", mode } } });
        const auto wire = P::encode (P::PluginParams { {}, watch.poll (rig.doc) });
        const auto* bytes = std::get_if<std::string> (&wire);
        expect (bytes != nullptr);
        if (! bytes) return;
        const auto values = juce::JSON::parse (*bytes)["values"];
        expectEquals (values.size(), 3);
        for (int i = 0; i < values.size(); ++i) expect ((bool) values[i]["found"]);
        expect (! values[0].hasProperty ("defaultValue"));
        expectEquals ((double) values[1]["defaultValue"], 0.5);
        expect (values[2].hasProperty ("defaultValue"));
        expectEquals ((double) values[2]["defaultValue"], 0.0);
    }

    void sleepingChains()
    {
        beginTest ("a value set while a mic or aux sleeps reaches the plugin's processor with one silent block, for a save");
        // A JUCE-built VST3, hosted while LiveMix sends 'playing' (the default), takes a host change into its processor -
        // the state a save reads - only with its next block. A mic or aux that is off skips its chain (the default).
        struct HostValue final : juce::HostedAudioProcessorParameter
        {
            std::atomic<float> value { 0.5f };
            juce::String getParameterID() const override { return "level"; }
            juce::String getName (int) const override { return "Level"; }
            juce::String getLabel() const override { return {}; }
            float getValue() const override { return value.load(); }
            void setValue (float v) override { value.store (v); }
            float getDefaultValue() const override { return 0.5f; }
            float getValueForText (const juce::String& s) const override { return s.getFloatValue(); }
        };
        struct DeferredVst3 final : TestGainPlugin
        {
            HostValue* host = nullptr;
            DeferredVst3() : TestGainPlugin (0.5f)
            {
                auto p = std::make_unique<HostValue>();
                host = p.get();
                addHostedParameter (std::move (p));
            }
            void fillInPluginDescription (juce::PluginDescription& d) const override
            {
                TestGainPlugin::fillInPluginDescription (d);
                d.pluginFormatName = "VST3";
            }
            void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
            {
                gain = host->value.load();   // the processor's copy: what getStateInformation saves
                TestGainPlugin::processBlock (buffer, midi);
            }
        };

        Rig rig;
        const auto channelId = rig.doc.getSession().channels.front().id;
        const auto auxId = rig.doc.addAux();
        const P::ChainRef refs[] { { Kind::channel, { channelId.toString(), {} } }, { Kind::aux, { auxId.toString(), {} } } };
        PluginChain* chains[] { rig.engine.getChannelChain (channelId), rig.engine.getAuxChain (auxId) };
        rig.doc.setChannelOn (channelId, false);
        rig.doc.setAuxOn (auxId, false);
        for (int i = 0; i < 2; ++i)
        {
            auto owned = std::make_unique<DeferredVst3>();
            auto* plugin = owned.get();
            chains[i]->addPlugin (std::move (owned));
            const auto slot = chains[i]->getNumSlots() - 1;
            const P::PluginTarget level { address (refs[i], *chains[i], slot), { "level", {} } };
            rig.render();
            rig.render();   // the off ramp is over: the chain sleeps
            const auto asleep = plugin->processCount;
            const auto quiet = rig.render();
            expectEquals (plugin->processCount, asleep);   // a sleeping chain still costs nothing
            expect ((bool) rig.run (P::SetPluginParam { level, 0.75 })["changed"]);
            expectEquals (plugin->gain, 0.5f);             // set, not yet in the processor
            expectEquals (rig.render(), quiet);            // nobody hears the delivery block
            expectEquals (plugin->gain, 0.75f);
            expectEquals (plugin->processCount, asleep + 1);   // one block, then the chain sleeps again
            juce::MemoryBlock saved;
            chains[i]->getSlot (slot).plugin->getStateInformation (saved);
            expectEquals (*static_cast<const float*> (saved.getData()), 0.75f);
        }
    }

    void watchCache()
    {
        beginTest ("steady watches cache resolved and missing parameters, text follows values and plugin format changes");
        struct CountedParameter : juce::HostedAudioProcessorParameter
        {
            float value = 0;
            juce::String format;
            mutable int ids = 0, texts = 0;
            juce::String getParameterID() const override { ++ids; return "id"; }
            juce::String getName (int) const override { return "Knob"; }
            juce::String getLabel() const override { return {}; }
            float getValue() const override { return value; }
            void setValue (float v) override { value = v; }
            float getDefaultValue() const override { return 0; }
            juce::String getText (float v, int) const override { ++texts; return juce::String (v, 2) + format; }
            float getValueForText (const juce::String& s) const override { return s.getFloatValue(); }
        };
        Rig rig;
        auto instance = std::make_unique<TestGainPlugin> (1.0f);
        auto parameter = std::make_unique<CountedParameter>();
        auto* p = parameter.get();
        instance->addHostedParameter (std::move (parameter));
        auto& chain = rig.engine.getMasterChain();
        chain.addPlugin (std::move (instance));
        auto plugin = address ({ Kind::master, {} }, chain, 0);
        ControlPluginParams::Watch watch ({ { { "found", { plugin, { "id", {} } } }, { "missing", { plugin, { "absent", {} } } } } });
        expectEquals ((int) watch.poll (rig.doc).size(), 2);
        const auto ids = p->ids, texts = p->texts;
        expect (watch.poll (rig.doc).empty());
        p->setValueNotifyingHost (0.5f);
        rig.doc.pollPluginEdits();
        expectEquals ((int) watch.poll (rig.doc).size(), 1);
        expectEquals (p->ids, ids);
        expectEquals (p->texts, texts + 1);
        chain.addMissingSlot ({}, 0);
        expect (watch.poll (rig.doc).empty());
        expectEquals (p->texts, texts + 1);
        p->format = " Hz";
        chain.getSlot (1).plugin->updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withParameterInfoChanged (true));
        const auto updated = watch.poll (rig.doc);
        expectEquals ((int) updated.size(), 1);
        if (! updated.empty()) expectEquals (updated.front().param.reading.text, juce::String ("0.50 Hz"));
    }

public:
    ControlPluginParamsTests() : UnitTest ("LiveMix control plugin parameters", "LiveMix") {}
    void runTest() override
    {
        beginTest ("loaded slots, automation flags, stable order and bounded Unicode text on every chain");
        Rig rig;
        auto& doc = rig.doc;
        auto& engine = rig.engine;
        const auto channelId = doc.getSession().channels.front().id;
        const auto auxId = doc.addAux();
        const auto fxId = doc.getSession().fx.front().id;
        auto* mic = engine.getChannelChain (channelId);
        P::ChainRef refs[] { { Kind::channel, { channelId.toString(), {} } }, { Kind::aux, { auxId.toString(), {} } },
                             { Kind::fx, { fxId.toString(), {} } }, { Kind::master, {} } };
        PluginChain* live[] { mic, engine.getAuxChain (auxId), engine.getFxChain (fxId), &engine.getMasterChain() };
        mic->addMissingSlot ({});
        for (auto* chain : live)
            if (addParamFixture (*this, engine, *chain) == nullptr) return;

        auto listing = rig.run (P::ListPluginChains {})["result"]["chains"];
        expectEquals (listing.size(), 4);
        const juce::StringArray kinds { "channel", "aux", "fx", "master" };
        for (int i = 0; i < 4; ++i)
        {
            const auto slotIndex = i == 0 ? 1 : 0;
            const auto plugin = address (refs[i], *live[i], slotIndex);
            const auto& c = listing[i];
            expectEquals (c["kind"].toString(), kinds[i]);
            expectEquals (c["id"].toString(), refs[i].ref.id);
            expect (c.hasProperty ("id") == (i != 3));
            if (i == 3) expect (c["name"].isString() && c["name"].toString().isEmpty());
            expectEquals (c["plugins"].size(), 1);
            expectEquals ((int) c["plugins"][0]["index"], slotIndex + 1);
            expectEquals (c["plugins"][0]["slotId"].toString(), plugin.slot.id);
            const auto page = rig.run (P::ListPluginParams { plugin, 0, 100 })["result"];
            expectEquals ((int) page["total"], 5);
            const auto& params = page["params"];
            expectEquals (params.size(), 5);
            const juce::StringArray ids { "17", "9", "88", "31", "32" };
            for (int j = 0; j < ids.size(); ++j) expectEquals (params[j]["id"].toString(), ids[j]);
            expectEquals ((int) params[0]["steps"], 0);
            expectEquals ((int) params[1]["steps"], 4);
            expectEquals (params[2]["name"].toString().length(), 64);
            expectEquals (params[2]["text"].toString().length(), 32);
            expectEquals (params[2]["label"].toString().length(), 16);
            expect (! params[0].hasProperty ("defaultValue"));
            const auto middle = rig.run (P::ListPluginParams { plugin, 1, 2 })["result"];
            expectEquals ((int) middle["offset"], 1);
            expectEquals (middle["params"].size(), 2);
            expectEquals (middle["params"][0]["id"].toString(), ids[1]);
            expectEquals (rig.run (P::ListPluginParams { plugin, P::maxSafeInteger, 100 })["result"]["params"].size(), 0);
            const P::PluginTarget knob { plugin, { "17", {} } };
            const auto value = (i + 1) * 0.125;
            expectEquals ((double) rig.run (P::SetPluginParam { knob, value })["result"]["value"], value);
            expectEquals ((double) live[i]->getSlot (slotIndex).plugin->getHostedParameter (0)->getValue(), value);
            rig.run (P::SetPluginParam { knob, 0.5 });
        }

        auto missingSlot = address (refs[0], *mic, 1);
        missingSlot.slot.id = mic->getSlot (0).state.slotId.toString();  // existing placeholder, same name as a live insert
        expectEquals (rig.run (P::ListPluginParams { missingSlot })["code"].toString(), juce::String ("PLUGIN_NOT_FOUND"));

        beginTest ("set reaches the VST3 process queue, plugin text, dirty flag and saved session");
        auto plugin = address (refs[0], *mic, 1);
        const P::PluginTarget drive { plugin, { "17", {} } }, mode { plugin, { "9", {} } };
        // Render the mic alone. Other rack tests above have finished with the master and returns.
        engine.getMasterChain().clear();
        doc.setChannelOn (channelId, true);
        juce::TemporaryFile file (".livemix");
        expect (doc.save (file.getFile()).wasOk());
        const auto before = rig.render();
        expect (before > 0.1f);
        expect (! doc.isDirty());
        const auto set = rig.run (P::SetPluginParam { drive, 0.25 });
        expect ((bool) set["changed"]);
        expectEquals ((double) set["result"]["value"], 0.25);
        expectEquals (set["result"]["text"].toString(), juce::String ("25%"));
        expectWithinAbsoluteError (rig.render(), before * 0.5f, 0.0001f);
        expect (doc.isDirty());
        expect (doc.saveIfPossible().wasOk());
        expect (! (bool) rig.run (P::SetPluginParam { drive, 0.25 })["changed"]);
        expect (! doc.isDirty());
        const auto get = rig.run (P::GetPluginParam { drive, std::vector<double> { 1, 0.25, 0 } })["result"]["param"];
        expectEquals ((double) get["defaultValue"], 0.5);
        expectEquals (get["label"].toString(), juce::String ("%"));
        expectEquals (get["texts"][0].toString(), juce::String ("100%"));
        expectEquals (get["texts"][2].toString(), juce::String ("0%"));
        expect (! get.hasProperty ("choices"));
        doc.setChannelOn (channelId, false);
        const int group = doc.addPluginGroup (channelId);
        doc.setPluginGroupMember (channelId, group, juce::Uuid (plugin.slot.id), true);
        doc.setPluginGroupOff (channelId, group, true);
        expect ((bool) rig.run (P::SetPluginParam { drive, 1.0 })["changed"]);
        expectEquals ((double) rig.run (P::GetPluginParam { drive })["result"]["param"]["value"], 1.0);
        expect (doc.load (file.getFile()).wasOk());
        expectEquals ((double) rig.run (P::GetPluginParam { drive })["result"]["param"]["value"], 0.25);

        beginTest ("nearest discrete stage, signed step, clamp, wrap and continuous size");
        const auto choices = rig.run (P::GetPluginParam { mode })["result"]["param"]["choices"];
        expectEquals (choices.size(), 4);
        expectEquals (choices[0].toString(), juce::String ("A"));
        expectEquals (choices[3].toString(), juce::String ("D"));
        expectEquals (rig.run (P::SetPluginParam { mode, 0.6 })["result"]["text"].toString(), juce::String ("C"));
        const auto step = [&] (int count, bool wrap) { return rig.run (P::StepPluginParam { mode, count, 0.01, wrap }); };
        expectEquals (step (-1, false)["result"]["text"].toString(), juce::String ("B"));
        expectEquals (step (1, false)["result"]["text"].toString(), juce::String ("C"));
        expectEquals (step (20, false)["result"]["text"].toString(), juce::String ("D"));
        expect (! (bool) step (1, false)["changed"]);
        expectEquals (step (1, true)["result"]["text"].toString(), juce::String ("A"));
        expectEquals (step (-5, true)["result"]["text"].toString(), juce::String ("D"));
        expectEquals ((double) rig.run (P::StepPluginParam { drive, 20, 0.1 })["result"]["value"], 1.0);
        expectEquals ((double) rig.run (P::StepPluginParam { drive, -20, 0.1 })["result"]["value"], 0.0);
        expectWithinAbsoluteError ((double) rig.run (P::StepPluginParam { drive, 1 })["result"]["value"], 0.01, 1.0e-6);

        beginTest ("IDs win, only a unique exact name rebinds a chain, slot or visible parameter");
        mic = engine.getChannelChain (channelId);
        doc.renameChannel (channelId, "Vocal");
        auto fallback = drive;
        const auto missing = juce::Uuid().toString();
        fallback.plugin.chain.ref = { missing, "Vocal" };
        fallback.plugin.slot.id = missing;
        fallback.param = { "absent", "Drive" };
        const auto resolved = rig.run (P::GetPluginParam { fallback })["result"];
        expectEquals (resolved["chain"]["id"].toString(), channelId.toString());
        expectEquals (resolved["slot"]["id"].toString(), plugin.slot.id);
        expectEquals (resolved["param"]["id"].toString(), drive.param.id);
        const auto failure = [&] (P::PluginTarget target, const char* code)
        {
            const auto error = rig.run (P::GetPluginParam { target });
            expectEquals (error["code"].toString(), juce::String (code));
            expect (! (bool) error["retryable"]);
        };
        for (const char* paramName : { "Twin", "Hidden", "Meter", "Bypass", "MIDI CC 0|1" })
        {
            auto t = fallback; t.param.name = paramName; failure (t, "PARAM_NOT_FOUND");
        }
        auto byId = drive;
        byId.param.id = missing; failure (byId, "PARAM_NOT_FOUND");
        byId = drive; byId.plugin.slot = { missing, {} }; failure (byId, "PLUGIN_NOT_FOUND");
        byId = drive; byId.plugin.chain.ref = { missing, {} }; failure (byId, "CHANNEL_NOT_FOUND");
        byId.plugin.chain.kind = Kind::aux; failure (byId, "AUX_NOT_FOUND");
        byId.plugin.chain.kind = Kind::fx; failure (byId, "FX_NOT_FOUND");
        if (! addParamFixture (*this, engine, *mic)) return;
        failure (fallback, "PLUGIN_NOT_FOUND");
        doc.renameChannel (doc.addChannel(), "Vocal");
        failure (fallback, "CHANNEL_NOT_FOUND");
        auto exact = drive;
        exact.plugin.chain.ref.name = "stale name"; exact.plugin.slot.name = "stale name"; exact.param.name = "Twin";
        expectEquals (rig.run (P::GetPluginParam { exact })["result"]["param"]["name"].toString(), juce::String ("Drive"));

        beginTest ("all six parameter commands report SERVER_BUSY during session application");
        rig.busy = true;
        const P::CommandArgs commands[] { P::ListPluginChains {}, P::ListPluginParams { plugin }, P::GetPluginParam { drive },
                                         P::SetPluginParam { drive, 0.5 }, P::StepPluginParam { drive }, P::WatchPluginParams {} };
        for (const auto& c : commands) expectEquals (rig.run (c)["code"].toString(), juce::String ("SERVER_BUSY"));
        watchCache();
        parameterMetadata();
        sleepingChains();
    }
};
static ControlPluginParamsTests controlPluginParamsTests;
}
