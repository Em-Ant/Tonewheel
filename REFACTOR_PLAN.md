# Tonewheel Organ Refactor Plan

## Goal
Separate the standalone application from the synthesis engine to enable reuse in plugins (VST3, AU, LV2, etc.) while maintaining the same sound and behavior.

## Current Architecture Analysis

### Issues with Current Code (`old_stuff/tonewheel.cpp`)
- **Global state**: 91 tonewheels, phases, levels, drawbars - all global variables
- **Tight coupling**: MIDI callback directly mutates synthesis state via mutex
- **No instance isolation**: Can't run multiple organ instances (needed for plugins)
- **Threading complexity**: Mutex between MIDI callback and audio callback risks priority inversion

### Key Components to Extract
1. **Tonewheel Synthesis Engine** - 91 virtual tonewheels, phases, gear ratios, chorus
2. **MIDI/Note Management** - Active notes, keyboard state, note stealing
3. **Parameter System** - Drawbars, chorus, tremulant, volume with smoothing
4. **Leslie Simulator** - Physical rotation model, Doppler effect (internal, optional)
5. **Reverb** - Stereo reverb (internal), always enabled

### Signal Flow
```
Tonewheel (mono) → [Leslie] → [Reverb] → Stereo Output
                    (optional)  (stereo→stereo)
```

**Leslie Disabled:** Mono signal is copied to both L/R channels, then processed by stereo reverb
**Leslie Enabled:** Leslie outputs stereo, processed by stereo reverb

---

## Phase 1: Foundation - Core Data Structures ✓
**Goal**: Create the basic synth state without processing logic

### Tasks
- [x] Create `src/synth/tonewheel_synth.h` with class declaration
- [x] Move global constants (TABLE_SIZE, gear ratios, wire matrix) to class
- [x] Define internal state arrays (91 tonewheels)
- [x] Create parameter structures (drawbars, chorus, tremulant)
- [x] Add basic constructor/destructor

### Deliverable
✓ `src/synth/tonewheel_synth.h` - Complete class declaration with all state
✓ `src/synth/tonewheel_synth.cpp` - Stub implementation with initialization

### Status: COMPLETE

---

## Phase 2: Synthesis Core - Audio Generation ✓
**Goal**: Port the audio generation code from `get_sample()`

### Tasks
- [x] Implement tonewheel phase accumulation
- [x] Port sine table lookup with interpolation
- [x] Add 91-wheel mixing with level interpolation
- [x] Port chorus implementation (36 additional oscillators)
- [x] Port tremulant (amplitude modulation)
- [x] Add compressor/gain staging
- [x] Implement process() main loop
- [x] Handle float/double conversion for effects

### Implementation Details
- `generateSample()`: Full 91-wheel synthesis with chorus and tremulant
- `setTargetLevels()`: Calculates wheel levels from active notes (replaces keyboard list)
- `setLevelSteps()`: Smooth level transitions (attack/release)
- `applyCompression()`: RMS-based compressor to prevent clipping
- `processEffects()`: Leslie + Reverb chain with format conversion
- `process()`: Main callback coordinating all synthesis steps

### Key Features
- Sample-by-sample processing for precise timing
- Transient counters for click-free note on/off
- Parameter smoothing to prevent zipper noise
- Volume normalization to prevent overload

### Deliverable
✓ Complete audio synthesis engine in `tonewheel_synth.cpp`

### Status: COMPLETE

### Deliverable
Working mono tonewheel synthesis (no Leslie yet).

---

## Phase 3: MIDI & Note Management
**Goal**: Port note on/off handling from `midicbk()`

### Tasks
- [ ] Create note event structures (NoteOn, NoteOff)
- [ ] Port wire matrix lookup (61 notes × 9 drawbars)
- [ ] Implement `noteOn(midiNote, velocity)` 
- [ ] Implement `noteOff(midiNote)`
- [ ] Port crosstalk calculation
- [ ] Port transient/smoothing system (wheel_level_step)
- [ ] Add active note tracking (replace `std::list keyboard`)

### Key Decisions
- Use fixed-size array for active notes (real-time safe)
- Port the transient counter system for click-free note changes

### Deliverable
Polyphonic note handling with proper Hammond percussion behavior.

---

## Phase 4: Parameter System
**Goal**: Add thread-safe parameter setters with smoothing

### Tasks
- [ ] Define all parameters (drawbars 0-8, chorus, tremulant, volume, etc.)
- [ ] Create atomic/float storage for each parameter
- [ ] Implement linear smoothing (target + current value)
- [ ] Add `setDrawbar()`, `setChorusLevel()`, etc.
- [ ] Port `set_target_levels()` logic

### Key Decisions
- Smoothing: Linear interpolation over 64 samples
- Storage: `std::atomic<float>` for thread safety (MIDI thread → audio thread)

### Deliverable
Parameter changes without zipper noise.

---

