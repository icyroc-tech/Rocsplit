# RocSplit — Windows edition (cross-platform app)

Kravyn Audio. The Mac flagship is the SwiftUI app (~/workspace/stem-sep);
this JUCE project is the **Windows edition**, built from the same design and
sharing two things with the Mac app and the RocSplit plugin project:

1. **The separation engine** — SCNet-large (plus the Spleeter blend for
   Best), the same engine the Mac app switched to on 2026-11-28. The C++
   engine in `engine/` is a port of the Mac's Python pipelines
   (`~/workspace/stem-sep/mac/separate_onnx.py`); both models are
   MIT-licensed. It replaced the previous ONNX core on 2026-12-08 —
   that core's weights are not cleared for commercial use, so they are
   out of the tree entirely.
2. **Licensing** — identical STEM1 keys. The C++ verifier in
   `Source/Licensing.cpp` + the vendored ed25519 (orlp, zlib-style license)
   was proven against a real keygen-issued key on 2026-10-29: valid key
   verifies, tampered payload rejected. **One key works on Mac + Windows.**
   Unlicensed = 3 trial separations, same as Mac.
   Machine locking (2026-12-08, both platforms): v2 keys carry a "mach"
   list of 1-2 machine fingerprints (SHA-256 of the normalized
   MachineGuid on Windows) and only activate on a listed machine. v1
   keys are rejected as legacy with a free-replacement message. The app
   shows "This PC's machine code" so buyers can send it in for their key.
   License callback (2026-12-08): a soft check-in on launch and on
   activation POSTs {serial, mach, app, version} to
   https://kravynaudio.com/license/check (one base-URL constant in
   Licensing.cpp); only a "revoked" answer acts (key cleared, back to
   trial), and any failure changes nothing. Hard backstop: 90 days
   without a successful check-in pauses the license to trial until one
   succeeds; stored dates never move backward. The server is not live
   yet, so check-ins fail soft by design.

## Status

- App shell COMPLETE: song picker + drag-drop, Best/Fast quality, stem
  toggles (vocals/drums/bass/other + instrumental), limiter toggle,
  output folder, progress + log, license activation + trial counter.
- Engine WIRED, swapped 2026-12-08: the C++ engine under `engine/` is a
  port of the Mac app's Python engine (SCNet-large + Spleeter blend),
  ONNX Runtime 1.20.1 is vendored under `third_party/` (Windows x64 from
  Microsoft's official NuGet package), and the models are in `model/`:
  `scnet-large.onnx` (~45 MB) and `spleeter/{vocals,drums,bass,other}.onnx`
  (~39 MB each) — all plain git files, no Git LFS. CMake links it all
  with `-DROCSPLIT_ENGINE_ONNX=1` (the default) and copies the ORT DLLs
  + models next to the executable after every build. The instrumental
  is summed from the RAW separation (drums+bass+other), never from the
  kept stems.
- Quality toggle: the Mac app's two tiers. Best = 0.75 * SCNet-large +
  0.25 * Spleeter (Mac "blend"); Fast = SCNet-large alone (Mac "scnet").
- Verified on Linux (2026-12-08): the FULL app (GUI + licensing +
  engine) compiled and linked clean, and the swapped engine was
  measured against the Mac Python reference on the same inputs —
  Fast/SCNet: correlation 1.000000 on every stem, max difference
  exactly 1 LSB of 16-bit; Best/blend: correlation >= 0.999998, max
  difference 2 LSB. The multi-segment overlap-add path was verified
  separately (correlation 1.000000) because a full-length real-model
  run exceeds this VM's memory. Licensing was verified end to end
  against keys signed with the real keygen key: v2 match / v2 wrong
  machine / v1 legacy / tampered invalid, the 90-day backstop, and a
  fail-soft check-in. That pass also caught a real bug in the old
  verifier (see ENGINE-SWAP-REPORT.md in the goal folder). NOT yet
  compiled on Windows — the first Windows compile proof is the GitHub
  Actions workflow (or a Windows PC running build.bat), and the first
  on-Windows separation run is the beta acceptance test.

## Build on a Windows PC

Needs Visual Studio 2022 ("Desktop development with C++"). Double-click
`build.bat` — first build downloads JUCE automatically. Output:
`build\RocSplit_artefacts\Release\RocSplit.exe`.

## Build with NO Windows PC (used for beta builds)

This folder includes `.github/workflows/build-windows.yml`. Push the project
to a GitHub repo → Actions tab → "Build Windows" → download the
**RocSplit-Windows** artifact (a zip with RocSplit.exe, onnxruntime.dll,
onnxruntime_providers_shared.dll, scnet-large.onnx, the spleeter/ model
folder + BETA-TESTING.txt). That zip is exactly what testers receive.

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
