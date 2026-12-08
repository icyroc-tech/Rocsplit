# RocSplit engine

engine.cpp / engine.h / stft.cpp / stft.h are a C++ port of the Mac
app's ONNX separation engine (~/workspace/stem-sep/mac/separate_onnx.py
with run_large.py + run_blend.py), written 2026-12-08 so the Windows
edition runs the same engine as the Mac:

- Fast: SCNet-large alone — mono mean/std standardization, 485,100-
  sample segments at a 0.5 step with linear crossfades, windowless
  normalized STFT/iSTFT around the SCNet graph.
- Best: 0.75 * SCNet-large + 0.25 * Spleeter 4stems — Hann-STFT
  magnitude models, soft ratio masks with the model card's band
  extension, per-stem blend with the 0.999/peak safety scale.

Both models are MIT-licensed (SCNet-large: starrytong/SCNet issue #35;
Spleeter 4stems: the Spleeter JOSS paper). Model files live in
../model/: scnet-large.onnx and spleeter/{vocals,drums,bass,other}.onnx,
copied from the shipped Mac app bundle.

This REPLACES the previous engine vendored here before 2026-12-08
(a copy of ~/workspace/rocsplit-plugin/engine-cpp): that model's
weights are not cleared for commercial use ("provided only for
scientific purposes"), so the model files and every reference to
them were removed. The plugin project's copy still exists upstream;
the two engines are deliberately no longer in sync — do not
re-vendor that engine into this app.

Parity vs the Mac Python reference is verified on Linux with the
console harness (per-stem correlation / RMS on a test song); see the
engine swap report in the project history.
