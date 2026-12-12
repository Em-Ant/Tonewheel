/************************************************************
 * Tonewheel Organ Synthesizer Engine - Implementation
 * Phase 1: Foundation - Stub Implementation
 ************************************************************/

#include "tonewheel_synth.h"
#include "../leslie/leslie.h"
#include "../reverb/reverb.h"
#include "../effects/distortion.h"
#include "../effects/speaker.h"
#include <cmath>
#include <algorithm>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace tonewheel {

TonewheelSynth::TonewheelSynth(double sampleRate, size_t maxBlockSize)
    : sampleRate_(sampleRate)
    , maxBlockSize_(maxBlockSize)
    , tremulantPhase_(0.0)
    , leslie_(nullptr)
    , reverb_(nullptr)
    , distortion_(nullptr)
    , speaker_(nullptr)
    , keyClick_(sampleRate) {

    // Initialize arrays
    wheelPhase_.fill(0.0);
    wheelLevel_.fill(0.0);
    wheelTargetLevel_.fill(0.0);
    wheelTransientCounter_.fill(0);
    wheelLevelStep_.fill(0.0);
    heldNotes_.fill(false);
    noteOnSample_.fill(-1);
    noteOffSample_.fill(-1);
    percTargetLevel_.fill(0.0f);
    percLevel_.fill(0.0f);
    percLevelStep_.fill(0.0);

    // Calculate increments
    phaseIncrement_ = static_cast<double>(TABLE_SIZE) / sampleRate_;
    tremulantIncrement_ = static_cast<double>(TREM_SIZE) / sampleRate_;
    recomputePercussionSlopes();
    
    // Initialize all subsystems
    initializeTables();
    initializeTonewheels();
    initializeChorus();
    initializeTremulant();
    initializeWireMatrix();
    initializeCrosstalk();
    initializeCompressor();
    allocateEffects();
    
    // Initialize smoothed parameters
    params_.drawbarsSmoothed.fill(0.8f);
    for (int i = 0; i < NUM_DRAWBARS; ++i) {
        params_.drawbars[i].store(0.8f);
    }
}

TonewheelSynth::~TonewheelSynth() {
    delete leslie_;
    delete reverb_;
    delete distortion_;
    delete speaker_;
}

void TonewheelSynth::initializeTables() {
    // Initialize sine table. The 0.048 second-harmonic term is part of the
    // original's timbre (tonewheel.cpp hammond_initialize()); omitting it
    // measurably changes the harmonic spectrum.
    for (size_t i = 0; i <= TABLE_SIZE; ++i) {
        sineTable_[i] = static_cast<float>(std::sin(2.0 * M_PI * i / TABLE_SIZE)
                                           + 0.048 * std::sin(4.0 * M_PI * i / TABLE_SIZE));
    }
    
    // Gear ratios for 12-tone equal temperament
    gearRatios_ = {{
        0.817307692f,  // C
        0.865853659f,  // C#
        0.917808219f,  // D
        0.972222222f,  // D#
        1.030000000f,  // E
        1.090909091f,  // F
        1.156250000f,  // F#
        1.225000000f,  // G
        1.297297297f,  // G#
        1.375000000f,  // A
        1.456521739f,  // A#
        1.542857143f   // B
    }};
}

void TonewheelSynth::initializeTonewheels() {
    // Initialize wheel frequencies
    int k = 0;
    int octave = 1;
    
    // Main 91 wheels (7 octaves of 12 + extras)
    for (int i = 0; i < 7; ++i) {
        octave *= 2;
        for (int j = 0; j < 12; ++j) {
            wheelFrequency_[k++] = 20.0f * octave * gearRatios_[j];
        }
    }
    
    // Top octave extras
    octave = 192;
    for (int i = 0; i < 7; ++i) {
        wheelFrequency_[k++] = 20.0f * octave * gearRatios_[5 + i];
    }
}

void TonewheelSynth::initializeChorus() {
    // Initialize chorus frequencies (detuned versions of upper wheels)
    float deltaFreq = 0.8f / 100.0f;
    for (int i = 0; i < 12; ++i) {
        chorusFreqLow_[i] = wheelFrequency_[55 + i] * (1.0f - deltaFreq);
        chorusFreqHigh_[i] = wheelFrequency_[55 + i] * (1.0f + deltaFreq);
        chorusPhaseLow_[i] = 0.0;
        chorusPhaseHigh_[i] = 0.0;
    }
    
    deltaFreq = 0.4f / 100.0f;
    for (int i = 12; i < CHORUS_WHEELS; ++i) {
        chorusFreqLow_[i] = wheelFrequency_[55 + i] * (1.0f - deltaFreq);
        chorusFreqHigh_[i] = wheelFrequency_[55 + i] * (1.0f + deltaFreq);
        chorusPhaseLow_[i] = 0.0;
        chorusPhaseHigh_[i] = 0.0;
    }
}

