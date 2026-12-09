cmake_minimum_required(VERSION 3.22)
project(RocSplitApp VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        7.0.12
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

# RocSplit — cross-platform standalone app (Windows first, macOS from same code).
# The Mac flagship stays the SwiftUI app; this project is the Windows edition
# and shares the ONNX separation engine work with the RocSplit plugin project.
juce_add_gui_app(RocSplit
    PRODUCT_NAME            "RocSplit"
    COMPANY_NAME            "Kravyn Audio"
    BUNDLE_ID               com.kravynaudio.rocsplitapp
    PLUGIN_MANUFACTURER_CODE Krav
    PLUGIN_CODE             RcSp)

# --- Separation engine (ONNX Runtime + SCNet-large core) ------------------
# The C++ engine (engine/, a port of the Mac app's separate_onnx.py
# pipelines) links ONNX Runtime 1.20.1, vendored per platform under
# third_party/. ROCSPLIT_ORT_DIR can be pointed elsewhere (e.g. a system
# ONNX Runtime).
option(ROCSPLIT_ENGINE_ONNX "Link the ONNX separation engine" ON)
if(WIN32)
    set(ROCSPLIT_ORT_DIR_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime-win-x64-1.20.1")
else()
    set(ROCSPLIT_ORT_DIR_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime-linux-x64-1.20.1")
endif()
set(ROCSPLIT_ORT_DIR "${ROCSPLIT_ORT_DIR_DEFAULT}"
    CACHE PATH "ONNX Runtime root (include/ + lib/)")
set(ROCSPLIT_MODEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/model"
    CACHE PATH "Folder holding scnet-large.onnx and the spleeter/ stem models")

target_sources(RocSplit PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/Licensing.cpp
    Source/RocLog.cpp
    Source/SeparatorEngine.cpp
    Source/KitEngine.cpp
    Source/ed25519/add_scalar.c
    Source/ed25519/fe.c
    Source/ed25519/ge.c
    Source/ed25519/key_exchange.c
    Source/ed25519/keypair.c
    Source/ed25519/sc.c
    Source/ed25519/seed.c
    Source/ed25519/sha512.c
    Source/ed25519/sign.c
    Source/ed25519/verify.c)

target_compile_definitions(RocSplit PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:RocSplit,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:RocSplit,JUCE_VERSION>")

target_link_libraries(RocSplit PRIVATE
    juce::juce_core
    juce::juce_cryptography
    juce::juce_data_structures
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_audio_basics
    juce::juce_audio_formats
    juce::juce_audio_utils
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

if(ROCSPLIT_ENGINE_ONNX)
    if(NOT EXISTS "${ROCSPLIT_ORT_DIR}/include/onnxruntime_cxx_api.h")
        message(FATAL_ERROR
            "ONNX Runtime not found at ROCSPLIT_ORT_DIR=${ROCSPLIT_ORT_DIR}. "
            "The vendored per-platform runtime lives under third_party/; "
            "see README.md.")
    endif()

    target_sources(RocSplit PRIVATE
        engine/engine.cpp
        engine/kit.cpp
        engine/stft.cpp)
    target_include_directories(RocSplit PRIVATE
        engine
        "${ROCSPLIT_ORT_DIR}/include")
    target_compile_definitions(RocSplit PRIVATE ROCSPLIT_ENGINE_ONNX=1)

    if(WIN32)
        target_link_libraries(RocSplit PRIVATE "${ROCSPLIT_ORT_DIR}/lib/onnxruntime.lib")
        # Ship the runtime DLLs and the models next to RocSplit.exe.
        add_custom_command(TARGET RocSplit POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ROCSPLIT_ORT_DIR}/lib/onnxruntime.dll"
                "${ROCSPLIT_ORT_DIR}/lib/onnxruntime_providers_shared.dll"
                "${ROCSPLIT_MODEL_DIR}/scnet-large.onnx"
                "${ROCSPLIT_MODEL_DIR}/mdx23c-drumsep.onnx"
                "$<TARGET_FILE_DIR:RocSplit>"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${ROCSPLIT_MODEL_DIR}/spleeter"
                "$<TARGET_FILE_DIR:RocSplit>/spleeter"
            COMMAND_EXPAND_LISTS)
    else()
        target_link_libraries(RocSplit PRIVATE "${ROCSPLIT_ORT_DIR}/lib/libonnxruntime.so")
        set_target_properties(RocSplit PROPERTIES
            BUILD_RPATH "${ROCSPLIT_ORT_DIR}/lib")
        add_custom_command(TARGET RocSplit POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ROCSPLIT_MODEL_DIR}/scnet-large.onnx"
                "${ROCSPLIT_MODEL_DIR}/mdx23c-drumsep.onnx"
                "$<TARGET_FILE_DIR:RocSplit>"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${ROCSPLIT_MODEL_DIR}/spleeter"
                "$<TARGET_FILE_DIR:RocSplit>/spleeter"
            COMMAND_EXPAND_LISTS)
    endif()
endif()
