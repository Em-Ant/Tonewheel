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

// Forward declarations for effects
class leslie_simulator;
class reverb;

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
    static constexpr int MAX_ACTIVE_NOTES = 16;     // Max polyphony
    static constexpr int SMOOTHING_SAMPLES = 64;    // Parameter smoothing length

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
    // Active Note Management (replaces std::list<short> keyboard)
    //========================================================================
    std::array<int, MAX_ACTIVE_NOTES> activeNotes_;
    int numActiveNotes_;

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
        std::atomic<float> transientMs{8.0f};
        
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