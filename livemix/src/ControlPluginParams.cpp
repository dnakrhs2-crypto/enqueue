#include "ControlPluginParams.h"
#include "MixDocument.h"

#include <algorithm>
#include <cmath>

namespace gocue::livemix
{
namespace
{
using P = ControlProtocol;
using Code = P::ErrorCode;
using Kind = P::ChainKind;
using Parameter = juce::HostedAudioProcessorParameter;

struct ChainLocation
{
    Kind kind;
    juce::Uuid id;
    juce::String name;
    PluginChain* chain;
    juce::uint32 slotVersion, infoVersion;
    P::ChainRef ref() const { return { kind, { id.isNull() ? juce::String() : id.toString(), name.substring (0, 64) } }; }
    bool operator== (const ChainLocation& o) const
    {
        return std::tie (kind, id, name, chain, slotVersion, infoVersion)
            == std::tie (o.kind, o.id, o.name, o.chain, o.slotVersion, o.infoVersion);
    }
};

std::vector<ChainLocation> chains (MixDocument& doc)
{
    std::vector<ChainLocation> result;
    const auto& session = doc.getSession();
    result.reserve (session.channels.size() + session.auxes.size() + session.fx.size() + 1);
    auto& engine = doc.getEngine();
    const auto add = [&] (Kind kind, juce::Uuid id, const juce::String& name, PluginChain* chain)
    {
        result.push_back ({ kind, id, name, chain, chain ? chain->getSlotLayoutVersion() : 0,
                            chain ? chain->getParameterInfoVersion() : 0 });
    };
    for (const auto& c : session.channels) add (Kind::channel, c.id, c.name, engine.getChannelChain (c.id));
    for (const auto& a : session.auxes) add (Kind::aux, a.id, a.name, engine.getAuxChain (a.id));
    for (const auto& f : session.fx) add (Kind::fx, f.id, f.name, engine.getFxChain (f.id));
    add (Kind::master, juce::Uuid::null(), {}, &engine.getMasterChain());
    return result;
}

// Names returned by the protocol are at most 64 Unicode characters. Collisions in those names
// are ambiguous too. A caller which knows the complete original name may also supply it.
bool matchesName (const juce::String& name, const juce::String& wanted)
{
    return name == wanted || (wanted.length() == 64 && name.substring (0, 64) == wanted);
}

template <typename IdMatch, typename NameMatch>
int findIndex (int count, const P::NamedRef& ref, IdMatch byId, NameMatch byName)
{
    for (int i = 0; i < count; ++i)
        if (byId (i)) return i;
    int match = -1;
    if (ref.name)
        for (int i = 0; i < count; ++i)
            if (byName (i, *ref.name))
            {
                if (match >= 0) return -1;
                match = i;
            }
    return match;
}

struct Binding
{
    std::optional<Code> error;
    P::PluginAddress address;
    PluginChain* chain = nullptr;
    int slotIndex = -1, paramIndex = -1;
    juce::AudioPluginInstance* instance = nullptr;
    Parameter* param = nullptr;
    juce::uint32 infoVersion = 0;
    bool isVst3 = false;

