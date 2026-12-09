#include "SeparatorEngine.h"
#include "RocLog.h"

// Phase 2: the ONNX engine is linked. The C++ engine (engine/engine.cpp
// + engine/stft.cpp) runs SCNet-large — and, for Best, the Spleeter
// blend — from the model files shipped next to the executable
// (scnet-large.onnx + spleeter/), replicating the Mac app's engine
// (~/workspace/stem-sep/mac/separate_onnx.py). This file is the JUCE
// glue around it: decode + resample to 44.1 kHz stereo, trim, separate,
// write the kept stems, build the instrumental, and apply the optional
// lookahead limiter. (The previous engine core this replaced was
// removed 2026-12-08: its weights are not cleared for commercial use.)
//
// INSTRUMENTAL RULE (Mac bug, 2026-11-13): the instrumental is summed from
// the RAW separation (drums+bass+other), never from the stems the user
// chose to keep as loose files — the kept-stems version silently skips the
// instrumental on a vocals+instrumental-only run. Acceptance case for the
// first build: vocals+instrumental checked, drums/bass/other unchecked,
// must still produce a full-length instrumental.wav.
//
// QUALITY: Best and Fast are the Mac app's two tiers — Best blends
// SCNet-large with Spleeter (0.75/0.25), Fast is SCNet-large alone.
//
// Build with -DROCSPLIT_ENGINE_ONNX=1 (the default in CMakeLists.txt now
// that ONNX Runtime is vendored under third_party/).
#ifndef ROCSPLIT_ENGINE_ONNX
 #define ROCSPLIT_ENGINE_ONNX 0
#endif

#if ROCSPLIT_ENGINE_ONNX

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include "engine.h"

namespace {

// Finds the folder holding the engine models (scnet-large.onnx, plus
// spleeter/ for Best), searching next to the executable, in a model/
// subfolder, in the working directory, and in the source tree when
// running from a build folder.
juce::File findModelDir()
{
    const auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                            .getParentDirectory();
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const juce::File candidates[] = {
        exeDir,
        exeDir.getChildFile ("model"),
        cwd,
        cwd.getChildFile ("model"),
        // Running from a build tree: <root>/build/RocSplit_artefacts/<cfg>/
        exeDir.getParentDirectory().getParentDirectory().getParentDirectory()
            .getChildFile ("model"),
    };
    for (const auto& dir : candidates)
        if (dir.getChildFile ("scnet-large.onnx").existsAsFile())
            return dir;
    return {};
}

// Reads any JUCE-supported audio file into a 44.1 kHz stereo buffer.
bool decodeToStereo44100 (const juce::File& file, juce::AudioBuffer<float>& out,
                          juce::String& error)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Could not read that file. WAV, MP3, FLAC and M4A are supported.";
        return false;
    }

    const int srcChannels = (int) reader->numChannels;
    const auto srcLength = (int) reader->lengthInSamples;
    if (srcChannels < 1 || srcLength < 1)
    {
        error = "That file appears to be empty.";
        return false;
    }

    juce::AudioBuffer<float> src (srcChannels, srcLength);
    reader->read (&src, 0, srcLength, 0, true, srcChannels > 1);

    juce::AudioBuffer<float> stereo (2, srcLength);
    stereo.copyFrom (0, 0, src, 0, 0, srcLength);
    stereo.copyFrom (1, 0, src, srcChannels > 1 ? 1 : 0, 0, srcLength);

    if (std::abs (reader->sampleRate - (double) rocsplit::kSampleRate) < 0.5)
    {
        out = std::move (stereo);
        return true;
    }

    const double ratio = reader->sampleRate / (double) rocsplit::kSampleRate;
    const int outLength = (int) std::ceil (srcLength / ratio);
    out.setSize (2, outLength);
    for (int ch = 0; ch < 2; ++ch)
    {
        juce::LagrangeInterpolator interp;
        interp.reset();
        interp.process (ratio, stereo.getReadPointer (ch),
                        out.getWritePointer (ch), outLength, srcLength, false);
    }
    return true;
}

// Simple stereo-linked lookahead limiter: 5 ms lookahead, ~120 ms release,
// gain reduction driven by the louder channel so the image never shifts.
void applyLimiter (juce::AudioBuffer<float>& buffer, double ceilingDb,
                   double sampleRate)
{
    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0)
        return;

    const float ceiling = (float) std::pow (10.0, ceilingDb / 20.0);
    const int lookahead = juce::jmax (1, (int) (0.005 * sampleRate));
    const float releaseCoef =
        (float) std::exp (-1.0 / (0.120 * sampleRate));

    std::vector<float> peaks ((size_t) numSamples);
    for (int i = 0; i < numSamples; ++i)
        peaks[(size_t) i] = juce::jmax (std::abs (buffer.getSample (0, i)),
                                        std::abs (buffer.getSample (1, i)));

    float gain = 1.0f;
    for (int i = 0; i < numSamples; ++i)
    {
        const int ahead = juce::jmin (i + lookahead, numSamples - 1);
        const float peak = peaks[(size_t) ahead];
        const float target = peak > ceiling ? ceiling / peak : 1.0f;
        gain = target < gain ? target
                             : gain + (1.0f - gain) * (1.0f - releaseCoef);
        if (gain < 0.999f)
            for (int ch = 0; ch < 2; ++ch)
                buffer.setSample (ch, i, buffer.getSample (ch, i) * gain);
    }
}

