#include "SeparatorEngine.h"

// Phase 2: the ONNX engine is linked. The proven C++ engine
// (engine/engine.cpp + engine/stft.cpp, vendored from the RocSplit plugin
// project's engine-cpp — parity vs demucs apply_model proven 2026-10-30)
// runs the HTDemucs core (model/htdemucs_core.onnx, shipped next to the
// executable); this file is the JUCE glue around it: decode + resample to
// 44.1 kHz stereo, trim, separate, write the kept stems, build the
// instrumental, and apply the optional lookahead limiter.
//
// INSTRUMENTAL RULE (Mac bug, 2026-11-13): the instrumental is summed from
// the RAW separation (drums+bass+other), never from the stems the user
// chose to keep as loose files — the kept-stems version silently skips the
// instrumental on a vocals+instrumental-only run. Acceptance case for the
// first build: vocals+instrumental checked, drums/bass/other unchecked,
// must still produce a full-length instrumental.wav.
//
// QUALITY: v1 ships the single proven htdemucs core for both Best and
// Fast (the htdemucs_ft core has not been exported yet), so the quality
// toggle currently selects the same model either way — noted in README.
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

juce::File findModelFile()
{
    const auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                            .getParentDirectory();
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const juce::File candidates[] = {
        exeDir.getChildFile ("htdemucs_core.onnx"),
        exeDir.getChildFile ("model").getChildFile ("htdemucs_core.onnx"),
        cwd.getChildFile ("htdemucs_core.onnx"),
        cwd.getChildFile ("model").getChildFile ("htdemucs_core.onnx"),
        // Running from a build tree: <root>/build/RocSplit_artefacts/<cfg>/
        exeDir.getParentDirectory().getParentDirectory().getParentDirectory()
            .getChildFile ("model").getChildFile ("htdemucs_core.onnx"),
    };
    for (const auto& f : candidates)
        if (f.existsAsFile())
            return f;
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
            message = error;
            return;
        }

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

        const auto model = findModelFile();
        if (! model.existsAsFile())
        {
            message = "Could not find the separation model (htdemucs_core.onnx) "
                      "next to the app. Re-extract the full RocSplit zip.";
            return;
        }

        report (0.03, "Loading model...");
        std::string createError;
        auto separator = rocsplit::Separator::create (
            model.getFullPathName().toStdString(), &createError);
        if (separator == nullptr)
        {
            message = "Model failed to load: " + juce::String (createError);
            return;
        }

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
        const bool separated = separator->separate (
            interleaved.data(), (size_t) numFrames, stems.data(), &sepError,
            [this] (int doneChunks, int totalChunks)
            {
                const double f = totalChunks > 0
                                     ? (double) doneChunks / (double) totalChunks
                                     : 0.0;
                report (0.05 + 0.87 * f,
                        "Separating... chunk " + juce::String (doneChunks)
                            + " of " + juce::String (totalChunks));
            });
        if (! separated)
        {
            message = "Separation failed: " + juce::String (sepError);
            return;
        }

        if (isCancelled())
        {
            message = "Cancelled.";
            return;
        }

        report (0.94, "Writing stems...");
        req.outputFolder.createDirectory();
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
                outputs.add (outFile);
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
            message = "Nothing was written — pick at least one stem or the instrumental.";
            return;
        }

        ok = true;
        message = "Done — " + juce::String (outputs.size()) + " file(s) written.";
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
          "vendored ONNX Runtime and HTDemucs core are included.",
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
