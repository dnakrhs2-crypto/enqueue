#include "LoginItem.h"
#import <ServiceManagement/ServiceManagement.h>
#import <DiskArbitration/DiskArbitration.h>

namespace gocue::livemix
{
namespace
{
    struct Release
    {
        void operator() (CFTypeRef object) const { CFRelease (object); }
    };
    template <class T>
    using Owned = std::unique_ptr<std::remove_pointer_t<T>, Release>;

    bool onDiskImage (NSURL* bundle)
    {
        NSURL* volume = nil;
        if (! [bundle getResourceValue:&volume forKey:NSURLVolumeURLKey error:nil])
            return false;

        Owned<DASessionRef> session (DASessionCreate (nullptr));
        if (session == nullptr)
            return false;
        Owned<DADiskRef> disk (DADiskCreateFromVolumePath (nullptr, session.get(), (__bridge CFURLRef) volume));
        if (disk == nullptr)
            return false;

        Owned<DADiskRef> whole (DADiskCopyWholeDisk (disk.get()));
        for (auto part : { disk.get(), whole.get() })
        {
            if (part == nullptr)
                continue;
            Owned<CFDictionaryRef> info (DADiskCopyDescription (part));
            if (info == nullptr)
                continue;
            for (auto key : { kDADiskDescriptionDeviceProtocolKey, kDADiskDescriptionDeviceModelKey })
                if (auto value = static_cast<CFStringRef> (CFDictionaryGetValue (info.get(), key)))
                    if (juce::String::fromCFString (value).containsIgnoreCase ("disk image"))
                        return true;
        }
        return false;
    }

    class MainAppService final : public LoginItem
    {
        Status status() const override
        {
            switch ([SMAppService mainAppService].status)
            {
                case SMAppServiceStatusEnabled:          return Status::enabled;
                case SMAppServiceStatusRequiresApproval: return Status::needsApproval;
                case SMAppServiceStatusNotRegistered:    return Status::off;
                case SMAppServiceStatusNotFound:         return Status::notFound;
                default:                                 return Status::notFound;
            }
        }

        Location location() const override
        {
            auto* bundle = NSBundle.mainBundle.bundleURL.URLByResolvingSymlinksInPath;
            return { juce::String::fromUTF8 (bundle.path.UTF8String), onDiskImage (bundle) };
        }

        juce::String changeRegistration (bool on) override
        {
            auto* service = SMAppService.mainAppService;
            NSError* error = nil;
            const bool ok = on ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
            return ok ? juce::String() : juce::String::fromUTF8 (error.localizedDescription.UTF8String);
        }
    };
}

LoginItem& LoginItem::system()
{
    static MainAppService service;
    return service;
}
}
