#pragma once
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>  // juce::PropertiesFile
#include <functional>

// RocSplit licensing — byte-compatible with the Mac app (License.swift).
// Key format:  STEM1.<base64url(canonical-JSON payload)>.<base64url(signature)>
// Payload v1:  {"email":..., "issued":..., "name":..., "product":"stem-separator",
//               "serial":..., "v":1}  (sorted keys, no spaces)
// Payload v2:  same plus "mach":["<sha256 fingerprint>", ...] (1-2 machines)
//              and "v":2 — the key only activates on a listed machine.
// Signature:   Ed25519 over the raw payload bytes, verified against the
//              Kravyn Audio public key embedded below. Same keys work on
//              Mac and Windows — one purchase, both platforms.
// Machine ID:  Windows reads the MachineGuid registry value
//              (HKLM\SOFTWARE\Microsoft\Cryptography\MachineGuid),
//              normalized (uppercase, whitespace/braces stripped); the
//              machine code is the lowercase SHA-256 hex of that string.
// Verification outcomes (Status): a v2 key whose "mach" contains this
// machine's code is Valid; a v2 key for other machines is WrongMachine;
// a signature-valid v1 key is LegacyKey (machine locking did not exist
// when it was issued — rejected, with a free-replacement message);
// anything else (bad signature, wrong product, malformed payload) is
// Invalid.
// Unlicensed:  3 completed trial separations (stored in app settings).
namespace Licensing
{
    enum class Status
    {
        Valid,         // v2, this machine is listed in "mach"
        Invalid,       // bad format/signature/product, or malformed v2
        LegacyKey,     // signature-valid v1 key (pre-machine-locking)
        WrongMachine   // v2 key locked to different machine(s)
    };

    struct LicenseInfo
    {
        Status status = Status::Invalid;
        bool valid = false;   // true only when status == Status::Valid
        juce::String name, email, serial, issued;
        // Set by storedLicense() only: the key verifies, but the hard
        // backstop has paused it (>90 days since the last successful
        // check-in). valid is false while paused — trial rules apply
        // until a check-in succeeds.
        bool staleCheckIn = false;
    };

    // Accepts a raw STEM1 key or a .stemlicense JSON document ({"key": "..."}).
    LicenseInfo parseAndVerify (const juce::String& input);

    // The user-facing sentence for an activation attempt with this
    // outcome (Valid gets a thank-you; the rest explain what to do).
    juce::String statusMessage (Status status);

    // This machine's code: the full SHA-256 fingerprint a buyer sends to
    // Kravyn Audio to get their key issued. Empty if no machine ID
    // source exists on this platform.
    juce::String machineCode();

    bool isLicensed();                       // a stored, verified key exists
    LicenseInfo storedLicense();             // info for the stored key (if valid)
    bool storeKey (const juce::String& key); // verify + persist; false unless Valid
    Status activateKey (const juce::String& key);  // storeKey with the outcome
    void clearKey();

    int trialUsed();
    int trialRemaining();                    // 3 - used, floored at 0
    void recordTrialSeparation();
    bool canSeparate();                      // licensed OR trial remaining

    // ------------------------------------------------------------ callback
    // License check-in ("callback"), same contract as the Mac client.
    // SOFT check-in: on launch and on activation, if the network is
    // reachable, POST {serial, mach, app:"rocsplit-windows", version}
    // to <licenseServerBaseUrl>/license/check. The response is
    // {"status":"ok"|"revoked"|"unknown"}; only "revoked" acts (stored
    // key cleared, back to trial). Any transport failure changes
    // nothing. Always asynchronous — never blocks startup or a
    // separation.
    // HARD BACKSTOP: the last successful check-in date is stored
    // (activation date until the first "ok"), alongside the highest
    // date ever seen, which never moves backward. If a licensed install
    // goes >90 days without a successful check-in, the license pauses
    // to trial until an "ok" check-in refreshes the date.
    // The server is not live yet; until it is, every check-in fails
    // soft, which is the expected behaviour.
    extern const char* const licenseServerBaseUrl;   // "https://kravynaudio.com"

    enum class CheckInResult
    {
        Ok,        // server answered "ok" — check-in date refreshed
        Revoked,   // server answered "revoked" — stored key was cleared
        Unknown,   // server answered "unknown" — no change
        Failed     // transport/parse failure or nothing to check in — no change
    };

    // Runs one soft check-in for the stored key (no-op result Failed
    // when no machine-valid key is stored). The callback fires on the
    // message thread after any state change has been applied.
    void checkInAsync (const juce::String& appVersion,
                       std::function<void (CheckInResult)> callback);
}
