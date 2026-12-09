#pragma once
#include <juce_core/juce_core.h>

// RocSplit diagnostic log — one design shared with the Mac app
// (RocLog.swift): a plain-text log the app writes as it works, so a
// beta tester can send it to Kravyn Audio when something breaks and
// we can see exactly what the app did on their machine.
//
//   Location:  %LOCALAPPDATA%\RocSplit\RocSplit.log
//              (falls back to the JUCE app-data folder where
//              LOCALAPPDATA is not set, e.g. Linux dev builds)
//   Format:    one line per event —
//              2026-12-08T18:30:00.123-05:00 [component] message
//   Rotation:  at ~2 MB the file is renamed to RocSplit.old.log
//              (one generation kept) and a fresh file starts.
//
// Privacy: no audio data, no license key text, no email addresses.
// License events log the verify OUTCOME and the serial / machine
// fingerprint only — testers send those to us anyway.
namespace RocLog
{
    juce::File logDirectory();
    juce::File logFile();

    // Append one event. Thread-safe; never throws.
    void log (const juce::String& component, const juce::String& message);

    // The last `maxLines` lines of a blob of text — used to log the
    // tail of a failed operation's output.
    juce::String tailLines (const juce::String& text, int maxLines = 30);

    // Copy the current log to the Desktop as
    // RocSplit-log-<YYYYMMDD-HHMM>.txt so the tester can attach it
    // to an email. Returns the copy, or an empty File when there is
    // no log to copy yet.
    juce::File saveCopyToDesktop();
}
