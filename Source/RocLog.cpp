#include "RocLog.h"

namespace RocLog
{
    namespace
    {
        juce::CriticalSection& logLock()
        {
            static juce::CriticalSection lock;
            return lock;
        }

        constexpr juce::int64 maxBytes = 2 * 1024 * 1024;
    }

    juce::File logDirectory()
    {
        // Spec location: %LOCALAPPDATA%\RocSplit. JUCE's
        // userApplicationDataDirectory is the ROAMING AppData folder
        // on Windows, so read LOCALAPPDATA directly there; elsewhere
        // (Linux dev/verification builds) fall back to the JUCE
        // app-data folder.
       #if JUCE_WINDOWS
        const auto local = juce::SystemStats::getEnvironmentVariable ("LOCALAPPDATA", {});
        if (local.isNotEmpty())
            return juce::File (local).getChildFile ("RocSplit");
       #endif
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("RocSplit");
    }

    juce::File logFile()
    {
        return logDirectory().getChildFile ("RocSplit.log");
    }

    void log (const juce::String& component, const juce::String& message)
    {
        // Keep every event on one physical line — captured output
        // can carry newlines, and a log that lies about its line
        // count helps nobody.
        const auto flat = message.replace ("\r\n", " ")
                                 .replace ("\n", " ")
                                 .replace ("\r", " ");
        const auto line = juce::Time::getCurrentTime().toISO8601 (true)
                          + " [" + component + "] " + flat + "\n";

        const juce::ScopedLock sl (logLock());
        auto dir = logDirectory();
        dir.createDirectory();
        auto file = logFile();
        if (file.existsAsFile() && file.getSize() > maxBytes)
        {
            auto old = dir.getChildFile ("RocSplit.old.log");
            old.deleteFile();
            file.moveFileTo (old);
        }
        file.appendText (line);
    }

    juce::String tailLines (const juce::String& text, int maxLines)
    {
        juce::StringArray lines;
        lines.addLines (text);
        if (lines.size() <= maxLines)
            return text;
        juce::StringArray tail;
        for (int i = lines.size() - maxLines; i < lines.size(); ++i)
            tail.add (lines[i]);
        return tail.joinIntoString ("\n");
    }

    juce::File saveCopyToDesktop()
    {
        auto src = logFile();
        if (! src.existsAsFile())
            return {};

        const auto now = juce::Time::getCurrentTime();
        const auto stamp = juce::String::formatted ("%04d%02d%02d-%02d%02d",
                                                    now.getYear(), now.getMonth() + 1,
                                                    now.getDayOfMonth(),
                                                    now.getHours(), now.getMinutes());
        auto dest = juce::File::getSpecialLocation (juce::File::userDesktopDirectory)
                        .getChildFile ("RocSplit-log-" + stamp + ".txt");
        dest.deleteFile();
        return src.copyFileTo (dest) ? dest : juce::File {};
    }
}
