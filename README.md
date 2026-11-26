# RocSplit — Windows edition (cross-platform app)

Kravyn Audio. The Mac flagship is the SwiftUI app (~/workspace/stem-sep);
this JUCE project is the **Windows edition**, built from the same design and
sharing two things with the Mac app and the RocSplit plugin project:

1. **The separation engine** — the ONNX HTDemucs core proven 2026-10-29 in
   `~/workspace/rocsplit-plugin/onnx/` (host owns STFT/iSTFT + Demucs chunk
   weighting). Wiring it in is phase 2, shared with the plugin.
2. **Licensing** — identical STEM1 keys. The C++ verifier in
   `Source/Licensing.cpp` + the vendored ed25519 (orlp, zlib-style license)
   was proven against a real keygen-issued key on 2026-10-29: valid key
   verifies, tampered payload rejected. **One key works on Mac + Windows.**
   Unlicensed = 3 trial separations, same as Mac.

## Status

- App shell COMPLETE: song picker + drag-drop, Best/Fast quality, stem
  toggles (vocals/drums/bass/other + instrumental), limiter toggle,
  output folder, progress + log, license activation + trial counter.
- Engine WIRED (2026-11-25 build pass): the proven C++ engine is vendored
  under `engine/` (copy of the plugin project's engine-cpp, parity-proven
  2026-10-30), ONNX Runtime 1.20.1 is vendored under `third_party/`
  (Windows x64 from Microsoft's official NuGet package), and the HTDemucs
  core model is in `model/` (the `.data` weights are in Git LFS — they
  exceed GitHub's 100 MB file limit). CMake links it all with
  `-DROCSPLIT_ENGINE_ONNX=1` (the default) and copies the ORT DLLs + model
  next to the executable after every build. The instrumental is summed
  from the RAW separation (drums+bass+other), never from the kept stems.
- Quality toggle: v1 ships the single proven htdemucs core for both Best
  and Fast — the htdemucs_ft core has not been exported yet, so the two
  settings currently run the same model.
- Verified on Linux (2026-11-25): the vendored engine + model separate a
  real clip (stem-sum correlation 0.9997 vs the input); the shipping
  SeparatorEngine glue ran end to end — a vocals+instrumental-only run
  produced a full-length instrumental.wav from the raw separation; and
  the FULL app (GUI + licensing + engine) compiled and linked clean.
  That first-ever compile caught one latent shell bug, now fixed:
  Licensing.cpp uses juce::PropertiesFile, which lives in the
  juce_data_structures module the project never linked. NOT yet compiled
  on Windows — the first Windows compile proof is the GitHub Actions
  workflow (or a Windows PC running build.bat), and the first
  on-Windows separation run is the beta acceptance test.

## Build on a Windows PC

Needs Visual Studio 2022 ("Desktop development with C++"). Double-click
`build.bat` — first build downloads JUCE automatically. Output:
`build\RocSplit_artefacts\Release\RocSplit.exe`.

## Build with NO Windows PC (used for beta builds)

This folder includes `.github/workflows/build-windows.yml`. Push the project
to a GitHub repo → Actions tab → "Build Windows" → download the
**RocSplit-Windows** artifact (a zip with RocSplit.exe, onnxruntime.dll,
onnxruntime_providers_shared.dll, the model files + BETA-TESTING.txt).
That zip is exactly what testers receive. The workflow checks out Git LFS
(the model weights), so the push must go through with Git LFS installed.

## Building on Linux (development check only)

The Windows runtime is vendored in-tree; a Linux ONNX Runtime is not (the
repo targets Windows). Point CMake at any ONNX Runtime 1.20.1 Linux x64
root: `cmake -B build-linux -DROCSPLIT_ORT_DIR=/path/to/onnxruntime-linux-x64-1.20.1`.

## Beta testing

- Testers unzip and run RocSplit.exe. The beta is unsigned, so Windows
  SmartScreen shows "Windows protected your PC" → **More info → Run anyway**
  (BETA-TESTING.txt explains this to them). A code-signing certificate
  removes the warning for the paid release.
- Testers get 3 free separations built in — no key needed to start. Issue
  STEM1 keys from the usual keygen to testers you want unlimited.
- Delivery options: direct download link (Drive), or a free Gumroad
  "RocSplit Beta" product (collects emails = your launch list).

## Later (parity with the Mac app)

Trim in/out, key/BPM + chords, chord MIDI + sheet export, guitar view,
full-song transcription, looper — in that order, after the core separation
ships and testers confirm it runs on real Windows machines.
