#include "Licensing.h"
#include "ed25519/ed25519.h"
#include <juce_cryptography/juce_cryptography.h>   // juce::SHA256
#include <juce_events/juce_events.h>   // MessageManager::callAsync
#include <cstring>
#include <thread>

#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

namespace Licensing
{
    // Kravyn Audio license public key (base64, 32 raw bytes). The matching
    // private key never leaves the keygen folder — see stem-sep/licensing.
    static const char* publicKeyB64 = "yi3KY4bfUcT2t73YkUx8jFzt4V/ukvOn2Cq5UlY4rBw=";
    static const char* productString = "stem-separator";
    static constexpr int trialLimit = 3;

    // The ONE license-server base URL. The check-in endpoint is this
    // plus "/license/check". The server is not live yet — check-ins
    // fail soft until it is.
    const char* const licenseServerBaseUrl = "https://kravynaudio.com";
    static constexpr int checkInGraceDays = 90;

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

    // NOTE: juce::MemoryBlock::fromBase64Encoding is NOT a plain base64
    // decoder — it expects JUCE's "<byteCount>.<base64>" block format
    // and silently yields an empty block for ordinary base64. Decode
    // through juce::Base64 into a stream instead. (The previous build's
    // verifier used fromBase64Encoding for the payload, signature and
    // public key alike, so it rejected every key — see the swap report.)
    static juce::MemoryBlock b64DecodeRaw (const juce::String& s)
    {
        juce::MemoryOutputStream out;
        if (! juce::Base64::convertFromBase64 (out, s))
            return {};
        return out.getMemoryBlock();
    }

    static juce::MemoryBlock b64urlDecode (juce::String s)
    {
        s = s.replace ("-", "+").replace ("_", "/");
        while (s.length() % 4 != 0) s << "=";
        return b64DecodeRaw (s);
    }

    // ------------------------------------------------------------ machine
    // The raw machine ID string for this platform, before normalization.
    static juce::String rawMachineId()
    {
       #if defined (_WIN32)
        // MachineGuid: HKLM\SOFTWARE\Microsoft\Cryptography (ANSI read is
        // safe — the value is ASCII GUID text). A 64-bit process reads the
        // 64-bit hive view directly, which is where the value lives.
        char buffer[128] = {};
        DWORD size = (DWORD) sizeof (buffer);
        const auto rc = RegGetValueA (HKEY_LOCAL_MACHINE,
                                      "SOFTWARE\\Microsoft\\Cryptography",
                                      "MachineGuid", RRF_RT_REG_SZ, nullptr,
                                      buffer, &size);
        if (rc == ERROR_SUCCESS)
            return juce::String (buffer);
        return {};
       #elif defined (__linux__)
        // Dev/verification builds only (the shipped app is Windows):
        // systemd's machine id plays the same role.
        for (auto* path : { "/etc/machine-id", "/var/lib/dbus/machine-id" })
        {
            juce::File f (path);
            if (f.existsAsFile())
                return f.loadFileAsString().trim();
        }
        return {};
       #else
        return {};
       #endif
    }

    juce::String machineCode()
    {
        static const juce::String code = []
        {
            auto id = rawMachineId().toUpperCase();
            id = id.removeCharacters (" \t\r\n{}");
            if (id.isEmpty())
                return juce::String();
            auto utf8 = id.toRawUTF8();
            return juce::SHA256 (utf8, std::strlen (utf8)).toHexString();
        }();
        return code;
    }

    // ------------------------------------------------------------- verify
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

        auto pub = b64DecodeRaw (publicKeyB64);
        if (pub.getSize() != 32)
            return info;

        if (ed25519_verify ((const unsigned char*) sig.getData(),
                            (const unsigned char*) payload.getData(),
                            payload.getSize(),
                            (const unsigned char*) pub.getData()) != 1)
            return info;

        auto doc = juce::JSON::parse (payload.toString());
        auto* obj = doc.getDynamicObject();
        if (obj == nullptr)
            return info;