## Phase 5: Effects Chain - Leslie + Reverb
**Goal**: Integrate Leslie and Reverb into the synth

### Tasks
- [ ] Add `leslie_simulator` instance as member
- [ ] Add `reverb` instance as member
- [ ] Implement `setLeslieEnabled(bool)`
- [ ] Implement `setLeslieSpeed()` for slow/fast switching
- [ ] Add reverb parameter setters (room size, damping, dry/wet)
- [ ] Modify `process()` signal flow:
  - Generate mono tonewheel signal
  - If Leslie enabled: process through Leslie (stereo out)
  - If Leslie disabled: copy mono to L/R
  - Process stereo through reverb
  - Output final stereo wet signal

### Key Decisions
- Reverb always processes in stereo
- Leslie can be bypassed (mono→stereo copy)
- Reverb parameters exposed through synth API

### Deliverable
Complete effects chain with Leslie (optional) + Reverb (always on).

---

## Phase 6: Standalone Application
**Goal**: Create thin wrapper around synth engine

### Tasks
- [ ] Create new `src/main_standalone.cpp`
- [ ] Port RtAudio setup
- [ ] Port RtMidi setup with polling (not callbacks)
- [ ] Implement audio callback:
  ```cpp
  // 1. Poll MIDI messages
  // 2. Convert to NoteEvents
  // 3. synth.processMidi(events)
  // 4. synth.process(outputBuffer)  // Outputs final stereo with reverb
  ```
- [ ] Port command-line argument parsing
- [ ] Port signal handling (Ctrl+C cleanup)

### Key Decisions
- Single-threaded: MIDI polled in audio callback
- No mutexes needed
- Synth outputs final stereo signal (synthesis + Leslie + Reverb)

### Deliverable
Working standalone app with same CLI interface.

---

## Phase 7: Testing & Validation
**Goal**: Ensure refactor maintains sound quality

### Tasks
- [ ] Compare output with original implementation (same settings)
- [ ] Test all drawbar configurations
- [ ] Test polyphony (multiple notes)
- [ ] Test Leslie slow/fast switching
- [ ] Test edge cases (rapid note on/off)
- [ ] Verify no audio glitches or clicks

### Deliverable
Validated synth matching original behavior.

---

## Future Enhancements (Post-Refactor)
- [ ] Plugin wrappers (VST3, AU, LV2)
- [ ] Preset system
- [x] Additional effects: oversampled overdrive/distortion + IIR speaker simulation (`src/effects/`)
- [ ] MIDI learn for parameters
- [ ] GUI for drawbars and controls

---

## Technical Notes

### Buffer Layout
```
Planar Stereo Format:
[0 .. frames-1]           = Left channel
[frames .. 2*frames-1]    = Right channel
```

### Threading Model
```
Single Audio Thread:
┌─────────────────────────────────┐
│  Poll MIDI → Process Events     │
│  → Generate Audio → Output      │
└─────────────────────────────────┘
```

### Parameter Smoothing
All continuous parameters (drawbars, volume, chorus) use linear interpolation:
```cpp
// Per sample:
currentValue += (targetValue - currentValue) * smoothingCoeff;
```

### Memory Layout
- Avoid dynamic allocation in audio thread
- Use `std::array` for fixed-size buffers
- Pre-allocate Leslie delay lines in constructor

---

## Progress Log

### Session 1: 2026-02-09
- Created refactor plan document
- Completed Phase 1 - Foundation
  - Created `src/synth/tonewheel_synth.h` with complete class declaration
  - Created `src/synth/tonewheel_synth.cpp` with stub implementation
  - All state ported from original global variables
  - Parameter setters implemented with atomic storage
  - Effects (Leslie + Reverb) integrated into class
  - Code compiles successfully
- Completed Phase 2 - Synthesis Core
  - Implemented `generateSample()` with full 91-wheel synthesis
  - Ported chorus (36 oscillators), tremulant, and compressor
  - Implemented note management (active notes array replacing std::list)
  - Added transient counter system for smooth note transitions
  - Implemented process() coordinating all synthesis steps
  - Added float/double conversion for effects compatibility
  - Full audio pipeline: Tonewheel → Leslie → Reverb → Stereo Out
  - Code compiles successfully
- Next: Phase 3 - Standalone Application wrapper

### Session 2: [Date]
- ...

---

## Open Questions

1. **Block size**: Fixed at construction or variable per `process()` call?
   - *Decision*: Variable per call (more flexible for plugins)

2. **Sample rate**: Can it change dynamically?
   - *Decision*: Fixed at construction (simpler, standard practice)

3. **Reverb**: Inside synth or external?
   - *Decision*: Internal, after Leslie. Synth outputs final wet stereo signal.

4. **MIDI mapping**: Hardcoded or configurable?
   - *Decision*: Start hardcoded (CC70 for drawbars), make configurable later

5. **Presets**: Build-in or external?
   - *Decision*: External to synth class (host/plugin manages presets)