void TonewheelSynth::initializeTremulant() {
    // Initialize tremulant waveform (TREM_SIZE = 48)
    float wave[TREM_SIZE + 1] = {
        0.0f, 0.0f, 0.0f, 0.0f,
        0.0022222222f, 0.0022222222f, 0.0022222222f, 0.0022222222f,
        0.0088888889f, 0.0088888889f, 0.0088888889f, 0.0088888889f,
        0.0222222222f, 0.0222222222f, 0.0222222222f, 0.0222222222f,
        0.0472222222f, 0.0472222222f, 0.0472222222f, 0.0472222222f,
        0.1138888889f, 0.1138888889f, 0.1138888889f, 0.1138888889f,
        1.0f, 1.0f, 1.0f, 1.0f,
        0.1138888889f, 0.1138888889f, 0.1138888889f, 0.1138888889f,
        0.0472222222f, 0.0472222222f, 0.0472222222f, 0.0472222222f,
        0.0222222222f, 0.0222222222f, 0.0222222222f, 0.0222222222f,
        0.0088888889f, 0.0088888889f, 0.0088888889f, 0.0088888889f,
        0.0022222222f, 0.0022222222f, 0.0022222222f, 0.0022222222f,
        0.0f  // index 48: wrap-around endpoint read by interpolation (0.0, as in the original table)
    };
    for (size_t i = 0; i <= TREM_SIZE; ++i) {
        tremulantWave_[i] = wave[i];
    }
    tremulantPhase_ = 0.0;
}

void TonewheelSynth::initializeWireMatrix() {
    // Wire matrix: 61 notes × 9 drawbars
    // Format: {S, S3, F, 2, 3, 4, 5, 6, 8} for each note
    // Note indices 0-60 correspond to MIDI 36-96 (C2 to C7)
    
    short baseMatrix[NUM_NOTES][NUM_DRAWBARS] = {
        // C2 (index 0, MIDI 36)
        {1,  20, 13, 25, 32, 37, 41, 44, 49},    // C2
        {2,  21, 14, 26, 33, 38, 42, 45, 50},    // C#2
        {3,  22, 15, 27, 34, 39, 43, 46, 51},    // D2
        {4,  23, 16, 28, 35, 40, 44, 47, 52},    // D#2
        {5,  24, 17, 29, 36, 41, 45, 48, 53},    // E2
        {6,  25, 18, 30, 37, 42, 46, 49, 54},    // F2
        {7,  26, 19, 31, 38, 43, 47, 50, 55},    // F#2
        {8,  27, 20, 32, 39, 44, 48, 51, 56},    // G2
        {9,  28, 21, 33, 40, 45, 49, 52, 57},    // G#2
        {10, 29, 22, 34, 41, 46, 50, 53, 58},    // A2
        {11, 30, 23, 35, 42, 47, 51, 54, 59},    // A#2
        {12, 31, 24, 36, 43, 48, 52, 55, 60},    // B2
        {13, 32, 25, 37, 44, 49, 53, 56, 61},    // C3
        {14, 33, 26, 38, 45, 50, 54, 57, 62},
        {15, 34, 27, 39, 46, 51, 55, 58, 63},
        {16, 35, 28, 40, 47, 52, 56, 59, 64},
        {17, 36, 29, 41, 48, 53, 57, 60, 65},
        {18, 37, 30, 42, 49, 54, 58, 61, 66},
        {19, 38, 31, 43, 50, 55, 59, 62, 67},
        {20, 39, 32, 44, 51, 56, 60, 63, 68},
        {21, 40, 33, 45, 52, 57, 61, 64, 69},
        {22, 41, 34, 46, 53, 58, 62, 65, 70},
        {23, 42, 35, 47, 54, 59, 63, 66, 71},
        {24, 43, 36, 48, 55, 60, 64, 67, 72},
        {25, 44, 37, 49, 56, 61, 65, 68, 73},    // C4
        {26, 45, 38, 50, 57, 62, 66, 69, 74},
        {27, 46, 39, 51, 58, 63, 67, 70, 75},
        {28, 47, 40, 52, 59, 64, 68, 71, 76},
        {29, 48, 41, 53, 60, 65, 69, 72, 77},
        {30, 49, 42, 54, 61, 66, 70, 73, 78},
        {31, 50, 43, 55, 62, 67, 71, 74, 79},
        {32, 51, 44, 56, 63, 68, 72, 75, 80},
        {33, 52, 45, 57, 64, 69, 73, 76, 81},
        {34, 53, 46, 58, 65, 70, 74, 77, 82},
        {35, 54, 47, 59, 66, 71, 75, 78, 83},
        {36, 55, 48, 60, 67, 72, 76, 79, 84},
        {37, 56, 49, 61, 68, 73, 77, 80, 85},    // C5
        {38, 57, 50, 62, 69, 74, 78, 81, 86},
        {39, 58, 51, 63, 70, 75, 79, 82, 87},
        {40, 59, 52, 64, 71, 76, 80, 83, 88},
        {41, 60, 53, 65, 72, 77, 81, 84, 89},
        {42, 61, 54, 66, 73, 78, 82, 85, 90},
        {43, 62, 55, 67, 74, 79, 83, 86, 91},
        {44, 63, 56, 68, 75, 80, 84, 87, 68},
        {45, 64, 57, 69, 76, 81, 85, 88, 69},
        {46, 65, 58, 70, 77, 82, 86, 89, 70},
        {47, 66, 59, 71, 78, 83, 87, 90, 71},
        {48, 67, 60, 72, 79, 84, 88, 91, 72},
        {49, 68, 61, 73, 80, 85, 89, 80, 73},    // C6
        {50, 69, 62, 74, 81, 86, 90, 81, 74},
        {51, 70, 63, 75, 82, 87, 91, 82, 75},
        {52, 71, 64, 76, 83, 88, 80, 83, 76},
        {53, 72, 65, 77, 84, 89, 81, 84, 77},
        {54, 73, 66, 78, 85, 90, 82, 85, 78},
        {55, 74, 67, 79, 86, 91, 83, 86, 79},
        {56, 75, 68, 80, 87, 80, 84, 87, 80},
        {57, 76, 69, 81, 88, 81, 85, 88, 81},
        {58, 77, 70, 82, 89, 82, 86, 89, 82},
        {59, 78, 71, 83, 90, 83, 87, 90, 83},
        {60, 79, 72, 84, 91, 84, 88, 91, 84},
        {61, 80, 73, 85, 80, 85, 89, 80, 85}     // C7
    };
    
    // Copy to flat array
    for (int note = 0; note < NUM_NOTES; ++note) {
        for (int bar = 0; bar < NUM_DRAWBARS; ++bar) {
            wireMatrix_[note * NUM_DRAWBARS + bar] = baseMatrix[note][bar];
        }
    }
}