bool writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer,
               double sampleRate)
{
    file.deleteFile();
    std::unique_ptr<juce::FileOutputStream> stream (file.createOutputStream());
    if (stream == nullptr)
        return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (
        wav.createWriterFor (stream.get(), sampleRate, 2, 24, {}, 0));
    if (writer == nullptr)
        return false;
    stream.release();  // writer owns the stream now
    return writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
}

class SeparatorWorker final : public juce::Thread
{
public:
    SeparatorWorker (SeparatorEngine::Request reqIn,
                     SeparatorEngine::ProgressFn progressIn,
                     SeparatorEngine::DoneFn doneIn,
                     std::function<bool()> isCancelledIn,
                     std::function<void()> onFinishedIn)
        : juce::Thread ("RocSplitSeparator"),
          req (std::move (reqIn)), progress (std::move (progressIn)),
          done (std::move (doneIn)),
          isCancelled (std::move (isCancelledIn)),
          onFinished (std::move (onFinishedIn))
    {
    }

    void run() override
    {
        bool ok = false;
        juce::String message;
        juce::Array<juce::File> outputs;
        runImpl (ok, message, outputs);
        onFinished();
        done (ok, message, outputs);
    }

private:
    void report (double fraction, const juce::String& status)
    {
        if (progress)
            progress (fraction, status);
    }

