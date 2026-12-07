#pragma once

#include "ControlProtocol.h"

#include <memory>

namespace gocue::livemix
{
class MixDocument;

/** Message-thread access to live inserts, independent of editor windows and the audio callback. */
class ControlPluginParams
{
public:
    using P = ControlProtocol;
    using Result = std::variant<P::CommandResult, P::ErrorCode>;

    explicit ControlPluginParams (MixDocument& doc) : document (doc) {}
    Result apply (const P::ListPluginChains&) const;
    Result apply (const P::ListPluginParams&) const;
    Result apply (const P::GetPluginParam&) const;
    Result apply (const P::SetPluginParam&, bool canEdit, bool& changed) const;
    Result apply (const P::StepPluginParam&, bool canEdit, bool& changed) const;
    Result apply (const P::WatchPluginParams&) const;

    class Watch
    {
    public:
        explicit Watch (const P::WatchPluginParams&);
        ~Watch();
        std::vector<P::WatchValue> poll (MixDocument&);
    private:
        struct Cache;
        std::unique_ptr<Cache> cache;
    };
private:
    MixDocument& document;
};
}