void TonewheelSynth::initializeCrosstalk() {
    // Crosstalk: each wheel bleeds into another
    for (int wheel = 0; wheel < NUM_TONEWHEELS; ++wheel) {
        if (wheel < 36) {
            crosstalkMap_[wheel] = wheel + 48;
        } else if (wheel < 41) {
            crosstalkMap_[wheel] = wheel;
        } else if (wheel < 48) {
            crosstalkMap_[wheel] = wheel + 43;
        } else if (wheel < 84) {
            crosstalkMap_[wheel] = wheel - 48;
        } else {
            crosstalkMap_[wheel] = wheel - 43;
        }
    }
}

void TonewheelSynth::initializeCompressor() {
    comp_.ratio = 2.5f;
    comp_.limit = -0.2f;
    comp_.threshold = -10.0f;
    comp_.level = 1.0f;
    comp_.target = 1.0f;
    comp_.step = 0.0f;
    comp_.transientMs = 60.0f;
    comp_.transientSamples = static_cast<int>(std::ceil((comp_.transientMs * sampleRate_) / (maxBlockSize_ * 1000.0f)));
    comp_.counter = 0;
}

void TonewheelSynth::allocateEffects() {
    // Pre-allocate temporary buffers
    tempBuffer_.resize(maxBlockSize_);
    leslieBufferL_.resize(maxBlockSize_);
    leslieBufferR_.resize(maxBlockSize_);
    
    // Calculate volume normalization coefficient
    // Based on: volume_coeff = (1 + chorus_level + tremulant_level + xtalk)
    // normalized_volume = volume / (9.0 * volume_coeff)
    volumeCoeff_ = 1.0f + params_.chorusLevel.load() + params_.tremulantLevel.load() + params_.crosstalk.load();
    normalizedVolume_ = params_.volumeSmoothed / (9.0f * volumeCoeff_);
    
    // Create effects instances
    leslie_ = new leslie_simulator(sampleRate_);
    
    // Initialize reverb with default parameters
    // reverb constructor: (room, damping, dry, wet, buffer_size)
    reverb_ = new reverb(
        reverbParams_.room.load(),
        reverbParams_.damping.load(),
        reverbParams_.dry.load(),
        reverbParams_.wet.load(),
        maxBlockSize_
    );
    
    // Initialize Leslie stereo width
    leslie_->set_stereo_width(leslieParams_.stereoWidth.load());

    // Distortion: preallocated for every oversampling ratio (the ratio is
    // selected at runtime inside the effect); bypassed until enabled.
    distortion_ = new distortion(sampleRate_, maxBlockSize_, 4);

    // Speaker simulation (fixed IIR speaker response); bypassed by default.
    speaker_ = new speaker_simulator(sampleRate_);
}

//========================================================================
// Parameter Setters
//========================================================================

void TonewheelSynth::setDrawbar(int bar, float value) {
    if (bar >= 0 && bar < NUM_DRAWBARS) {
        params_.drawbars[bar].store(value);
    }
}

void TonewheelSynth::setChorusLevel(float level) {
    params_.chorusLevel.store(std::max(0.0f, std::min(1.0f, level)));
}

void TonewheelSynth::setTremulantLevel(float level) {
    params_.tremulantLevel.store(std::max(0.0f, std::min(1.0f, level)));
}

void TonewheelSynth::setTremulantFrequency(float freq) {
    params_.tremulantFreq.store(std::max(0.1f, freq));
}

void TonewheelSynth::setVolume(float volume) {
    params_.volume.store(std::max(0.0f, std::min(1.0f, volume)));
}

void TonewheelSynth::setCrosstalk(float amount) {
    params_.crosstalk.store(std::max(0.0f, std::min(1.0f, amount)));
}

void TonewheelSynth::setTransientMs(float ms) {
    params_.transientMs.store(std::max(0.1f, ms));
}

void TonewheelSynth::setKeyClickLevel(float level) {
    keyClick_.setLevel(level);
}

void TonewheelSynth::setPercussionHarmonic(PercussionHarmonic harmonic) {
    int bar = -1;
    if (harmonic == PercussionHarmonic::Second) bar = PERC_BAR_SECOND;
    else if (harmonic == PercussionHarmonic::Third) bar = PERC_BAR_THIRD;
    percParams_.harmonic.store(bar);
}

void TonewheelSynth::setPercussionFast(bool fast) {
    percParams_.fast.store(fast);
}

void TonewheelSynth::setPercussionSoft(bool soft) {
    percParams_.gain.store(soft ? PERC_GAIN_SOFT : PERC_GAIN_NORMAL);
}

void TonewheelSynth::setLeslieEnabled(bool enabled) {
    leslieParams_.enabled.store(enabled);
}