    void runImpl (bool& ok, juce::String& message, juce::Array<juce::File>& outputs)
    {
        report (0.0, "Reading song...");
        juce::AudioBuffer<float> song;
        juce::String error;
        if (! decodeToStereo44100 (req.inputFile, song, error))
        {
            RocLog::log ("engine", "decode failed for " + req.inputFile.getFileName()
                                   + ": " + error);
            message = error;
            return;
        }
        RocLog::log ("engine", "decoded " + req.inputFile.getFileName() + " ("
                               + juce::String (song.getNumSamples() / (double) rocsplit::kSampleRate, 1)
                               + "s at 44.1 kHz stereo)");

        // Trim in/out (seconds at 44.1 kHz; 0/0 = full song).
        const int total = song.getNumSamples();
        int startSample = juce::jlimit (0, total, (int) (req.trimInSec * rocsplit::kSampleRate));
        int endSample = req.trimOutSec > 0.0
                            ? juce::jlimit (0, total, (int) (req.trimOutSec * rocsplit::kSampleRate))
                            : total;
        if (endSample <= startSample)
        {
            startSample = 0;
            endSample = total;
        }
        const int numFrames = endSample - startSample;

        if (isCancelled())
        {
            message = "Cancelled.";
            return;
        }

        const auto modelDir = findModelDir();
        if (! modelDir.isDirectory())
        {
            RocLog::log ("engine", "model folder not found (scnet-large.onnx) — searched "
                                   "next to the app, model/ subfolder, working directory");
            message = "Could not find the separation models (scnet-large.onnx) "
                      "next to the app. Re-extract the full RocSplit zip.";
            return;
        }
        RocLog::log ("engine", "model folder: " + modelDir.getFullPathName());

        report (0.03, "Loading model...");
        std::string createError;
        auto separator = rocsplit::Separator::create (
            modelDir.getFullPathName().toStdString(),
            req.bestQuality ? rocsplit::Quality::Best : rocsplit::Quality::Fast,
            &createError);
        if (separator == nullptr)
        {
            RocLog::log ("engine", "model failed to load: " + juce::String (createError));
            message = "Model failed to load: " + juce::String (createError);
            return;
        }
        RocLog::log ("engine", "model loaded ("
                               + juce::String (req.bestQuality ? "Best" : "Fast") + ")");

        // Interleave for the engine.
        std::vector<float> interleaved ((size_t) numFrames * 2);
        for (int i = 0; i < numFrames; ++i)
        {
            interleaved[(size_t) 2 * i]     = song.getSample (0, startSample + i);
            interleaved[(size_t) 2 * i + 1] = song.getSample (1, startSample + i);
        }

        std::vector<float> stems ((size_t) rocsplit::kNumStems * rocsplit::kChannels
                                  * (size_t) numFrames);
        std::string sepError;
        report (0.05, "Separating...");
        RocLog::log ("engine", "separating " + juce::String (numFrames / (double) rocsplit::kSampleRate, 1)
                               + "s of audio...");
        const bool separated = separator->separate (
            interleaved.data(), (size_t) numFrames, stems.data(), &sepError,
            [this] (int doneChunks, int totalChunks)
            {
                // Step markers for the log: every 10th work unit and
                // the last one, so the log shows how far a stuck or
                // crashed run actually got.
                if (doneChunks % 10 == 0 || doneChunks == totalChunks)
                    RocLog::log ("engine", "step " + juce::String (doneChunks)
                                           + " of " + juce::String (totalChunks));
                const double f = totalChunks > 0
                                     ? (double) doneChunks / (double) totalChunks
                                     : 0.0;
                report (0.05 + 0.87 * f,
                        "Separating... step " + juce::String (doneChunks)
                            + " of " + juce::String (totalChunks));
            });
        if (! separated)
        {
            RocLog::log ("engine", "separation failed: " + juce::String (sepError));
            message = "Separation failed: " + juce::String (sepError);
            return;
        }
        RocLog::log ("engine", "separation complete");

        if (isCancelled())
        {
            message = "Cancelled.";
            return;
        }

        report (0.94, "Writing stems...");
        const auto dirResult = req.outputFolder.createDirectory();
        if (dirResult.failed())
            RocLog::log ("engine", "could not create output folder "
                                   + req.outputFolder.getFullPathName()
                                   + ": " + dirResult.getErrorMessage());
        const auto baseName = req.inputFile.getFileNameWithoutExtension();

        auto stemBuffer = [&] (rocsplit::Stem stem)
        {
            juce::AudioBuffer<float> b (2, numFrames);
            for (int ch = 0; ch < 2; ++ch)
                b.copyFrom (ch, 0,
                            stems.data()
                                + ((size_t) (int) stem * rocsplit::kChannels + (size_t) ch)
                                      * (size_t) numFrames,
                            numFrames);
            return b;
        };

        auto emit = [&] (const juce::String& suffix, juce::AudioBuffer<float>& b)
        {
            if (req.limiterOn)
                applyLimiter (b, req.limiterCeilingDb, rocsplit::kSampleRate);
            juce::File outFile = req.outputFolder.getChildFile (
                baseName + suffix + ".wav");
            if (writeWav (outFile, b, rocsplit::kSampleRate))
            {
                outputs.add (outFile);
                RocLog::log ("engine", "wrote " + outFile.getFileName());
            }
            else
            {
                RocLog::log ("engine", "FAILED to write " + outFile.getFullPathName());
            }
        };

        if (req.stemsDrums)  { auto b = stemBuffer (rocsplit::Stem::Drums);  emit ("_drums", b); }
        if (req.stemsBass)   { auto b = stemBuffer (rocsplit::Stem::Bass);   emit ("_bass", b); }
        if (req.stemsOther)  { auto b = stemBuffer (rocsplit::Stem::Other);  emit ("_other", b); }
        if (req.stemsVocals) { auto b = stemBuffer (rocsplit::Stem::Vocals); emit ("_vocals", b); }

        if (req.instrumental)
        {
            // RAW separation sum (drums+bass+other) — deliberately NOT the
            // kept stems above; see the instrumental rule at the top.
            juce::AudioBuffer<float> inst (2, numFrames);
            inst.clear();
            for (auto stem : { rocsplit::Stem::Drums, rocsplit::Stem::Bass,
                               rocsplit::Stem::Other })
                for (int ch = 0; ch < 2; ++ch)
                    inst.addFrom (ch, 0,
                                  stems.data()
                                      + ((size_t) (int) stem * rocsplit::kChannels + (size_t) ch)
                                            * (size_t) numFrames,
                                  numFrames);
            emit ("_instrumental", inst);
        }

        if (outputs.isEmpty())
        {
            RocLog::log ("engine", "nothing was written (no stems selected, or every write failed)");
            message = "Nothing was written — pick at least one stem or the instrumental.";
            return;
        }

        ok = true;
        message = "Done — " + juce::String (outputs.size()) + " file(s) written.";
        RocLog::log ("engine", message + " Output folder: "
                                       + req.outputFolder.getFullPathName());
        report (1.0, message);
    }

    std::function<bool()> isCancelled;
    std::function<void()> onFinished;
    SeparatorEngine::Request req;
    SeparatorEngine::ProgressFn progress;
    SeparatorEngine::DoneFn done;
};

}  // namespace
#endif  // ROCSPLIT_ENGINE_ONNX

void SeparatorEngine::start (Request request, ProgressFn progress, DoneFn done)
{
    if (running)
    {
        done (false, "A separation is already running.", {});
        return;
    }

   #if ! ROCSPLIT_ENGINE_ONNX
    juce::ignoreUnused (request, progress);
    done (false,
          "Separation engine is not linked in this build. "
          "Build with -DROCSPLIT_ENGINE_ONNX=1 (CMake default) so the "
          "vendored ONNX Runtime and SCNet engine are included.",
          {});
    return;
   #else
    if (worker != nullptr)
    {
        worker->stopThread (2000);
        worker.reset();
    }

    running = true;
    cancelled = false;
    worker = std::make_unique<SeparatorWorker> (
        std::move (request), std::move (progress), std::move (done),
        [this] { return cancelled.load(); },
        [this] { running = false; });
    worker->startThread();
   #endif
}

void SeparatorEngine::cancel()
{
    cancelled = true;
}
