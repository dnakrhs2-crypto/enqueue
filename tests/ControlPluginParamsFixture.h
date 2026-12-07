#pragma once

#include "MixEngine.h"
#include "TestGainPlugin.h"

namespace gocue::tests
{
class Vst2ParamFixture final : public TestGainPlugin
{
    struct Gain : juce::HostedAudioProcessorParameter
    {
        float value = 0.5f;
        juce::String getParameterID() const override { return juce::String (getParameterIndex()); }
        juce::String getName (int) const override { return "Gain"; }
        juce::String getLabel() const override { return "dB"; }
        float getValue() const override { return value; }
        void setValue (float v) override { value = v; }
        float getDefaultValue() const override { return 0; } // JUCE's default without VSTXML
        juce::String getCurrentValueAsText() const override { return juce::String (juce::roundToInt (value * 80 - 40)) + " dB"; }
        float getValueForText (const juce::String& s) const override { return (s.getFloatValue() + 40) / 80; }
    };

    struct Trim : Gain
    {
        juce::String getName (int) const override { return "Trim"; }
        float getDefaultValue() const override { return 0.5f; }
        bool isDiscrete() const override { return true; }
        int getNumSteps() const override { return 3; }
        juce::String getText (float v, int length) const override
        {
            if (v == 0.5f) return "Unity"; // the only value named by this VSTXML
            return Gain::getText (v, length);
        }
    };

public:
    Vst2ParamFixture() : TestGainPlugin (1.0f)
    {
        addHostedParameter (std::make_unique<Gain>());
        addHostedParameter (std::make_unique<Trim>());
    }

    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        TestGainPlugin::fillInPluginDescription (d);
        d.pluginFormatName = "VST";
    }
};

inline juce::AudioPluginInstance* addParamFixture (juce::UnitTest& test, livemix::MixEngine& engine, PluginChain& chain,
                                                   const juce::String& path = LM_VST3_PARAMS)
{
    auto& host = engine.getPluginHost();
    juce::OwnedArray<juce::PluginDescription> types;
    host.getVST3Format()->findAllTypesForFile (types, path);
    test.expect (! types.isEmpty(), "Could not enumerate " + path);
    if (types.isEmpty()) return nullptr;
    juce::String error;
    auto plugin = host.createInstance (*types[0], 48000.0, 256, error);
    test.expect (plugin != nullptr, error);
    if (! plugin) return nullptr;
    PluginSlotState state;
    state.descriptionXml = types[0]->createXml()->toString();
    chain.addPlugin (std::move (plugin), state);
    return chain.getSlot (chain.getNumSlots() - 1).plugin.get();
}
}