void TonewheelSynth::setLeslieSpeed(float slowRpm, float fastRpm) {
    leslieParams_.slowRpm.store(std::max(1.0f, slowRpm));
    leslieParams_.fastRpm.store(std::max(1.0f, fastRpm));
}

void TonewheelSynth::setLeslieSpeedMode(bool fast) {
    leslieParams_.fastMode.store(fast);
    // Update leslie target speed
    float rpm = fast ? leslieParams_.fastRpm.load() : leslieParams_.slowRpm.load();
    if (leslie_) {
        leslie_->set_fixed_speeds(rpm, rpm * 0.85f); // Drum ≈ 0.85× horn (both modes)
    }
}

void TonewheelSynth::setLeslieStereoWidth(float width) {
    leslieParams_.stereoWidth.store(std::max(0.0f, std::min(1.0f, width)));
    if (leslie_) {
        leslie_->set_stereo_width(width);
    }
}

void TonewheelSynth::setReverbRoom(double room) {
    reverbParams_.room.store(std::max(0.0, std::min(1.0, room)));
    if (reverb_) reverb_->set_parameters(reverbParams_.room.load(), reverbParams_.damping.load(),
                                         reverbParams_.dry.load(), reverbParams_.wet.load());
}

void TonewheelSynth::setReverbDamping(double damping) {
    reverbParams_.damping.store(std::max(0.0, std::min(1.0, damping)));
    if (reverb_) reverb_->set_parameters(reverbParams_.room.load(), reverbParams_.damping.load(),
                                         reverbParams_.dry.load(), reverbParams_.wet.load());
}

void TonewheelSynth::setReverbDry(double dry) {
    reverbParams_.dry.store(std::max(0.0, std::min(1.0, dry)));
    if (reverb_) reverb_->set_parameters(reverbParams_.room.load(), reverbParams_.damping.load(),
                                         reverbParams_.dry.load(), reverbParams_.wet.load());
}

void TonewheelSynth::setReverbWet(double wet) {
    reverbParams_.wet.store(std::max(0.0, std::min(1.0, wet)));
    if (reverb_) reverb_->set_parameters(reverbParams_.room.load(), reverbParams_.damping.load(),
                                         reverbParams_.dry.load(), reverbParams_.wet.load());
}

void TonewheelSynth::setDistortionEnabled(bool enabled) {
    if (distortion_) distortion_->setEnabled(enabled);
}

void TonewheelSynth::setDistortionDrive(float drive) {
    if (distortion_) distortion_->setDrive(drive);
}

void TonewheelSynth::setDistortionTone(float tone) {
    if (distortion_) distortion_->setTone(tone);
}

void TonewheelSynth::setDistortionOutput(float output) {
    if (distortion_) distortion_->setOutput(output);
}

void TonewheelSynth::setOversampling(int factor) {
    if (distortion_) distortion_->setOversampling(factor);
}

void TonewheelSynth::setSpeakerEnabled(bool enabled) {
    if (speaker_) speaker_->setEnabled(enabled);
}

void TonewheelSynth::setSampleRate(double sampleRate) {
    sampleRate_ = sampleRate;
    phaseIncrement_ = static_cast<double>(TABLE_SIZE) / sampleRate_;
    tremulantIncrement_ = static_cast<double>(TREM_SIZE) / sampleRate_;
    keyClick_.setSampleRate(sampleRate);
    if (distortion_) distortion_->setSampleRate(sampleRate);
    if (speaker_) speaker_->setSampleRate(sampleRate);

    // Update transient calculations
    int trans = static_cast<int>(std::ceil(params_.transientMs.load() * sampleRate_ / (maxBlockSize_ * 1000.0f)));
    comp_.transientSamples = static_cast<int>(std::ceil((comp_.transientMs * sampleRate_) / (maxBlockSize_ * 1000.0f)));
    recomputePercussionSlopes();
}

void TonewheelSynth::reset() {
    // Reset all state
    wheelPhase_.fill(0.0);
    wheelLevel_.fill(0.0);
    wheelTargetLevel_.fill(0.0);
    wheelTransientCounter_.fill(0);
    heldNotes_.fill(false);
    heldNoteCount_ = 0;
    noteOnSample_.fill(-1);
    noteOffSample_.fill(-1);
    samplePosition_ = 0;
    resetPercussion();
    keyClick_.reset();
    tremulantPhase_ = 0.0;
    comp_.level = 1.0f;
    comp_.counter = 0;
    
    // Reset effects
    if (leslie_) {
        leslie_->stop();
    }
    if (distortion_) {
        distortion_->reset();
    }
    if (speaker_) {
        speaker_->reset();
    }
}

//========================================================================
// MIDI Processing (Phase 3 stub)
//========================================================================

void TonewheelSynth::processMidi(const std::vector<MidiMessage>& messages) {
    for (const auto& msg : messages) {
        // Control changes ported from the original midicbk(): CC70 sets a
        // drawbar (encoded bar*10 + digit), CC64 toggles Leslie slow/fast.
        if (msg.data.size() >= 3 && (msg.data[0] & 0xF0) == 0xB0) {
            if (msg.data[1] == 0x46 && msg.data[2] < 89) {  // CC70 drawbar
                setDrawbar(msg.data[2] / 10, (msg.data[2] % 10) / 10.0f);
            } else if (msg.data[1] == 64 && msg.data[2] > 63) {  // CC64 sustain pedal
                setLeslieSpeedMode(!leslieParams_.fastMode.load());
            }
            continue;
        }
        if (msg.isNoteOn()) {
            NoteEvent evt{NoteEvent::NoteOn, msg.getNote() - 36, msg.getVelocity() / 127.0f};
            processNoteEvent(evt);
        } else if (msg.isNoteOff()) {
            NoteEvent evt{NoteEvent::NoteOff, msg.getNote() - 36, 0.0f};
            processNoteEvent(evt);
        }
    }
}

