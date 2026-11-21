# Headless transcriber for Pickle Agent: 16 kHz mono WAV in, JSON on stdout.
# Standalone like tests/linux_speech_smoke:
#
#   cmake -S tools/vtt_transcribe -B build-transcribe -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-transcribe
cmake_minimum_required(VERSION 3.20)
project(VttTranscribe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(VTT_REPO "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(VTT_SPEECH_HEADER_CACHE "${VTT_REPO}/artifacts/speech-headers" CACHE PATH
    "Optional offline cache of the pinned speech API headers")
include("${VTT_REPO}/cmake/PianissimoDependencies.cmake")

add_executable(vtt-transcribe
    "${CMAKE_CURRENT_SOURCE_DIR}/vtt_transcribe.cpp"
    "${VTT_REPO}/src/pianissimo_engine.cpp"
    "${VTT_REPO}/src/speech_model_catalog.cpp")
target_include_directories(vtt-transcribe PRIVATE "${VTT_REPO}/src" "${VTT_SPEECH_INCLUDE_DIR}")
target_compile_options(vtt-transcribe PRIVATE -Wall -Wextra)
target_link_libraries(vtt-transcribe PRIVATE ${VTT_SPEECH_LINK_LIBRARIES})
vtt_copy_speech_runtime(vtt-transcribe)