        if (obj->getProperty ("product").toString() != productString)
            return info;

        info.name = obj->getProperty ("name").toString();
        info.email = obj->getProperty ("email").toString();
        info.serial = obj->getProperty ("serial").toString();
        info.issued = obj->getProperty ("issued").toString();
        if (info.name.isEmpty())
            return info;

        // Version gate. v1 keys predate machine locking: they are
        // genuine but must be replaced, which is a different outcome
        // from a key that simply does not verify.
        const int version = (int) obj->getProperty ("v");
        if (version > 2)
            return info;   // unknown future format: Invalid
        if (version == 2)
        {
            auto machVar = obj->getProperty ("mach");
            auto* mach = machVar.isArray() ? machVar.getArray() : nullptr;
            if (mach == nullptr || mach->size() < 1 || mach->size() > 2)
                return info;   // malformed v2: Invalid

            const auto mine = machineCode();
            bool listed = false;
            if (mine.isNotEmpty())
                for (auto& entry : *mach)
                {
                    auto fp = entry.toString().trim().toLowerCase();
                    if (fp.isNotEmpty() && fp == mine)
                        listed = true;
                }

            if (! listed)
            {
                info.status = Status::WrongMachine;
                return info;
            }

            info.status = Status::Valid;
            info.valid = true;
            return info;
        }