void TonewheelSynth::processNoteEvent(const NoteEvent& event) {
    int note = event.note;  // 0-60 for MIDI 36-96
    if (note < 0 || note >= NUM_NOTES) return;
    
    int trans = static_cast<int>(std::ceil(params_.transientMs.load() * sampleRate_ / (maxBlockSize_ * 1000.0f)));
    const int64_t debounceSamples = std::max<int64_t>(
        1, static_cast<int64_t>(CLICK_DEBOUNCE_MS / 1000.0 * sampleRate_));

    if (event.type == NoteEvent::NoteOn) {
        if (heldNotes_[note]) return;  // Already playing (also rejects auto-repeat)
        const bool wasEmpty = (heldNoteCount_ == 0);
        heldNotes_[note] = true;
        ++heldNoteCount_;
        // Contact click on the event, like percussion below: it renders from
        // the first sample of the next block. Independent of drawbars and
        // MIDI velocity -- a Hammond contact closes the same way every time;
        // the per-trigger randomization in KeyClick supplies the nuance.
        // Debounced: a same-key repress within CLICK_DEBOUNCE_MS of its
        // release is a virtual keyboard's auto-repeat off/on pair, not a
        // new key press, so it must not restack a click.
        if (noteOffSample_[note] < 0 ||
            samplePosition_ - noteOffSample_[note] >= debounceSamples) {
            keyClick_.trigger(false);
        }
        noteOffSample_[note] = -1;
        noteOnSample_[note] = samplePosition_;
        // Fire percussion here, on the event, not in the block tick: the
        // tick would burn a whole block (up to ~23 ms at large buffers)
        // before the attack even starts, detaching the pluck from the key.
        if (wasEmpty && percParams_.harmonic.load() >= 0) {
            percEnv_.stage = PercussionEnvelope::Stage::Attack;
            percEnv_.level = 0.0f;
            // Ping amplitude scales with how long the keyboard was empty
            // (capacitor recharge, tau ~34 ms): a 3 ms gap left by a virtual
            // keyboard's auto-repeat off/on pair fires at ~8 % amplitude,
            // not a full looping pluck.
            percEnv_.triggerScale = percEnv_.recharge;
            percEnv_.recharge = 0.0f;
        }
    } else {  // NoteOff
        if (heldNotes_[note]) {
            heldNotes_[note] = false;
            --heldNoteCount_;
            // Softer key-release tick, unless the note was held only briefly:
            // that is the off half of an auto-repeat pair (see NoteOn).
            if (noteOnSample_[note] < 0 ||
                samplePosition_ - noteOnSample_[note] >= debounceSamples) {
                keyClick_.trigger(true);
            }
            noteOnSample_[note] = -1;
            noteOffSample_[note] = samplePosition_;
        }
    }

    // Set transient counters for attack/release click suppression
    for (int bar = 0; bar < NUM_DRAWBARS; ++bar) {
        short wheelIdx = wireMatrix_[note * NUM_DRAWBARS + bar] - 1;
        short xtalkIdx = crosstalkMap_[wheelIdx];
        wheelTransientCounter_[wheelIdx] = trans;
        wheelTransientCounter_[xtalkIdx] = trans;
    }
    
    // Recalculate target levels
    setTargetLevels();
}

//========================================================================
// Audio Processing (Phase 2-5 stub)
//========================================================================

void TonewheelSynth::updateParameterSmoothing() {
    // Resolve percussion parameters on the audio thread (bar, gain, slopes)
    percParams_.bar = percParams_.harmonic.load();
    float percGainTarget = percParams_.gain.load();
    percParams_.gainSmoothed += (percGainTarget - percParams_.gainSmoothed) / SMOOTHING_SAMPLES;
    if (percParams_.fast.load() != percParams_.fastApplied) {
        recomputePercussionSlopes();
    }

    // Linear interpolation towards target values
    float smoothing = 1.0f / SMOOTHING_SAMPLES;
    
    for (int i = 0; i < NUM_DRAWBARS; ++i) {
        float target = params_.drawbars[i].load();
        params_.drawbarsSmoothed[i] += (target - params_.drawbarsSmoothed[i]) * smoothing;
    }
    
    float chorusTarget = params_.chorusLevel.load();
    params_.chorusLevelSmoothed += (chorusTarget - params_.chorusLevelSmoothed) * smoothing;
    
    float tremTarget = params_.tremulantLevel.load();
    params_.tremulantLevelSmoothed += (tremTarget - params_.tremulantLevelSmoothed) * smoothing;
    
    float volTarget = params_.volume.load();
    params_.volumeSmoothed += (volTarget - params_.volumeSmoothed) * smoothing;
    
    float xtalkTarget = params_.crosstalk.load();
    params_.crosstalkSmoothed += (xtalkTarget - params_.crosstalkSmoothed) * smoothing;

    // Gain staging must follow the smoothed parameters, not the constructor
    // defaults captured in allocateEffects() (previously setVolume() etc.
    // after construction had no effect on the output level).
    volumeCoeff_ = 1.0f + params_.chorusLevelSmoothed + params_.tremulantLevelSmoothed + params_.crosstalkSmoothed;
    normalizedVolume_ = params_.volumeSmoothed / (9.0f * volumeCoeff_);
}

