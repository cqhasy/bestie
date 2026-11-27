# Opt-in, pinned upstream Sherpa ONNX C API and ASR-only libraries.
set(_sv_version 1.13.3)
if(APPLE)
    set(_sv_platform osx-universal2-static-no-tts-lib)
    set(_sv_sha 5da99b3fd6cbfd5aecea36f36dc3702a7e3888b22aabbbe3634030511f767bff)
elseif(WIN32 AND MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "[Aa][Rr][Mm]")
    set(_sv_platform win-x64-shared-MD-Release-no-tts)
    set(_sv_sha 477ff17bdcb858bb48008c083059306c91f6618e4681c4c9d9ca6af549745a3a)
else()
    message(FATAL_ERROR "SenseVoice worker currently supports macOS and Windows x64 (MSVC)")
endif()
set(_sv_asset sherpa-onnx-v${_sv_version}-${_sv_platform})
include(FetchContent)
FetchContent_Declare(sherpa_sdk
    URL https://github.com/k2-fsa/sherpa-onnx/releases/download/v${_sv_version}/${_sv_asset}.tar.bz2
    URL_HASH SHA256=${_sv_sha} TLS_VERIFY ON DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_MakeAvailable(sherpa_sdk)
# The lib-only SDK does not ship headers. Use the header from the same release.
set(_sv_header ${CMAKE_CURRENT_BINARY_DIR}/sensevoice-c-api/c-api.h)
if(EXISTS "${_sv_header}")
    file(SHA256 "${_sv_header}" _sv_existing)
endif()
if(NOT _sv_existing STREQUAL "587e1039cc4ee242169494f3c0ba5baecc22482341168d88d57db965e1e77fa9")
    file(DOWNLOAD https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/v${_sv_version}/sherpa-onnx/c-api/c-api.h
        "${_sv_header}" EXPECTED_HASH SHA256=587e1039cc4ee242169494f3c0ba5baecc22482341168d88d57db965e1e77fa9 TLS_VERIFY ON
        TIMEOUT 60)
endif()

add_executable(bestie-asr-worker apps/asr/sensevoice_worker.cpp)
target_compile_features(bestie-asr-worker PRIVATE cxx_std_20)
target_link_libraries(bestie-asr-worker PRIVATE Qt6::Core)
add_library(bestie_sherpa_sdk INTERFACE)
target_include_directories(bestie_sherpa_sdk INTERFACE ${CMAKE_CURRENT_BINARY_DIR}/sensevoice-c-api)
target_include_directories(bestie-asr-worker PRIVATE plugins/starter)
target_link_libraries(bestie-asr-worker PRIVATE bestie_sherpa_sdk)
target_link_libraries(bestie_starter_plugins PRIVATE bestie_sherpa_sdk)

# Small, MIT-licensed VAD asset, separate from the optional ASR model weights.
set(_vad_model "${CMAKE_CURRENT_BINARY_DIR}/bestie-silero-vad.onnx")
set(_vad_sha 9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6)
if(EXISTS "${_vad_model}")
    file(SHA256 "${_vad_model}" _vad_existing)
endif()
if(NOT _vad_existing STREQUAL _vad_sha)
    file(DOWNLOAD https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx
         "${_vad_model}" EXPECTED_HASH SHA256=${_vad_sha} TLS_VERIFY ON TIMEOUT 60)
endif()
if(APPLE)
    foreach(_sv_lib sherpa-onnx-c-api sherpa-onnx-core sherpa-onnx-kaldifst-core sherpa-onnx-fstfar sherpa-onnx-fst
            kaldi-decoder-core kaldi-native-fbank-core kissfft-float ssentencepiece_core onnxruntime)
        target_link_libraries(bestie_sherpa_sdk INTERFACE "${sherpa_sdk_SOURCE_DIR}/lib/lib${_sv_lib}.a")
    endforeach()
    target_link_libraries(bestie_sherpa_sdk INTERFACE "-framework Foundation" "-framework CoreML" "-framework Accelerate" "-framework CoreFoundation")
else()
    # Only the C ABI crosses the DLL seam; library objects/strings are freed on the same side.
    target_compile_definitions(bestie_sherpa_sdk INTERFACE SHERPA_ONNX_BUILD_SHARED_LIBS)
    target_link_libraries(bestie_sherpa_sdk INTERFACE "${sherpa_sdk_SOURCE_DIR}/lib/sherpa-onnx-c-api.lib")
    # Single-config builds already have the asset in TARGET_FILE_DIR. Stage it
    # for multi-config configurations without attempting a self-copy.
    if(CMAKE_CONFIGURATION_TYPES)
        add_custom_command(TARGET bestie-asr-worker POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_vad_model}" "$<TARGET_FILE_DIR:bestie-asr-worker>"
            VERBATIM)
    endif()
    add_custom_command(TARGET bestie-asr-worker POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${sherpa_sdk_SOURCE_DIR}/lib/sherpa-onnx-c-api.dll"
            "${sherpa_sdk_SOURCE_DIR}/bin/onnxruntime.dll"
            "${sherpa_sdk_SOURCE_DIR}/bin/onnxruntime_providers_shared.dll"
            "$<TARGET_FILE_DIR:bestie-asr-worker>"
        VERBATIM)
endif()
