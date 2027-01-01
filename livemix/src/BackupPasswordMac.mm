#include "LiveMixSettings.h"
#include "BackupServer.h"

#if JUCE_MAC
#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace gocue::livemix
{
namespace
{
    // SecItem defaults to the file-based keychain on macOS (TN3137). No provisioned
    // access group, data protection keychain or synchronisation is required.
    NSDictionary* passwordQuery (const juce::String& user)
    {
        // The dialog connects to the packaged server, independent of legacy URL preferences.
        const auto url = BackupServer::baseUrl();
        if (url.isEmpty() || user.trim().isEmpty())
            return nil;

        const auto service = WebDavBackup::credentialKeyFor (url, {});
        return @{ (__bridge id) kSecClass: (__bridge id) kSecClassGenericPassword,
                  (__bridge id) kSecAttrService: [NSString stringWithUTF8String:service.toRawUTF8()],
                  (__bridge id) kSecAttrAccount: [NSString stringWithUTF8String:user.trim().toRawUTF8()] };
    }
}

juce::String LiveMixSettings::getBackupPassword() const
{
    @autoreleasepool
    {
        NSDictionary* query = passwordQuery (getBackupUser());
        if (query == nil)
            return {};

        NSMutableDictionary* match = [NSMutableDictionary dictionaryWithDictionary:query];
        match[(__bridge id) kSecReturnData] = @YES;
        match[(__bridge id) kSecMatchLimit] = (__bridge id) kSecMatchLimitOne;

        CFTypeRef result = nullptr;
        const auto status = SecItemCopyMatching ((__bridge CFDictionaryRef) match, &result);
        juce::String password;
        if (status == errSecSuccess && result != nullptr && CFGetTypeID (result) == CFDataGetTypeID())
        {
            const auto data = static_cast<CFDataRef> (result);
            password = juce::String::fromUTF8 (reinterpret_cast<const char*> (CFDataGetBytePtr (data)),
                                               (int) CFDataGetLength (data));
        }
        if (result != nullptr)
            CFRelease (result);
        return password;
    }
}

void LiveMixSettings::setBackupPassword (const juce::String& password)
{
    @autoreleasepool
    {
        NSDictionary* query = passwordQuery (getBackupUser());
        if (query == nil)
            return;

        if (password.isEmpty())
        {
            SecItemDelete ((__bridge CFDictionaryRef) query);
            return;
        }

        NSData* data = [NSData dataWithBytes:password.toRawUTF8() length:password.getNumBytesAsUTF8()];
        NSDictionary* changes = @{ (__bridge id) kSecValueData: data };
        // A cancelled or denied update must leave the old item alone.
        if (SecItemUpdate ((__bridge CFDictionaryRef) query, (__bridge CFDictionaryRef) changes) == errSecItemNotFound)
        {
            NSMutableDictionary* item = [NSMutableDictionary dictionaryWithDictionary:query];
            [item addEntriesFromDictionary:changes];
            SecItemAdd ((__bridge CFDictionaryRef) item, nullptr);
        }
    }
}
} // namespace gocue::livemix
#endif