void TonewheelSynth::recomputePercussionSlopes() {
    const double sr = (sampleRate_ > 0.0) ? sampleRate_ : 44100.0;
    const bool fast = percParams_.fast.load();
    percParams_.fastApplied = fast;

    const double decaySec = (fast ? PERC_DECAY_FAST_MS : PERC_DECAY_SLOW_MS) / 1000.0;
    const double sustainDecaySec =
        (fast ? PERC_SUSTAIN_DECAY_FAST_MS : PERC_SUSTAIN_DECAY_SLOW_MS) / 1000.0;
    percAttackRate_ = 1.0 / ((PERC_ATTACK_MS / 1000.0) * sr);
    percDecayRate_ = (1.0 - PERC_SUSTAIN_LEVEL) / (decaySec * sr);
    percSustainDecayRate_ = PERC_SUSTAIN_LEVEL / (sustainDecaySec * sr);
}

void TonewheelSynth::resetPercussion() {
    percEnv_.stage = PercussionEnvelope::Stage::Idle;
    percEnv_.level = 0.0f;
    percEnv_.recharge = 1.0f;
    percEnv_.triggerScale = 1.0f;
    percTargetLevel_.fill(0.0f);
    percLevel_.fill(0.0f);
    percLevelStep_.fill(0.0);
}

void TonewheelSynth::tickPercussion(size_t frames) {
    if (frames == 0) return;

    // Single-trigger latch, as in the monolith's perc_envelope: the ping
    // fires once per fresh attack (from processNoteEvent) and the
    // capacitor only recharges while every key is released. Recharge is
    // exponential with tau = PERC_RECHARGE_MS toward full, so a gap of
    // one block restores only ~8 % of the next ping's amplitude.
    if (percParams_.bar < 0 || heldNoteCount_ == 0) {
        percEnv_.stage = PercussionEnvelope::Stage::Idle;
        percEnv_.level = 0.0f;
        const double tauSamples =
            std::max(1.0, PERC_RECHARGE_MS / 1000.0 * (sampleRate_ > 0.0 ? sampleRate_ : 44100.0));
        const double f = 1.0 - std::exp(-static_cast<double>(frames) / tauSamples);
        percEnv_.recharge += static_cast<float>((1.0 - percEnv_.recharge) * f);
        return;
    }

    const float n = static_cast<float>(frames);
    switch (percEnv_.stage) {
        case PercussionEnvelope::Stage::Idle:
            break;  // triggering happens in processNoteEvent(), not here
        case PercussionEnvelope::Stage::Attack:
            percEnv_.level += static_cast<float>(percAttackRate_ * n);
            if (percEnv_.level >= 1.0f) {
                percEnv_.level = 1.0f;
                percEnv_.stage = PercussionEnvelope::Stage::Decay;
            }
            break;
        case PercussionEnvelope::Stage::Decay:
            percEnv_.level -= static_cast<float>(percDecayRate_ * n);
            if (percEnv_.level <= PERC_SUSTAIN_LEVEL) {
                percEnv_.level = PERC_SUSTAIN_LEVEL;
                percEnv_.stage = PercussionEnvelope::Stage::SustainDecay;
            }
            break;
        case PercussionEnvelope::Stage::SustainDecay:
            percEnv_.level -= static_cast<float>(percSustainDecayRate_ * n);
            if (percEnv_.level <= 0.0f) {
                percEnv_.level = 0.0f;
                percEnv_.stage = PercussionEnvelope::Stage::Idle;
            }
            break;
    }
}

void TonewheelSynth::updatePercussionTargets(size_t frames) {
    percTargetLevel_.fill(0.0f);

    if (percParams_.bar >= 0 && percEnv_.level > 0.0f) {
        // Additive ping on the selected harmonic wheel of every held note,
        // independent of that drawbar's setting (monolith behavior).
        const float amp = percParams_.gainSmoothed * percEnv_.level * percEnv_.triggerScale;
        for (int note = 0; note < NUM_NOTES; ++note) {
            if (!heldNotes_[note]) continue;
            short wheelIndex = wireMatrix_[note * NUM_DRAWBARS + percParams_.bar] - 1;
            percTargetLevel_[wheelIndex] += amp;
            percTargetLevel_[crosstalkMap_[wheelIndex]] +=
                0.1f * params_.crosstalkSmoothed * amp;
        }
    }

    // Linear ramp to target over at most ~3 ms (as the monolith's one-block
    // wheel step at its fixed small buffer), so the ping is not smeared by
    // the normal wheels' transient smoothing nor delayed by a whole large
    // block. generateSample() clamps overshoot when frames > ramp.
    if (frames > 0) {
        const double rampSamples =
            std::min<double>(static_cast<double>(frames),
                             std::max(1.0, sampleRate_ * 0.003));
        for (int i = 0; i < NUM_TONEWHEELS; ++i) {
            percLevelStep_[i] = (percTargetLevel_[i] - percLevel_[i]) / rampSamples;
        }
    }
}

