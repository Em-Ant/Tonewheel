cmake_minimum_required(VERSION 3.16.0)

project(tonewheel VERSION 1.0.0)

include_directories(src lib)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

add_compile_options(-Wall -O3)

link_directories(${CMAKE_SOURCE_DIR}/lib)

# Refactored standalone: thin RtAudio/RtMidi wrapper (src/main_standalone.cpp)
# around the TonewheelSynth engine. This is the default `tonewheel` binary.
# Note: no adsr/perc_envelope here -- the synth engine does not use them
# (percussion from the monolith was not ported; see REFACTOR_PLAN.md phase 7).
add_executable(tonewheel
    src/main_standalone.cpp
    src/synth/tonewheel_synth.cpp
    src/synth/key_click.cpp
    src/leslie/leslie.cpp
    src/reverb/reverb.cpp
    src/effects/distortion.cpp
    src/effects/speaker.cpp
)

target_link_libraries(tonewheel rtaudio rtmidi pthread asound)

# Original monolith, kept buildable for A/B comparison during the refactor.
add_executable(tonewheel_old
    src/adsr.cpp
    src/perc_envelope.cpp
    src/tonewheel.cpp
    src/reverb/reverb.cpp
    src/leslie/leslie.cpp
)

target_link_libraries(tonewheel_old rtaudio rtmidi pthread asound)

# Default run uses the classic Hammond jazz registration 888000000
# (16', 5 1/3' and 8' drawbars full out, upper harmonics off).
add_custom_target(run
    COMMAND tonewheel -M2 -A2 -d 888000000
    DEPENDS tonewheel
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)

add_custom_target(run_old
    COMMAND tonewheel_old -M2 -A2
    DEPENDS tonewheel_old
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
)
