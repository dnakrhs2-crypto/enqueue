#include "BackupServer.h"

#if JUCE_MAC

#include <juce_cryptography/juce_cryptography.h>

namespace gocue::livemix::BackupServer
{
namespace
{
    // Shared with tools/livemix_macos_backup.py. Both supported CPUs are little endian.
    // The tag and version together identify the slot. Only the packager changes its bytes.
    struct Slot
    {
        char tag[12];
        uint32_t version;
        uint32_t length;
        uint8_t digest[32];
        char hex[4096];
    };
    static_assert (sizeof (Slot) == 16 + 4 + 32 + 4096);

    // Read through volatile even with link-time optimisation. This must be file-backed, not BSS.
    __attribute__ ((used, section ("__DATA,__lm_backup")))
    volatile Slot slot { "LM.WebDAV", 1, 0, {}, {} };

    WebDavBackup::Target readServer()
    {
        constexpr char tag[12] = "LM.WebDAV";
        for (size_t i = 0; i < sizeof (tag); ++i)
            if (slot.tag[i] != tag[i])
                return {};

        const auto length = slot.length;
        if (slot.version != 1 || length == 0 || length > sizeof (slot.hex) || length % 2 != 0)
            return {};

        // ASCII hex of four LF-separated UTF-8 values. This is reversible, like the Windows
        // password representation. The digest detects damaged bytes, it isn't a signature.
        char hex[sizeof (slot.hex)];
        for (size_t i = 0; i < length; ++i)
        {
            const char c = slot.hex[i];
            if (! ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
                return {};
            hex[i] = c;
        }

        const auto digest = juce::SHA256 (hex, length).getRawData();
        for (size_t i = 0; i < sizeof (slot.digest); ++i)
            if (slot.digest[i] != static_cast<uint8_t> (digest[i]))
                return {};

        juce::MemoryBlock bytes;
        bytes.loadFromHexString (juce::String::fromUTF8 (hex, (int) length));
        const auto* text = static_cast<const char*> (bytes.getData());
        const auto size = (int) bytes.getSize();
        if (! juce::CharPointer_UTF8::isValidString (text, size))
            return {};

        for (int i = 0; i < size; ++i)
            if (((unsigned char) text[i] < 32 && text[i] != '\n') || text[i] == 127)
                return {};

        const auto fields = juce::StringArray::fromLines (juce::String::fromUTF8 (text, size));
        if (fields.size() != 4 || WebDavBackup::validateBaseUrl (fields[0]).isNotEmpty()
            || fields[1].trim().trimCharactersAtStart ("/").trim().isEmpty()
            || fields[2].trim().isEmpty() || fields[2].containsChar (':') || fields[3].isEmpty())
            return {};

        return { fields[0], fields[1], fields[2], fields[3], {}, {} };
    }
}

bool isConfigured() { return readServer().baseUrl.isNotEmpty(); }
juce::String baseUrl() { return readServer().baseUrl; }
juce::String share() { return readServer().share; }

WebDavBackup::Target target (const juce::String& accountId, const juce::String& accountPassword)
{
    auto result = readServer();
    result.accountId = accountId.trim();
    result.accountPassword = accountPassword;
    return result;
}
} // namespace gocue::livemix::BackupServer

#endif