void TonewheelSynth::setTargetLevels() {
    // Reset all target levels to 0
    for (int i = 0; i < NUM_TONEWHEELS; ++i) {
        wheelTargetLevel_[i] = 0.0f;
    }
    
    // Sum contributions from all held notes
    for (int note = 0; note < NUM_NOTES; ++note) {
        if (heldNotes_[note]) {
            for (int bar = 0; bar < NUM_DRAWBARS; ++bar) {
                // While percussion is on, the 1' drawbar is disconnected in
                // the hardware (its busbar keys the percussion amplifier);
                // the monolith mirrored this with drawbars[8] = 0.
                if (bar == PERC_MUTED_BAR && percParams_.bar >= 0) continue;
                short wheelIndex = wireMatrix_[note * NUM_DRAWBARS + bar] - 1;  // 0-based
                short xtalkWheel = crosstalkMap_[wheelIndex];

                wheelTargetLevel_[wheelIndex] += params_.drawbarsSmoothed[bar];
                // Crosstalk bleed: the original's crosstalk() mapping was
                // never called (xtalk only fed gain normalization), so this
                // is a new feature -- keep it subtle. At full strength it
                // put ~6%-amplitude inharmonic partials near 4.7 kHz (for
                // middle C), aliasing harshly through the sine table; the
                // 0.1 factor brings the default bleed to ~0.5%.
                wheelTargetLevel_[xtalkWheel] += 0.1f * params_.crosstalkSmoothed * params_.drawbarsSmoothed[bar];
            }
        }
    }
    
    // Calculate estimated RMS for compressor (normal + percussion targets,
    // so the compressor sees the attack peak instead of clipping it)
    float estimatedRms = 0.0f;
    for (int i = 0; i < NUM_TONEWHEELS; ++i) {
        float total = wheelTargetLevel_[i] + percTargetLevel_[i];
        estimatedRms += total * total;
    }
    estimatedRms = std::sqrt(estimatedRms) * volumeCoeff_ / 9.0f;
    applyCompression(estimatedRms);
}

void TonewheelSynth::setLevelSteps() {
    // Recompute the step from the current target every block (as the
    // original set_level_steps() did). Gating this on the transient
    // counter froze wheel levels after the attack window, so drawbar
    // changes on a held note never reached the output. The step moves
    // levels toward target with a time constant of transientMs samples
    // (fractional, not quantized to whole blocks: a real Hammond contact
    // settles in a few ms, and at large buffers block quantization alone
    // would inflate that to tens of ms -- the "churchy swell" feel).
    double denom = std::max(1.0, params_.transientMs.load() * sampleRate_ / 1000.0);
    for (int i = 0; i < NUM_TONEWHEELS; ++i) {
        wheelLevelStep_[i] = (wheelTargetLevel_[i] - wheelLevel_[i]) / denom;
        if (wheelTransientCounter_[i] > 0) {
            wheelTransientCounter_[i]--;
        }
    }
    
    if (comp_.counter == 0) {
        comp_.step = 0.0f;
    } else {
        comp_.counter--;
    }
}

float TonewheelSynth::getSineValue(double phase) const {
    int intIndex = static_cast<int>(std::floor(phase));
    float residual = static_cast<float>(phase - intIndex);
    return sineTable_[intIndex] + residual * (sineTable_[intIndex + 1] - sineTable_[intIndex]);
}

float TonewheelSynth::getTremulantValue(double phase) const {
    int intIndex = static_cast<int>(std::floor(phase));
    float residual = static_cast<float>(phase - intIndex);
    return tremulantWave_[intIndex] + residual * (tremulantWave_[intIndex + 1] - tremulantWave_[intIndex]);
}

void TonewheelSynth::applyCompression(float estimatedRms) {
    // 1e-100f underflows to 0.0f (log10(0) = -inf) when no notes sound.
    float db = 20.0f * std::log10(std::max(estimatedRms, 1e-12f));
    
    if (db < comp_.threshold) {
        comp_.step = (1.0f - comp_.level) / (comp_.transientSamples * static_cast<int>(maxBlockSize_));
        comp_.counter = comp_.transientSamples;
        return;
    }
    
    float targetDb = comp_.threshold + (db - comp_.threshold) / comp_.ratio;
    if (targetDb > comp_.limit) {
        targetDb = comp_.limit;
    }
    
    comp_.target = std::pow(10.0f, targetDb / 20.0f) / estimatedRms;
    comp_.step = (comp_.target - comp_.level) / (comp_.transientSamples * static_cast<int>(maxBlockSize_));
    comp_.counter = comp_.transientSamples;
}