    bool stillInPlace() const
    {
        return instance == nullptr || (slotIndex < chain->getNumSlots() && chain->getSlot (slotIndex).plugin.get() == instance
            && (param == nullptr || (paramIndex < instance->getParameters().size() && instance->getParameters()[paramIndex] == param)));
    }
};

Binding resolvePlugin (const std::vector<ChainLocation>& locations, const P::PluginAddress& address)
{
    Binding b;
    const auto kind = address.chain.kind;
    const juce::Uuid chainId (address.chain.ref.id);
    const auto chainIndex = findIndex ((int) locations.size(), address.chain.ref,
        [&] (int i) { return locations[i].kind == kind && locations[i].id == chainId; },
        [&] (int i, const auto& name) { return locations[i].kind == kind && matchesName (locations[i].name, name); });
    if (chainIndex < 0)
    {
        b.error = kind == Kind::aux ? Code::auxNotFound : kind == Kind::fx ? Code::fxNotFound : Code::channelNotFound;
        return b;
    }
    const auto& location = locations[(size_t) chainIndex];
    b.chain = location.chain;
    b.infoVersion = location.infoVersion;
    const juce::Uuid slotId (address.slot.id);
    b.slotIndex = findIndex (b.chain ? b.chain->getNumSlots() : 0, address.slot,
        [&] (int i) { return b.chain->getSlot (i).state.slotId == slotId; },
        [&] (int i, const auto& name)
        {
            const auto& slot = b.chain->getSlot (i);
            return slot.plugin && matchesName (slot.plugin->getName(), name);
        });
    if (b.slotIndex < 0 || ! b.chain->getSlot (b.slotIndex).plugin) b.error = Code::pluginNotFound;
    else
    {
        const auto& slot = b.chain->getSlot (b.slotIndex);
        b.instance = slot.plugin.get();
        b.isVst3 = b.instance->getPluginDescription().pluginFormatName == "VST3";
        b.address = { location.ref(), { slot.state.slotId.toString(), b.instance->getName().substring (0, 64) } };
    }
    return b;
}

// VST3 exposes kCanAutomate here. The SDK excludes it for hidden/read-only parameters,
// and JUCE's emulated MIDI CCs have flags zero. VST2 uses effCanBeAutomated.
bool visible (const Parameter& p, const juce::AudioProcessorParameter* bypass) { return &p != bypass && p.isAutomatable(); }

Binding resolve (const std::vector<ChainLocation>& locations, const P::PluginTarget& target)
{
    auto b = resolvePlugin (locations, target.plugin);
    if (b.error) return b;
    auto* bypass = b.instance->getBypassParameter();
    b.paramIndex = findIndex (b.instance->getParameters().size(), target.param,
        [&] (int i)
        {
            const auto* p = b.instance->getHostedParameter (i);
            return visible (*p, bypass) && p->getParameterID() == target.param.id;
        },
        [&] (int i, const auto& name)
        {
            const auto* p = b.instance->getHostedParameter (i);
            return visible (*p, bypass) && matchesName (p->getName (128), name);
        });
    if (b.paramIndex < 0) b.error = Code::paramNotFound;
    else b.param = b.instance->getHostedParameter (b.paramIndex);
    return b;
}

int steps (const Parameter& p)
{
    if (p.isBoolean()) return 2;
    return p.isDiscrete() ? std::max (2, p.getNumSteps()) : 0;
}

P::ParamReading read (const Parameter& p)
{
    return { p.getValue(), p.getCurrentValueAsText().substring (0, 32) };
}

P::ParamInfo info (const Parameter& p, bool isVst3, P::ParamReading reading)
{
    const auto reported = p.getDefaultValue();
    // The VST2 host also returns zero when the VSTXML supplies no default.
    const auto defaultValue = isVst3 || reported != 0.0f ? std::optional<float> (reported) : std::nullopt;
    return { p.getParameterID(), p.getName (128).substring (0, 64), p.getLabel().substring (0, 16),
             steps (p), defaultValue, std::move (reading) };
}

float stageValue (int64_t index, int count) { return (float) ((double) index / (count - 1)); }

ControlPluginParams::Result write (MixDocument& doc, PluginChain* vst3Chain, Parameter& p, float value, bool canEdit, bool& changed)
{
    const auto before = p.getValue();
    if (before != value)
    {
        if (! canEdit) return Code::internalError;
        p.beginChangeGesture();
        p.setValueNotifyingHost (value);
        p.endChangeGesture();
        changed = before != p.getValue();
        // A VST3 takes the change into its processor (what a save reads) with its next block: a mic or aux that is
        // off skips its chain, so ask it for one silent block.
        if (changed && vst3Chain != nullptr) vst3Chain->requestParameterDelivery();
        if (changed) doc.pollPluginEdits();
    }
    return P::CommandResult { read (p) };
}
}

ControlPluginParams::Result ControlPluginParams::apply (const P::ListPluginChains&) const
{
    P::PluginChainsResult result;
    for (const auto& c : chains (document))
    {
        P::PluginChainInfo entry { c.ref(), {} };
        for (int i = 0; c.chain && i < c.chain->getNumSlots(); ++i)
        {
            const auto& slot = c.chain->getSlot (i);
            if (slot.plugin)
                entry.plugins.push_back ({ { slot.state.slotId.toString(), slot.plugin->getName().substring (0, 64) }, i + 1 });
        }
        result.chains.push_back (std::move (entry));
    }
    return P::CommandResult { std::move (result) };
}

ControlPluginParams::Result ControlPluginParams::apply (const P::ListPluginParams& a) const
{
    const auto b = resolvePlugin (chains (document), a.plugin);
    if (b.error) return *b.error;
    P::PluginParamsResult result { b.address, 0, a.offset, {} };
    auto* bypass = b.instance->getBypassParameter();
    for (int i = 0; i < b.instance->getParameters().size(); ++i)
    {
        const auto* p = b.instance->getHostedParameter (i);
        if (! visible (*p, bypass)) continue;
        if (result.total >= a.offset && (int) result.params.size() < a.limit)
            result.params.push_back (info (*p, b.isVst3, read (*p)));
        ++result.total;
    }
    return P::CommandResult { std::move (result) };
}

ControlPluginParams::Result ControlPluginParams::apply (const P::GetPluginParam& a) const
{
    const auto b = resolve (chains (document), a.target);
    if (b.error) return *b.error;
    P::PluginParamResult result { b.address, info (*b.param, b.isVst3, read (*b.param)), {}, {} };
    const auto text = [&] (float value) { return b.param->getText (value, 32).substring (0, 32); };
    if (result.param.steps >= 2 && result.param.steps <= 128)
    {
        result.choices.emplace();
        for (int i = 0; i < result.param.steps; ++i) result.choices->add (text (stageValue (i, result.param.steps)));
    }
    if (a.textFor)
    {
        result.texts.emplace();
        for (const auto requested : *a.textFor)
        {
            const auto value = (float) requested;
            const auto formatted = text (value);
            // JUCE's VST2 host cannot ask the plugin about any value but the current one and makes up "0.75":
            // that is no plugin text. A VST3 names every value itself, so its "0.00" (a 0 dB drive) stays.
            result.texts->add (! b.isVst3 && formatted == juce::String (value, 2) ? juce::String() : formatted);
        }
    }
    return P::CommandResult { std::move (result) };
}

ControlPluginParams::Result ControlPluginParams::apply (const P::SetPluginParam& a, bool canEdit, bool& changed) const
{
    const auto b = resolve (chains (document), a.target);
    if (b.error) return *b.error;
    const auto n = steps (*b.param);
    const auto value = n ? stageValue (std::llround (a.value * (n - 1)), n) : (float) a.value;
    return write (document, b.isVst3 ? b.chain : nullptr, *b.param, value, canEdit, changed);
}

ControlPluginParams::Result ControlPluginParams::apply (const P::StepPluginParam& a, bool canEdit, bool& changed) const
{
    const auto b = resolve (chains (document), a.target);
    if (b.error) return *b.error;
    const auto current = (double) b.param->getValue();
    const auto n = steps (*b.param);
    if (n == 0)
        return write (document, b.isVst3 ? b.chain : nullptr, *b.param, (float) std::clamp (current + a.count * a.size, 0.0, 1.0), canEdit, changed);
    const auto next = std::llround (current * (n - 1)) + a.count;
    const auto index = a.wrap ? ((next % n) + n) % n : std::clamp (next, 0LL, (long long) n - 1);
    return write (document, b.isVst3 ? b.chain : nullptr, *b.param, stageValue (index, n), canEdit, changed);
}

ControlPluginParams::Result ControlPluginParams::apply (const P::WatchPluginParams& a) const
{
    return P::CommandResult { P::WatchCount { (int) a.params.size() } };
}

struct ControlPluginParams::Watch::Cache
{
    struct Entry
    {
        P::WatchParam request;
        Binding binding;
        std::optional<P::WatchValue> last;
    };
    std::vector<Entry> entries;
    juce::Uuid session = juce::Uuid::null();
    std::vector<ChainLocation> locations;
};

ControlPluginParams::Watch::Watch (const P::WatchPluginParams& a) : cache (std::make_unique<Cache>())
{
    for (const auto& item : a.params) cache->entries.push_back ({ item, {}, {} });
}
ControlPluginParams::Watch::~Watch() = default;

std::vector<P::WatchValue> ControlPluginParams::Watch::poll (MixDocument& doc)
{
    std::vector<P::WatchValue> updates;
    if (cache->entries.empty()) return updates;
    const auto session = doc.getSessionGeneration();
    auto locations = chains (doc);
    const bool newSession = session != cache->session;
    const bool layoutChanged = newSession || locations != cache->locations;
    for (auto& e : cache->entries)
    {
        if (layoutChanged || ! e.binding.stillInPlace())
        {
            const auto previousParam = e.binding.param;
            const auto previousInstance = e.binding.instance;
            const auto previousInfo = e.binding.infoVersion;
            e.binding = resolve (locations, e.request.target);
            P::WatchValue value { e.request.key, e.binding.error, {}, {}, {} };
            if (! value.error)
            {
                const auto& p = *e.binding.param;
                const bool sameReading = ! newSession && previousInstance == e.binding.instance && previousParam == &p
                    && previousInfo == e.binding.infoVersion
                    && e.last && ! e.last->error && e.last->param.reading.value == p.getValue();
                value.param = info (p, e.binding.isVst3, sameReading ? e.last->param.reading : read (p));
                value.plugin = *e.binding.address.slot.name;
                value.chainName = *e.binding.address.chain.ref.name;
            }
            if (! e.last || ! (*e.last == value)) updates.push_back (value);
            e.last = std::move (value);
        }
        else if (e.binding.param && e.binding.param->getValue() != e.last->param.reading.value)
        {
            e.last->param.reading = read (*e.binding.param);
            updates.push_back (*e.last);
        }
    }
    cache->session = session;
    cache->locations = std::move (locations);
    return updates;
}
}
