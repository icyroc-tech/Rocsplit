#include "Licensing.h"
#include "ed25519/ed25519.h"

namespace Licensing
{
    // Kravyn Audio license public key (base64, 32 raw bytes). The matching
    // private key never leaves the keygen folder — see stem-sep/licensing.
    static const char* publicKeyB64 = "yi3KY4bfUcT2t73YkUx8jFzt4V/ukvOn2Cq5UlY4rBw=";
    static const char* productString = "stem-separator";
    static constexpr int trialLimit = 3;

    static juce::PropertiesFile& settings()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "RocSplit";
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
        o.folderName = "Kravyn Audio";
        static juce::PropertiesFile props (o);
        return props;
    }

    static juce::MemoryBlock b64urlDecode (juce::String s)
    {
        s = s.replace ("-", "+").replace ("_", "/");
        while (s.length() % 4 != 0) s << "=";
        juce::MemoryBlock mb;
        mb.fromBase64Encoding (s);
        return mb;
    }

    LicenseInfo parseAndVerify (const juce::String& input)
    {
        LicenseInfo info;
        auto text = input.trim();

        // .stemlicense files are JSON carrying the key.
        if (text.startsWith ("{"))
        {
            auto doc = juce::JSON::parse (text);
            if (auto* obj = doc.getDynamicObject())
                text = obj->getProperty ("key").toString().trim();
        }

        auto parts = juce::StringArray::fromTokens (text, ".", "");
        if (parts.size() != 3 || parts[0] != "STEM1")
            return info;

        auto payload = b64urlDecode (parts[1]);
        auto sig = b64urlDecode (parts[2]);
        if (payload.getSize() == 0 || sig.getSize() != 64)
            return info;

        juce::MemoryBlock pub;
        pub.fromBase64Encoding (publicKeyB64);
        if (pub.getSize() != 32)
            return info;

        if (ed25519_verify ((const unsigned char*) sig.getData(),
                            (const unsigned char*) payload.getData(),
                            payload.getSize(),
                            (const unsigned char*) pub.getData()) != 1)
            return info;

        auto doc = juce::JSON::parse (payload.toString());
        if (auto* obj = doc.getDynamicObject())
        {
            if (obj->getProperty ("product").toString() != productString)
                return info;
            info.name = obj->getProperty ("name").toString();
            info.email = obj->getProperty ("email").toString();
            info.serial = obj->getProperty ("serial").toString();
            info.issued = obj->getProperty ("issued").toString();
            info.valid = info.name.isNotEmpty();
        }
        return info;
    }

    bool storeKey (const juce::String& key)
    {
        if (! parseAndVerify (key).valid)
            return false;
        settings().setValue ("license.key", key.trim());
        settings().saveIfNeeded();
        return true;
    }

    LicenseInfo storedLicense()
    {
        return parseAndVerify (settings().getValue ("license.key", ""));
    }

    bool isLicensed() { return storedLicense().valid; }

    void clearKey()
    {
        settings().removeValue ("license.key");
        settings().saveIfNeeded();
    }

    int trialUsed() { return settings().getIntValue ("license.trialUsed", 0); }

    int trialRemaining()
    {
        auto r = trialLimit - trialUsed();
        return r > 0 ? r : 0;
    }

    void recordTrialSeparation()
    {
        settings().setValue ("license.trialUsed", trialUsed() + 1);
        settings().saveIfNeeded();
    }

    bool canSeparate() { return isLicensed() || trialRemaining() > 0; }
}
