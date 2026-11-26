# RocSplit engine — vendored copy

engine.cpp / engine.h / stft.cpp / stft.h are a vendored copy of the
parity-proven engine in ~/workspace/rocsplit-plugin/engine-cpp
(verified against demucs apply_model, 2026-10-30), copied so this app
builds standalone from its own repo. One local patch: Separator::create
converts the model path to a wide string on Windows (ONNX Runtime
requires wchar_t paths there). Keep the copies in sync deliberately.
