// Licensing test harness — NOT part of the app build.
// Exercises Licensing.cpp end to end on Linux: machine code, the four
// verification outcomes (Valid / WrongMachine / LegacyKey / Invalid),
// the 90-day check-in backstop via the real settings file, and the
// soft check-in against the (not yet live) license server.
//
// Usage:
//   licensing_test machinecode            print this machine's fingerprint
//   licensing_test verify <keyfile>       verify a key file's contents
//   licensing_test activate <keyfile>     activateKey + report stored state
//   licensing_test stored                 report stored license state
//   licensing_test checkin                run one async check-in, report result
#include "../Source/Licensing.h"
#include <juce_events/juce_events.h>
#include <chrono>
#include <iostream>
#include <thread>

static const char* statusName (Licensing::Status s)
{
    switch (s)
    {
        case Licensing::Status::Valid:        return "Valid";
        case Licensing::Status::Invalid:      return "Invalid";
        case Licensing::Status::LegacyKey:    return "LegacyKey";
        case Licensing::Status::WrongMachine: return "WrongMachine";
    }
    return "?";
}

static const char* resultName (Licensing::CheckInResult r)
{
    switch (r)
    {
        case Licensing::CheckInResult::Ok:      return "Ok";
        case Licensing::CheckInResult::Revoked: return "Revoked";
        case Licensing::CheckInResult::Unknown: return "Unknown";
        case Licensing::CheckInResult::Failed:  return "Failed";
    }
    return "?";
}

static void printInfo (const char* tag, const Licensing::LicenseInfo& i)
{
    std::cout << tag << ": status=" << statusName (i.status)
              << " valid=" << (i.valid ? "true" : "false")
              << " stale=" << (i.staleCheckIn ? "true" : "false")
              << " name=\"" << i.name << "\" serial=\"" << i.serial << "\"\n";
}

static juce::String readKeyFile (const char* path)
{
    return juce::File (path).loadFileAsString().trim();
}

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::cout << "usage: licensing_test <machinecode|verify|activate|stored|checkin> [keyfile]\n";
        return 2;
    }

    const juce::String mode (argv[1]);

    if (mode == "machinecode")
    {
        std::cout << Licensing::machineCode() << "\n";
        return 0;
    }

    if (mode == "verify" && argc >= 3)
    {
        printInfo ("verify", Licensing::parseAndVerify (readKeyFile (argv[2])));
        return 0;
    }

    if (mode == "activate" && argc >= 3)
    {
        auto st = Licensing::activateKey (readKeyFile (argv[2]));
        std::cout << "activate: " << statusName (st) << "\n";
        printInfo ("stored", Licensing::storedLicense());
        std::cout << "isLicensed=" << (Licensing::isLicensed() ? "true" : "false")
                  << " canSeparate=" << (Licensing::canSeparate() ? "true" : "false")
                  << " trialRemaining=" << Licensing::trialRemaining() << "\n";
        return 0;
    }

    if (mode == "stored")
    {
        printInfo ("stored", Licensing::storedLicense());
        std::cout << "isLicensed=" << (Licensing::isLicensed() ? "true" : "false")
                  << " canSeparate=" << (Licensing::canSeparate() ? "true" : "false")
                  << " trialRemaining=" << Licensing::trialRemaining() << "\n";
        return 0;
    }

    if (mode == "checkin")
    {
        bool done = false;
        Licensing::CheckInResult result = Licensing::CheckInResult::Failed;
        auto* mm = juce::MessageManager::getInstance();
        std::thread watchdog ([&done, mm]
        {
            std::this_thread::sleep_for (std::chrono::seconds (12));
            if (! done)
                mm->stopDispatchLoop();
        });
        Licensing::checkInAsync ("1.0.0",
            [&done, &result, mm] (Licensing::CheckInResult r)
            {
                result = r;
                done = true;
                mm->stopDispatchLoop();
            });
        mm->runDispatchLoop();
        watchdog.join();
        std::cout << "checkin: done=" << (done ? "true" : "false")
                  << " result=" << resultName (result) << "\n";
        printInfo ("stored", Licensing::storedLicense());
        return 0;
    }

    std::cout << "unknown mode\n";
    return 2;
}