float TonewheelSynth::generateSample() {
    double sample = 0.0;
    
    // Mix all 91 tonewheels (normal drawbar level + additive percussion)
    for (int wheel = 0; wheel < NUM_TONEWHEELS; ++wheel) {
        wheelLevel_[wheel] += static_cast<float>(wheelLevelStep_[wheel]);
        percLevel_[wheel] += static_cast<float>(percLevelStep_[wheel]);
        // Clamp: with ramp < frames the constant step would overshoot target
        if (percLevelStep_[wheel] > 0.0 && percLevel_[wheel] > percTargetLevel_[wheel])
            percLevel_[wheel] = percTargetLevel_[wheel];
        else if (percLevelStep_[wheel] < 0.0 && percLevel_[wheel] < percTargetLevel_[wheel])
            percLevel_[wheel] = percTargetLevel_[wheel];
        sample += (wheelLevel_[wheel] + percLevel_[wheel]) * getSineValue(wheelPhase_[wheel]);
        wheelPhase_[wheel] += wheelFrequency_[wheel] * phaseIncrement_;
        if (wheelPhase_[wheel] >= TABLE_SIZE) {
            wheelPhase_[wheel] -= TABLE_SIZE;
        }
    }
    
    // Add chorus (36 additional oscillators)
    for (int i = 0; i < CHORUS_WHEELS; ++i) {
        sample += wheelLevel_[i + 55] * params_.chorusLevelSmoothed * 
                  (getSineValue(chorusPhaseLow_[i]) + getSineValue(chorusPhaseHigh_[i]));
        chorusPhaseLow_[i] += chorusFreqLow_[i] * phaseIncrement_;
        chorusPhaseHigh_[i] += chorusFreqHigh_[i] * phaseIncrement_;
        if (chorusPhaseLow_[i] >= TABLE_SIZE) chorusPhaseLow_[i] -= TABLE_SIZE;
        if (chorusPhaseHigh_[i] >= TABLE_SIZE) chorusPhaseHigh_[i] -= TABLE_SIZE;
    }
    
    // Apply tremulant
    float trem = params_.tremulantLevelSmoothed * getTremulantValue(tremulantPhase_);
    tremulantPhase_ += params_.tremulantFreq.load() * tremulantIncrement_;
    if (tremulantPhase_ >= TREM_SIZE) {
        tremulantPhase_ -= TREM_SIZE;
    }
    
    // Apply compressor level
    comp_.level += comp_.step;

    // Final output with volume. The key click shares the volume/comp gain
    // staging (so -V controls it and chords stay gain-managed) but not the
    // tremulant modulation, which would wobble a 3 ms burst by vibrato phase.
    const float gainScale = normalizedVolume_ * comp_.level;
    sample *= gainScale * (1.0f + trem);
    sample += keyClick_.nextSample() * gainScale;
    
    return static_cast<float>(sample);
}

void TonewheelSynth::processEffects(float* output, size_t frames) {
    // Temporary double buffers for effects (Leslie and Reverb use double)
    static thread_local std::vector<double> dblBufferL;
    static thread_local std::vector<double> dblBufferR;
    static thread_local std::vector<double> dblReverbIn;
    static thread_local std::vector<double> dblReverbOut;
    
    dblBufferL.resize(frames);
    dblBufferR.resize(frames);
    dblReverbIn.resize(frames * 2);
    dblReverbOut.resize(frames * 2);
    
    if (leslieParams_.enabled.load()) {
        // Convert float to double for Leslie (reused scratch, no per-block allocation)
        static thread_local std::vector<double> dblInput;
        dblInput.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            dblInput[i] = static_cast<double>(tempBuffer_[i]);
        }
        
        // Process through Leslie (outputs stereo)
        leslie_->process(dblInput.data(), dblBufferL.data(), dblBufferR.data(), frames);
        
        // Convert to planar format for reverb: [L samples, R samples]
        for (size_t i = 0; i < frames; ++i) {
            dblReverbIn[i] = dblBufferL[i];
            dblReverbIn[i + frames] = dblBufferR[i];
        }
    } else {
        // No Leslie - copy mono to both sides in planar format
        for (size_t i = 0; i < frames; ++i) {
            dblReverbIn[i] = static_cast<double>(tempBuffer_[i]);
            dblReverbIn[i + frames] = static_cast<double>(tempBuffer_[i]);
        }
    }
    
    // Process through reverb (stereo in, stereo out); pass the actual block size
    reverb_->process(dblReverbIn.data(), dblReverbOut.data(), frames);
    
    // Convert back to float and copy to output (planar format)
    for (size_t i = 0; i < frames; ++i) {
        output[i] = static_cast<float>(dblReverbOut[i]);           // Left
        output[i + frames] = static_cast<float>(dblReverbOut[i + frames]);  // Right
    }
}

void TonewheelSynth::process(float* output, size_t frames) {
#if defined(__SSE__)
    // Flush denormals (as the original audio callback did): decaying
    // reverb/Leslie tails otherwise turn into subnormal arithmetic and
    // can spike block times into xruns on the audio thread.
    _mm_setcsr(_mm_getcsr() | 0x8040); // FTZ | DAZ
#endif

    // RtAudio may hand back a larger block than requested at openStream()
    // time (the standalone creates the synth before opening the stream).
    // Grow the scratch buffers rather than writing past them.
    if (frames > maxBlockSize_) {
        maxBlockSize_ = frames;
        tempBuffer_.resize(frames);
        leslieBufferL_.resize(frames);
        leslieBufferR_.resize(frames);
    }

    // Update parameter smoothing (also resolves percussion bar/gain/slopes)
    updateParameterSmoothing();

    // Advance the percussion envelope once per block, then its wheel targets
    tickPercussion(frames);
    updatePercussionTargets(frames);

    // Calculate target levels from active notes
    setTargetLevels();
    
    // Calculate level steps for smooth transitions
    setLevelSteps();
    
    // Generate mono samples
    for (size_t i = 0; i < frames; ++i) {
        tempBuffer_[i] = generateSample();
    }

    // Tube saturation on the mono signal, before the Leslie (a driven
    // amp feeding the rotating speaker). Bit-exact bypass when disabled;
    // chunked internally, so frames > maxBlockSize_ grown above is safe.
    if (distortion_) {
        distortion_->process(tempBuffer_.data(), frames);
    }

    // Speaker response (IIR, no long FIR): amp -> speaker ->
    // Leslie. Bit-exact bypass when disabled; negligible group delay.
    if (speaker_) {
        speaker_->process(tempBuffer_.data(), frames);
    }

    // Process through effects chain (Leslie + Reverb)
    processEffects(output, frames);

    // Events are timestamped against rendered frames (click debounce).
    samplePosition_ += static_cast<int64_t>(frames);
}

} // namespace tonewheel