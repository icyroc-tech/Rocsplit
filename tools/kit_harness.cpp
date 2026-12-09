// Console harness for the RocSplit kit-splitting engine (verification
// only — not part of the app build). Reads a 44.1 kHz stereo 16-bit
// PCM WAV (a drums stem), runs the MDX23C kit splitter, writes the
// six piece WAVs (16-bit, clamped to [-1, 1] like drumsplit.py) and
// prints per-piece RMS/peak so the output can be compared numerically
// against the Mac Python reference (drumsplit.py).
//
// Usage: kit_harness <modelDir> <input.wav> <outdir>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../engine/kit.h"

namespace {

bool readWav16(const std::string& path, std::vector<float>& interleaved,
               int64_t& numFrames) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> data;
    uint8_t buf[65536];
    size_t r;
    while ((r = std::fread(buf, 1, sizeof buf, f)) > 0)
        data.insert(data.end(), buf, buf + r);
    std::fclose(f);
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0)
        return false;
    size_t pos = 12;
    const int16_t* samples = nullptr;
    size_t numSamples = 0;
    int channels = 0, sampleRate = 0, bits = 0;
    while (pos + 8 <= data.size()) {
        const char* id = (const char*)data.data() + pos;
        const uint32_t size = *(const uint32_t*)(data.data() + pos + 4);
        if (std::memcmp(id, "fmt ", 4) == 0) {
            channels = *(const int16_t*)(data.data() + pos + 8 + 2);
            sampleRate = *(const int32_t*)(data.data() + pos + 8 + 4);
            bits = *(const int16_t*)(data.data() + pos + 8 + 14);
        } else if (std::memcmp(id, "data", 4) == 0) {
            samples = (const int16_t*)(data.data() + pos + 8);
            numSamples = size / 2;
        }
        pos += 8 + size + (size & 1);
    }
    if (!samples || channels != 2 || sampleRate != 44100 || bits != 16)
        return false;
    numFrames = (int64_t)(numSamples / 2);
    interleaved.resize(numSamples);
    for (size_t i = 0; i < numSamples; ++i)
        interleaved[i] = samples[i] / 32768.0f;
    return true;
}

void writeWav16(const std::string& path, const float* planarCh0,
                const float* planarCh1, int64_t numFrames) {
    std::vector<int16_t> pcm((size_t)numFrames * 2);
    for (int64_t i = 0; i < numFrames; ++i) {
        for (int c = 0; c < 2; ++c) {
            float v = c == 0 ? planarCh0[i] : planarCh1[i];
            v = std::max(-1.0f, std::min(1.0f, v));
            pcm[(size_t)2 * i + c] = (int16_t)(v * 32767.0f);
        }
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    const uint32_t dataSize = (uint32_t)pcm.size() * 2;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataSize);
    std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(2);
    u32(44100); u32(44100 * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(dataSize);
    std::fwrite(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: kit_harness <modelDir> <in.wav> <outdir>\n");
        return 2;
    }
    const std::string modelDir = argv[1];
    std::vector<float> interleaved;
    int64_t numFrames = 0;
    if (!readWav16(argv[2], interleaved, numFrames)) {
        std::fprintf(stderr, "could not read input WAV\n");
        return 1;
    }
    // Deinterleave to planar for the engine.
    std::vector<float> planar((size_t)2 * (size_t)numFrames);
    for (int64_t i = 0; i < numFrames; ++i) {
        planar[(size_t)i] = interleaved[(size_t)2 * i];
        planar[(size_t)numFrames + (size_t)i] = interleaved[(size_t)2 * i + 1];
    }
    std::string error;
    auto kit = rocsplit::KitSeparator::create(modelDir, &error);
    if (!kit) {
        std::fprintf(stderr, "create failed: %s\n", error.c_str());
        return 1;
    }
    std::vector<float> pieces((size_t)rocsplit::kNumKitPieces * 2
                              * (size_t)numFrames);
    if (!kit->split(planar.data(), (size_t)numFrames, pieces.data(), &error,
                    [](int done, int total) {
                        std::fprintf(stderr, "  progress %d/%d\n", done, total);
                    })) {
        std::fprintf(stderr, "split failed: %s\n", error.c_str());
        return 1;
    }
    const std::string outdir = argv[3];
    for (int p = 0; p < rocsplit::kNumKitPieces; ++p) {
        const float* ch0 = pieces.data() + ((size_t)p * 2 + 0) * (size_t)numFrames;
        const float* ch1 = pieces.data() + ((size_t)p * 2 + 1) * (size_t)numFrames;
        double sq = 0.0, peak = 0.0;
        for (int64_t i = 0; i < numFrames; ++i) {
            for (const float* ch : {ch0, ch1}) {
                sq += (double)ch[i] * ch[i];
                peak = std::max(peak, (double)std::abs(ch[i]));
            }
        }
        const double rms = std::sqrt(sq / (2.0 * (double)numFrames));
        std::printf("%s rms_db=%.2f peak=%.4f\n",
                    rocsplit::kitPieceName((rocsplit::KitPiece)p),
                    20.0 * std::log10(rms + 1e-12), peak);
        writeWav16(outdir + "/"
                       + rocsplit::kitPieceName((rocsplit::KitPiece)p) + ".wav",
                   ch0, ch1, numFrames);
    }
    return 0;
}
