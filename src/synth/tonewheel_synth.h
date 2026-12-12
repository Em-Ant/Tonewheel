/************************************************************
 * Tonewheel Organ Synthesizer Engine
 * 
 * Self-contained Hammond tonewheel organ emulation
 * Phase 1: Foundation - Core Data Structures
 ************************************************************/

#ifndef TONEWHEEL_SYNTH_H
#define TONEWHEEL_SYNTH_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "key_click.h"

// Forward declarations for effects
class leslie_simulator;
class reverb;
class distortion;
class speaker_simulator;

namespace tonewheel {

// MIDI message structure for event passing
struct MidiMessage {
    std::vector<unsigned char> data;
    
    bool isNoteOn() const { return data.size() >= 3 && (data[0] & 0xF0) == 0x90 && data[2] > 0; }
    bool isNoteOff() const { 
        return data.size() >= 3 && ((data[0] & 0xF0) == 0x80 || ((data[0] & 0xF0) == 0x90 && data[2] == 0)); 
    }
    int getNote() const { return data.size() >= 2 ? data[1] : -1; }
    int getVelocity() const { return data.size() >= 3 ? data[2] : 0; }
};

// Percussion harmonic selection (B-3 style touch-response percussion):
// the decaying ping is taken from the 2nd or 3rd harmonic of each held note.
enum class PercussionHarmonic { Off, Second, Third };

// Note event for internal processing
struct NoteEvent {
    enum Type { NoteOn, NoteOff } type;
    int note;       // MIDI note number (36-96 for Hammond range)
    float velocity; // 0.0 - 1.0
};

class TonewheelSynth {
public:
    // Constructor / Destructor
    TonewheelSynth(double sampleRate, size_t maxBlockSize);
    ~TonewheelSynth();

    // Disable copy/move (audio resources)
    TonewheelSynth(const TonewheelSynth&) = delete;
    TonewheelSynth& operator=(const TonewheelSynth&) = delete;
    TonewheelSynth(TonewheelSynth&&) = delete;
    TonewheelSynth& operator=(TonewheelSynth&&) = delete;

    // MIDI Processing (call from audio thread)
    void processMidi(const std::vector<MidiMessage>& messages);
    void processNoteEvent(const NoteEvent& event);

    // Main audio processing
    // Output is planar stereo: [left 0..frames-1, right frames..2*frames-1]
    void process(float* output, size_t frames);

    // Parameter Setters (thread-safe, smoothed internally)
    void setDrawbar(int bar, float value);           // bar 0-8, value 0.0-0.8 (digit/10, as in the original)
    void setChorusLevel(float level);                // 0.0 - 1.0
    void setTremulantLevel(float level);             // 0.0 - 1.0
    void setTremulantFrequency(float freq);          // Hz
    void setVolume(float volume);                    // 0.0 - 1.0
    void setCrosstalk(float amount);                 // 0.0 - 1.0
    void setTransientMs(float ms);                   // Attack time in ms
    void setKeyClickLevel(float level);              // 0.0 - 1.0 (0 = silent)

    // Percussion controls (simplified port of the monolith's perc_envelope)
    void setPercussionHarmonic(PercussionHarmonic harmonic);
    void setPercussionFast(bool fast);               // true=fast decay, false=slow
    void setPercussionSoft(bool soft);               // true=soft level, false=normal
    
    // Leslie controls
    void setLeslieEnabled(bool enabled);
    void setLeslieSpeed(float slowRpm, float fastRpm);
    void setLeslieSpeedMode(bool fast);              // true=fast, false=slow
    void setLeslieStereoWidth(float width);          // 0.0 - 1.0
    
    // Reverb controls
    void setReverbRoom(double room);                 // 0.0 - 1.0
    void setReverbDamping(double damping);           // 0.0 - 1.0
    void setReverbDry(double dry);                   // 0.0 - 1.0
    void setReverbWet(double wet);                   // 0.0 - 1.0

    // Distortion controls (mono, pre-Leslie; bypassed by default)
    void setDistortionEnabled(bool enabled);
    void setDistortionDrive(float drive);            // 0.0 - 1.0
    void setDistortionTone(float tone);              // 0.0 - 1.0 (dark..open)
    void setDistortionOutput(float output);          // 0.0 - 1.0
    void setOversampling(int factor);                // 1, 2, 4 or 8 (default 4)

    // Speaker simulation controls (fixed IIR speaker response,
    // pre-Leslie; bypassed by default)
    void setSpeakerEnabled(bool enabled);

    // Global controls
    void setSampleRate(double sampleRate);
    void reset();

private:
    //========================================================================
    // Constants
    //========================================================================
    static constexpr size_t TABLE_SIZE = 1024;      // Sine table size
    static constexpr size_t TREM_SIZE = 48;         // Tremulant wave size
    static constexpr int NUM_TONEWHEELS = 91;       // Total tonewheels
    static constexpr int NUM_DRAWBARS = 9;          // 9 drawbars
    static constexpr int NUM_NOTES = 61;            // C2 to C7 (MIDI 36-96)
    static constexpr int CHORUS_WHEELS = 36;        // Number of chorus oscillators
    static constexpr int SMOOTHING_SAMPLES = 64;    // Parameter smoothing length

