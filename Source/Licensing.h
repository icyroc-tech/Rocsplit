#pragma once
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>  // juce::PropertiesFile

// RocSplit licensing — byte-compatible with the Mac app (License.swift).
// Key format:  STEM1.<base64url(canonical-JSON payload)>.<base64url(signature)>
// Payload:     {"email":..., "issued":..., "name":..., "product":"stem-separator",
//               "serial":..., "v":1}  (sorted keys, no spaces)
// Signature:   Ed25519 over the raw payload bytes, verified against the
//              Kravyn Audio public key embedded below. Same keys work on
//              Mac and Windows — one purchase, both platforms.
// Unlicensed:  3 completed trial separations (stored in app settings).
namespace Licensing
{
    struct LicenseInfo
    {
        bool valid = false;
        juce::String name, email, serial, issued;
    };

    // Accepts a raw STEM1 key or a .stemlicense JSON document ({"key": "..."}).
    LicenseInfo parseAndVerify (const juce::String& input);

    bool isLicensed();                       // a stored, verified key exists
    LicenseInfo storedLicense();             // info for the stored key (if valid)
    bool storeKey (const juce::String& key); // verify + persist; false if invalid
    void clearKey();

    int trialUsed();
    int trialRemaining();                    // 3 - used, floored at 0
    void recordTrialSeparation();
    bool canSeparate();                      // licensed OR trial remaining
}
