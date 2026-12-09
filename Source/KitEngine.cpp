#include "KitEngine.h"
#include "RocLog.h"

// Kit-split glue: decode the drums stem to 44.1 kHz stereo, run the
// portable MDX23C engine (engine/kit.cpp), and write the six pieces
// as 16-bit WAVs — the same files the Mac's drumsplit.py writes
// (it clamps each piece to [-1, 1] and saves 16-bit PCM; so do we).
//
// A missing drum model is a loud, on-face failure, never a silent
// no-op: that silence is exactly how the Mac beta's missing-model bug
// presented on a tester's machine (stems fine, no kit folder, one
// transient status line), and this port is built to never repeat it.

#ifndef ROCSPLIT_ENGINE_ONNX
 #define ROCSPLIT_ENGINE_ONNX 0
#endif

#if ROCSPLIT_ENGINE_ONNX

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include "kit.h"

namespace {

// Finds the folder holding mdx23c-drumsep.onnx, searching the same
// places SeparatorEngine searches for the separation models.
juce::File findKitModelDir()
{
    const auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                            .getParentDirectory();
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const juce::File candidates[] = {
        exeDir,
        exeDir.getChildFile ("model"),
        cwd,
        cwd.getChildFile ("model"),
        exeDir.getParentDirectory().getParentDirectory().getParentDirectory()
            .getChildFile ("model"),
    };
    for (const auto& dir : candidates)
        if (dir.getChildFile ("mdx23c-drumsep.onnx").existsAsFile())
            return dir;
    return {};
}

// Reads any JUCE-supported audio file into a 44.1 kHz stereo buffer
// (same decode the separation path uses).
bool decodeToStereo44100 (const juce::File& file, juce::AudioBuffer<float>& out,
                          juce::String& error)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "Could not read the drums stem. WAV, MP3, FLAC and M4A are supported.";
        return false;
    }

    const int srcChannels = (int) reader->numChannels;
    const auto srcLength = (int) reader->lengthInSamples;
    if (srcChannels < 1 || srcLength < 1)
    {
        error = "That drums stem appears to be empty.";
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

bool writeWav16 (const juce::File& file, const juce::AudioBuffer<float>& buffer,
                 double sampleRate)
{
    file.deleteFile();
    std::unique_ptr<juce::FileOutputStream> stream (file.createOutputStream());
    if (stream == nullptr)
        return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (
        wav.createWriterFor (stream.get(), sampleRate, 2, 16, {}, 0));
    if (writer == nullptr)
        return false;
    stream.release();  // writer owns the stream now
    return writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
}

class KitWorker final : public juce::Thread
{
public:
    KitWorker (KitEngine::Request reqIn,
               KitEngine::ProgressFn progressIn,
               KitEngine::DoneFn doneIn,
               std::function<bool()> isCancelledIn,
               std::function<void()> onFinishedIn)
        : juce::Thread ("RocSplitKitSplit"),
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
        juce::Array<juce::File> pieces;
        runImpl (ok, message, pieces);
        onFinished();
        done (ok, message, pieces);
    }

private:
    void report (double fraction, const juce::String& status)
    {
        if (progress)
            progress (fraction, status);
    }

    void runImpl (bool& ok, juce::String& message, juce::Array<juce::File>& pieces)
    {
        RocLog::log ("kit", "split kit requested");
        RocLog::log ("kit", "drums stem: " + req.drumsFile.getFullPathName());

        const auto modelDir = findKitModelDir();
        if (! modelDir.isDirectory())
        {
            RocLog::log ("kit", "model check: mdx23c-drumsep.onnx -> MISSING "
                                "(searched next to the app, model/ subfolder, "
                                "working directory)");
            RocLog::log ("kit", "not started: drum model missing");
            message = "The Split Drums model (mdx23c-drumsep.onnx) isn't next "
                      "to the app \xe2\x80\x94 kit split can't run. Re-extract "
                      "the full RocSplit zip.";
            return;
        }
        const auto modelFile = modelDir.getChildFile ("mdx23c-drumsep.onnx");
        RocLog::log ("kit", "model check: " + modelFile.getFullPathName()
                            + " -> FOUND ("
                            + juce::File::descriptionOfSizeInBytes (modelFile.getSize())
                            + ")");

        report (0.0, "Reading drums stem...");
        juce::AudioBuffer<float> drums;
        juce::String error;
        if (! decodeToStereo44100 (req.drumsFile, drums, error))
        {
            RocLog::log ("kit", "decode failed: " + error);
            message = error;
            return;
        }
        const int numFrames = drums.getNumSamples();
        RocLog::log ("kit", "drums stem decoded: "
                            + juce::String (numFrames / (double) rocsplit::kSampleRate, 1)
                            + "s at 44.1 kHz stereo");

        if (isCancelled())
        {
            RocLog::log ("kit", "stopped by user");
            message = "Drum split stopped.";
            return;
        }

        std::string createError;
        auto splitter = rocsplit::KitSeparator::create (
            modelDir.getFullPathName().toStdString(), &createError);
        if (splitter == nullptr)
        {
            RocLog::log ("kit", "model failed to load: " + juce::String (createError));
            message = "Split Drums model failed to load: " + juce::String (createError);
            return;
        }
        RocLog::log ("kit", "model loaded");

        // Planar for the engine.
        std::vector<float> planar ((size_t) rocsplit::kChannels * (size_t) numFrames);
        for (int ch = 0; ch < rocsplit::kChannels; ++ch)
            std::memcpy (planar.data() + (size_t) ch * (size_t) numFrames,
                         drums.getReadPointer (ch),
                         sizeof (float) * (size_t) numFrames);

        std::vector<float> pieceData ((size_t) rocsplit::kNumKitPieces
                                      * rocsplit::kChannels * (size_t) numFrames);
        std::string splitError;
        report (0.03, "Splitting drums...");
        RocLog::log ("kit", "target folder: " + req.kitFolder.getFullPathName());
        const bool split = splitter->split (
            planar.data(), (size_t) numFrames, pieceData.data(), &splitError,
            [this] (int doneChunks, int totalChunks)
            {
                if (doneChunks % 10 == 0 || doneChunks == totalChunks)
                    RocLog::log ("kit", "step " + juce::String (doneChunks)
                                        + " of " + juce::String (totalChunks));
                const double f = totalChunks > 0
                                     ? (double) doneChunks / (double) totalChunks
                                     : 0.0;
                report (0.03 + 0.9 * f,
                        "Splitting drums... step " + juce::String (doneChunks)
                            + " of " + juce::String (totalChunks));
            });
        if (! split)
        {
            RocLog::log ("kit", "FAILED \xe2\x80\x94 " + juce::String (splitError));
            message = "Split Drums failed: " + juce::String (splitError);
            return;
        }

        if (isCancelled())
        {
            RocLog::log ("kit", "stopped by user");
            message = "Drum split stopped.";
            return;
        }

        report (0.95, "Writing kit pieces...");
        const auto dirResult = req.kitFolder.createDirectory();
        if (dirResult.failed())
        {
            RocLog::log ("kit", "could not create kit folder "
                                + req.kitFolder.getFullPathName()
                                + ": " + dirResult.getErrorMessage());
            message = "Could not create the kit folder: "
                      + dirResult.getErrorMessage();
            return;
        }
        RocLog::log ("kit", "kit folder ready: "
                            + req.kitFolder.getFullPathName());

        for (int p = 0; p < rocsplit::kNumKitPieces; ++p)
        {
            const auto name = juce::String (rocsplit::kitPieceName (
                (rocsplit::KitPiece) p));
            juce::AudioBuffer<float> b (2, numFrames);
            for (int ch = 0; ch < 2; ++ch)
            {
                // drumsplit.py clamps each piece to [-1, 1] before
                // writing its 16-bit WAV; mirror that here.
                const float* src = pieceData.data()
                    + ((size_t) p * rocsplit::kChannels + (size_t) ch)
                          * (size_t) numFrames;
                float* dst = b.getWritePointer (ch);
                for (int i = 0; i < numFrames; ++i)
                    dst[i] = juce::jlimit (-1.0f, 1.0f, src[i]);
            }
            const auto outFile = req.kitFolder.getChildFile (name + ".wav");
            if (writeWav16 (outFile, b, rocsplit::kSampleRate))
            {
                pieces.add (outFile);
                RocLog::log ("kit", "wrote " + name + ".wav");
            }
            else
            {
                RocLog::log ("kit", "FAILED to write " + outFile.getFullPathName());
            }
        }

        if (pieces.size() != rocsplit::kNumKitPieces)
        {
            RocLog::log ("kit", "FAILED \xe2\x80\x94 only "
                                + juce::String (pieces.size()) + " of "
                                + juce::String (rocsplit::kNumKitPieces)
                                + " pieces written; kit folder exists: "
                                + juce::String (req.kitFolder.isDirectory() ? 1 : 0));
            message = "Split Drums wrote only " + juce::String (pieces.size())
                      + " of 6 pieces \xe2\x80\x94 check the log.";
            return;
        }

        ok = true;
        message = "Drums split done \xe2\x80\x94 kick, snare, toms, hi-hat, ride "
                  "and crash are in the \xe2\x80\x9c"
                  + req.kitFolder.getFileName()
                  + "\xe2\x80\x9d folder.";
        RocLog::log ("kit", "done \xe2\x80\x94 " + juce::String (pieces.size())
                            + " piece(s) in " + req.kitFolder.getFullPathName());
        report (1.0, message);
    }

    std::function<bool()> isCancelled;
    std::function<void()> onFinished;
    KitEngine::Request req;
    KitEngine::ProgressFn progress;
    KitEngine::DoneFn done;
};

}  // namespace
#endif  // ROCSPLIT_ENGINE_ONNX

void KitEngine::start (Request request, ProgressFn progress, DoneFn done)
{
    if (running)
    {
        done (false, "A kit split is already running.", {});
        return;
    }

   #if ! ROCSPLIT_ENGINE_ONNX
    juce::ignoreUnused (request, progress);
    done (false,
          "Split Drums engine is not linked in this build. "
          "Build with -DROCSPLIT_ENGINE_ONNX=1 (CMake default) so the "
          "vendored ONNX Runtime and MDX23C engine are included.",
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
    worker = std::make_unique<KitWorker> (
        std::move (request), std::move (progress), std::move (done),
        [this] { return cancelled.load(); },
        [this] { running = false; });
    worker->startThread();
   #endif
}

void KitEngine::cancel()
{
    cancelled = true;
}