    // Percussion envelope segment times. The ratios and structure keep the
    // monolith's simplified two-segment linear shape, but the absolute times
    // are retimed from the B-3 AO-28 circuit (C31 = 0.33 uF; slow decay
    // through R58 = 4.7 Mohm, tau ~= 1.55 s; fast decay through
    // R57 || R58 ~= 1.14 Mohm, tau ~= 0.38 s). With the grid drifting
    // +25 V -> ~+15 V cutoff and the cutoff-pot asymptote just below
    // cutoff, the audible decay ends after ~3.7 s (slow) / ~0.9 s (fast),
    // crossing the 0.26 level at ~1.73 s / ~0.42 s. The monolith's original
    // 120/500 ms + 120/600 ms segments were ~3.5x too fast.
    static constexpr double PERC_ATTACK_MS = 2.0;  // onset dezipper only; hardware onset is immediate
    static constexpr double PERC_DECAY_FAST_MS = 419.0;
    static constexpr double PERC_SUSTAIN_DECAY_FAST_MS = 481.0;
    static constexpr double PERC_DECAY_SLOW_MS = 1732.0;
    static constexpr double PERC_SUSTAIN_DECAY_SLOW_MS = 1987.0;
    static constexpr float PERC_SUSTAIN_LEVEL = 0.26f;
    // Recharge of C31 after all keys are released: (R55+R56) * C31
    // = (82k + 22k) * 0.33uF ~= 34.3 ms. The next ping's amplitude scales
    // with 1 - exp(-emptyMs / tau), as in the hardware.
    static constexpr double PERC_RECHARGE_MS = 34.32;
    static constexpr float PERC_GAIN_NORMAL = 1.5f;
    static constexpr float PERC_GAIN_SOFT = 1.0f;
    static constexpr int PERC_BAR_SECOND = 3;       // drawbar index of 2nd harmonic (4')
    static constexpr int PERC_BAR_THIRD = 4;        // drawbar index of 3rd harmonic (2 2/3')
    static constexpr int PERC_MUTED_BAR = 8;        // 1' drawbar, muted while percussion is on

    //========================================================================
    // Static Data (initialized once)
    //========================================================================
    std::array<float, TABLE_SIZE + 1> sineTable_;   // Sine lookup table
    std::array<float, 12> gearRatios_;              // 12 tone gear ratios
    
    // Wire matrix: 61 notes × 9 drawbars → tonewheel indices (1-91)
    // Stored as flat array: wireMatrix_[note * 9 + bar]
    std::array<short, NUM_NOTES * NUM_DRAWBARS> wireMatrix_;
    
    // Crosstalk mapping
    std::array<short, NUM_TONEWHEELS> crosstalkMap_;

    //========================================================================
    // Tonewheel State (91 wheels)
    //========================================================================
    std::array<double, NUM_TONEWHEELS> wheelPhase_;         // Current phase
    std::array<float, NUM_TONEWHEELS> wheelFrequency_;      // Base frequency
    std::array<float, NUM_TONEWHEELS> wheelLevel_;          // Current level
    std::array<float, NUM_TONEWHEELS> wheelTargetLevel_;    // Target level
    std::array<short, NUM_TONEWHEELS> wheelTransientCounter_; // Attack counter
    std::array<double, NUM_TONEWHEELS> wheelLevelStep_;     // Level increment per sample

    //========================================================================
    // Chorus State (36 oscillators)
    //========================================================================
    std::array<float, CHORUS_WHEELS> chorusFreqLow_;
    std::array<float, CHORUS_WHEELS> chorusFreqHigh_;
    std::array<double, CHORUS_WHEELS> chorusPhaseLow_;
    std::array<double, CHORUS_WHEELS> chorusPhaseHigh_;

    //========================================================================
    // Tremulant State
    //========================================================================
    std::array<float, TREM_SIZE + 1> tremulantWave_; // +1: interpolation reads wave[intIndex + 1] at phase 47.x (index 48 must be valid, as in the original 49-entry table)
    double tremulantPhase_;

    //========================================================================
    // Active Note Management: fixed per-key gate for all 61 notes.
    // (The tonewheels run continuously, so held notes are just gates into
    // the wire matrix; a compact list with a polyphony cap buys nothing.)
    //========================================================================
    std::array<bool, NUM_NOTES> heldNotes_{};
    int heldNoteCount_ = 0;

    // Key-click retrigger debounce (per note, in samples; -1 = none). A
    // virtual keyboard's auto-repeat sends note-off/note-on pairs a block
    // apart while a key is held; without this, every pair restacks a click.
    // A same-key release+repress inside CLICK_DEBOUNCE_MS is not a human
    // gesture, so it fires no click (the note gate itself is unaffected).
    static constexpr double CLICK_DEBOUNCE_MS = 25.0;
    std::array<int64_t, NUM_NOTES> noteOnSample_{};
    std::array<int64_t, NUM_NOTES> noteOffSample_{};
    int64_t samplePosition_ = 0;  // frames rendered so far (event timestamps)