        // v1 (or no version): signature-valid but pre-machine-locking.
        info.status = Status::LegacyKey;
        return info;
    }

    juce::String statusMessage (Status status)
    {
        switch (status)
        {
            case Status::Valid:
                return "License activated. Thank you!";
            case Status::LegacyKey:
                return "This key was issued before machine locking \xe2\x80\x94 "
                       "contact Kravyn Audio for a free replacement key.";
            case Status::WrongMachine:
                return "This key is locked to a different machine.";
            case Status::Invalid:
            default:
                return "That key did not verify. Paste the full STEM1 key "
                       "(or the .stemlicense contents).";
        }
    }

    // ------------------------------------------------------- date keeping
    // Dates are stored as local "yyyy-MM-dd" strings. The backstop runs
    // on effectiveToday(): the real today, but never earlier than the
    // highest date this install has ever seen — rolling the system
    // clock back cannot stretch the 90-day window, and neither stored
    // date ever moves backward.
    static juce::String dateString (juce::Time t)
    {
        return juce::String::formatted ("%04d-%02d-%02d",
                                        t.getYear(), t.getMonth() + 1,
                                        t.getDayOfMonth());
    }

    static bool parseDateString (const juce::String& s, juce::Time& out)
    {
        const int y = s.substring (0, 4).getIntValue();
        const int m = s.substring (5, 7).getIntValue();
        const int d = s.substring (8, 10).getIntValue();
        if (y < 2000 || m < 1 || m > 12 || d < 1 || d > 31)
            return false;
        out = juce::Time (y, m - 1, d, 0, 0, 0);   // JUCE months are 0-based
        return true;
    }

    static juce::Time effectiveToday()
    {
        auto now = juce::Time::getCurrentTime();
        auto today = juce::Time (now.getYear(), now.getMonth(),
                                 now.getDayOfMonth(), 0, 0, 0);
        juce::Time highest;
        if (parseDateString (settings().getValue ("license.highestDateSeen"), highest)
            && highest > today)
            today = highest;
        const auto s = dateString (today);
        if (settings().getValue ("license.highestDateSeen") != s)
        {
            settings().setValue ("license.highestDateSeen", s);
            settings().saveIfNeeded();
        }
        return today;
    }

    Status activateKey (const juce::String& key)
    {
        auto info = parseAndVerify (key);
        if (info.status != Status::Valid)
            return info.status;
        settings().setValue ("license.key", key.trim());
        // The backstop clock starts at activation, until the first
        // successful check-in replaces it.
        settings().setValue ("license.lastCheckIn", dateString (effectiveToday()));
        settings().saveIfNeeded();
        return Status::Valid;
    }

    bool storeKey (const juce::String& key)
    {
        return activateKey (key) == Status::Valid;
    }

    LicenseInfo storedLicense()
    {
        auto info = parseAndVerify (settings().getValue ("license.key", ""));
        if (info.status == Status::Valid)
        {
            auto& s = settings();
            if (s.getValue ("license.lastCheckIn").isEmpty())
            {
                // Key stored before the callback existed (older build):
                // start its 90-day clock today.
                s.setValue ("license.lastCheckIn", dateString (effectiveToday()));
                s.saveIfNeeded();
            }
            else
            {
                juce::Time last;
                if (parseDateString (s.getValue ("license.lastCheckIn"), last)
                    && (effectiveToday() - last).inDays() > (double) checkInGraceDays)
                {
                    // Hard backstop: paused to trial until an "ok"
                    // check-in refreshes the date. The key itself is
                    // kept, so reconnecting restores it as-is.
                    info.staleCheckIn = true;
                    info.valid = false;
                }
            }
        }
        return info;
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

    // ------------------------------------------------------------- check-in
    void checkInAsync (const juce::String& appVersion,
                       std::function<void (CheckInResult)> callback)
    {
        // Only a key that verifies for THIS machine has anything to
        // check in. Note: parseAndVerify, not storedLicense — a key
        // paused by the backstop must still check in, because an "ok"
        // is exactly what un-pauses it.
        auto info = parseAndVerify (settings().getValue ("license.key", ""));
        if (info.status != Status::Valid || info.serial.isEmpty())
        {
            if (callback != nullptr)
                juce::MessageManager::callAsync (
                    [callback] { callback (CheckInResult::Failed); });
            return;
        }

        const juce::String serial = info.serial;
        const juce::String mach = machineCode();

        std::thread ([serial, mach, appVersion, callback]
        {
            CheckInResult result = CheckInResult::Failed;
            try
            {
                auto* obj = new juce::DynamicObject();
                obj->setProperty ("serial", serial);
                obj->setProperty ("mach", mach);
                obj->setProperty ("app", "rocsplit-windows");
                obj->setProperty ("version", appVersion);
                const auto body = juce::JSON::toString (juce::var (obj));

                juce::URL url (juce::String (licenseServerBaseUrl) + "/license/check");
                url = url.withPOSTData (body);
                auto opts = juce::URL::InputStreamOptions (
                                juce::URL::ParameterHandling::inPostData)
                                .withConnectionTimeoutMs (5000)
                                .withExtraHeaders ("Content-Type: application/json\r\n");
                std::unique_ptr<juce::InputStream> stream (url.createInputStream (opts));
                if (stream != nullptr)
                {
                    auto doc = juce::JSON::parse (stream->readEntireStreamAsString());
                    if (auto* robj = doc.getDynamicObject())
                    {
                        const auto status = robj->getProperty ("status").toString();
                        if (status == "ok")           result = CheckInResult::Ok;
                        else if (status == "revoked") result = CheckInResult::Revoked;
                        else if (status == "unknown") result = CheckInResult::Unknown;
                    }
                }
            }
            catch (...)
            {
                result = CheckInResult::Failed;
            }

            // Apply state changes on the message thread, then report.
            juce::MessageManager::callAsync ([result, callback]
            {
                if (result == CheckInResult::Ok)
                {
                    settings().setValue ("license.lastCheckIn",
                                         dateString (effectiveToday()));
                    settings().saveIfNeeded();
                }
                else if (result == CheckInResult::Revoked)
                {
                    clearKey();
                    settings().removeValue ("license.lastCheckIn");
                    settings().saveIfNeeded();
                }
                // Unknown / Failed: no change (soft check-in).
                if (callback != nullptr)
                    callback (result);
            });
        }).detach();
    }
}