    //========================================================================
    // Percussion State (simplified port of perc_envelope)
    //========================================================================
    struct PercussionParams {
        std::atomic<int> harmonic{-1};      // -1 off, else drawbar index (3 or 4)
        std::atomic<bool> fast{false};
        std::atomic<float> gain{PERC_GAIN_NORMAL};
        float gainSmoothed = PERC_GAIN_NORMAL;
        int bar = -1;                       // resolved per block
        bool fastApplied = false;           // fast value the slopes were built from
    } percParams_;

    struct PercussionEnvelope {
        enum class Stage { Idle, Attack, Decay, SustainDecay };
        Stage stage = Stage::Idle;
        float level = 0.0f;
        float recharge = 1.0f;              // capacitor charge, 0..1 (trig. amp scale)
        float triggerScale = 1.0f;          // recharge captured at trigger time
    } percEnv_;

    double percAttackRate_ = 0.0;           // per-sample level slopes
    double percDecayRate_ = 0.0;
    double percSustainDecayRate_ = 0.0;
    std::array<float, NUM_TONEWHEELS> percTargetLevel_{};
    std::array<float, NUM_TONEWHEELS> percLevel_{};
    std::array<double, NUM_TONEWHEELS> percLevelStep_{};

    //========================================================================
    // Parameters (with atomic storage for thread safety)
    //========================================================================
    struct Parameters {
        std::array<std::atomic<float>, NUM_DRAWBARS> drawbars;
        std::atomic<float> chorusLevel{0.4f};
        std::atomic<float> tremulantLevel{0.3f};
        std::atomic<float> tremulantFreq{3.0f};
        std::atomic<float> volume{0.8f};
        std::atomic<float> crosstalk{0.05f};
        std::atomic<float> transientMs{2.0f};  // ~2 ms tau: contact-close attack (see setLevelSteps)
        
        // Smoothed values (internal)
        std::array<float, NUM_DRAWBARS> drawbarsSmoothed;
        float chorusLevelSmoothed = 0.4f;
        float tremulantLevelSmoothed = 0.3f;
        float volumeSmoothed = 0.8f;
        float crosstalkSmoothed = 0.05f;
    } params_;

    //========================================================================
    // Leslie Parameters
    //========================================================================
    struct LeslieParams {
        std::atomic<bool> enabled{true};
        std::atomic<float> slowRpm{40.0f};
        std::atomic<float> fastRpm{400.0f};
        std::atomic<bool> fastMode{false};
        std::atomic<float> stereoWidth{0.7f};
    } leslieParams_;

    //========================================================================
    // Reverb Parameters
    //========================================================================
    struct ReverbParams {
        std::atomic<double> room{0.5};
        std::atomic<double> damping{0.5};
        std::atomic<double> dry{0.5};
        std::atomic<double> wet{0.3};
    } reverbParams_;

    //========================================================================
    // Compressor State
    //========================================================================
    struct Compressor {
        float ratio = 2.5f;
        float limit = -0.2f;
        float threshold = -10.0f;
        float level = 1.0f;
        float target = 1.0f;
        float step = 0.0f;
        float transientMs = 60.0f;
        int transientSamples = 1;
        int counter = 0;
    } comp_;

    //========================================================================
    // Audio Configuration
    //========================================================================
    double sampleRate_;
    size_t maxBlockSize_;
    double phaseIncrement_;     // TABLE_SIZE / sampleRate
    double tremulantIncrement_; // TREM_SIZE / sampleRate
    
    // Volume coefficient (normalization)
    float volumeCoeff_;
    float normalizedVolume_;

    //========================================================================
    // Effects Instances
    //========================================================================
    leslie_simulator* leslie_;
    reverb* reverb_;
    distortion* distortion_;  // oversampled saturation, mono pre-Leslie
    speaker_simulator* speaker_;  // IIR speaker response, pre-Leslie
    KeyClick keyClick_;  // key-start/release contact click, before Leslie

    //========================================================================
    // Temporary Buffers (pre-allocated)
    //========================================================================
    std::vector<float> tempBuffer_;      // Mono synthesis buffer
    std::vector<float> leslieBufferL_;   // Leslie left output
    std::vector<float> leslieBufferR_;   // Leslie right output

    //========================================================================
    // Initialization
    //========================================================================
    void initializeTables();
    void initializeTonewheels();
    void initializeChorus();
    void initializeTremulant();
    void initializeWireMatrix();
    void initializeCrosstalk();
    void initializeCompressor();
    void allocateEffects();

    //========================================================================
    // Internal Processing
    //========================================================================
    void updateParameterSmoothing();
    void recomputePercussionSlopes();
    void tickPercussion(size_t frames);
    void updatePercussionTargets(size_t frames);
    void resetPercussion();
    void setTargetLevels();
    void setLevelSteps();
    float getSineValue(double phase) const;
    float getTremulantValue(double phase) const;
    void applyCompression(float estimatedRms);
    float generateSample();
    void processEffects(float* output, size_t frames);
};

} // namespace tonewheel

#endif // TONEWHEEL_SYNTH_H