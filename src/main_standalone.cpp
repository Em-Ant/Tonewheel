/************************************************************
 * Tonewheel Organ Standalone Application
 * 
 * Thin wrapper around TonewheelSynth engine
 * Phase 3: Standalone Application
 ************************************************************/

#include <iostream>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <getopt.h>
#include <signal.h>
#include <cstring>

#include "RtAudio.h"
#include "RtMidi.h"
#include "synth/tonewheel_synth.h"

using namespace tonewheel;

// Global for signal handling
static RtAudio* g_dac = nullptr;
static TonewheelSynth* g_synth = nullptr;
static RtMidiIn* g_midiIn = nullptr;

// Configuration
struct Config {
    unsigned int sampleRate = 44100;
    unsigned int bufferSize = 128;
    unsigned int midiPort = 0;
    unsigned int audioDevice = 0;
    
    // Synth parameters
    float drawbars[9] = {0.8f, 0.8f, 0.6f, 0.4f, 0.3f, 0.2f, 0.3f, 0.5f, 0.6f};
    float volume = 0.8f;
    float chorusLevel = 0.4f;
    float tremulantLevel = 0.3f;
    float tremulantFreq = 3.0f;
    float crosstalk = 0.05f;
    float transientMs = 2.0f;
    float keyClickLevel = KeyClick::DEFAULT_LEVEL;
    int percussionHarmonic = 0;   // 0=off, 2=2nd harmonic, 3=3rd harmonic
    bool percFast = false;
    bool percSoft = false;
    
    // Effects (defaults preserved from the original tonewheel.cpp)
    double reverbRoom = 0.84;
    double reverbDamping = 0.2;
    double reverbDry = 0.1;
    double reverbWet = 0.8;
    bool leslieEnabled = true;
    bool leslieFast = false;
    float leslieWidth = 0.7f;

    // Distortion (bypassed by default; --drive enables it)
    bool distortionEnabled = false;
    float distDrive = 0.35f;
    float distTone = 0.7f;
    float distOutput = 0.8f;
    int oversample = 4;

    // Speaker simulation (IIR speaker response; off by default)
    bool speakerEnabled = false;
} g_config;

void printUsage(const char* programName) {
    std::cout << "\nTONEWHEEL ORGAN SYNTH - Standalone\n"
              << "Usage: " << programName << " [Options]\n\n"
              << "Valid Options:\n"
              << " -s, --sample_rate <Hz>         Sample rate (default: 44100)\n"
              << " -b, --buffer_size <samples>    Buffer size (default: 128)\n"
              << " -d, --drawbars <9digits>       Drawbars 0-8 (e.g., 886660143)\n"
              << " -V, --volume <0-10>            Master volume\n"
              << " -c, --chorus <0-100>           Chorus level (percent)\n"
              << " -t, --tremulant_level <0-100>  Tremulant depth (percent)\n"
              << " -f, --tremulant_frequency <Hz> Tremulant speed\n"
              << " -x, --xtalk <0-100>            Crosstalk level (percent)\n"
              << " -K, --key_click <0-100>        Key click level (percent, 0=off)\n"
              << " -T, --reverb_time <0-1>        Reverb room size\n"
              << " -r, --reverb_damping <0-1>     Reverb damping\n"
              << " -D, --reverb_dry <0-1>         Reverb dry level\n"
              << " -W, --reverb_wet <0-1>         Reverb wet level\n"
              << " --no_leslie, -L                Disable Leslie simulator\n"
              << " -l, --leslie_speed <1|2>       Leslie initial speed (1=slow, 2=fast)\n"
              << " --leslie_width <0-1>           Leslie stereo width\n"
              << " --drive <0-100>                Distortion drive, percent (enables distortion)\n"
              << " --dist_tone <0-100>            Distortion tone, percent (0=dark, 100=open)\n"
              << " --dist_output <0-100>          Distortion output level, percent\n"
              << " --oversample <1|2|4|8>         Distortion oversampling ratio (default: 4)\n"
              << " --no_distortion                Bypass distortion (the default)\n"
              << " --speaker                      Enable speaker simulation (IIR speaker response)\n"
              << " --no_speaker                   Bypass speaker simulation (the default)\n"
              << " -P, --percussion <0|2|3>       Percussion harmonic (0=off, 2=2nd, 3=3rd)\n"
              << " -F, --percussion_fast          Percussion fast decay\n"
              << " -S, --percussion_soft          Percussion soft volume\n"
              << " -M, --midi_device <num>        MIDI input device\n"
              << " -A, --audio_device <num>       Audio output device\n"
              << " -h, --help                     Show this help\n\n";
}

// Returns 1 to proceed, 0 for --help, -1 for a parse error.
int parseArguments(int argc, char** argv) {
    struct option opts[] = {
        {"sample_rate", 1, NULL, 's'},
        {"buffer_size", 1, NULL, 'b'},
        {"drawbars", 1, NULL, 'd'},
        {"volume", 1, NULL, 'V'},
        {"chorus", 1, NULL, 'c'},
        {"tremulant_level", 1, NULL, 't'},
        {"tremulant_frequency", 1, NULL, 'f'},
        {"tremulant_freq", 1, NULL, 'f'},
        {"xtalk", 1, NULL, 'x'},
        {"key_click", 1, NULL, 'K'},
        {"reverb_time", 1, NULL, 'T'},
        {"reverb_damping", 1, NULL, 'r'},
        {"reverb_dry", 1, NULL, 'D'},
        {"reverb_wet", 1, NULL, 'W'},
        {"no_leslie", 0, NULL, 1},
        {"leslie_width", 1, NULL, 2},
        {"drive", 1, NULL, 3},
        {"dist_tone", 1, NULL, 4},
        {"dist_output", 1, NULL, 5},
        {"oversample", 1, NULL, 6},
        {"no_distortion", 0, NULL, 7},
        {"speaker", 0, NULL, 8},
        {"no_speaker", 0, NULL, 9},
        {"leslie_speed", 1, NULL, 'l'},
        {"leslie_disable", 0, NULL, 'L'},
        {"percussion", 1, NULL, 'P'},
        {"percussion_fast", 0, NULL, 'F'},
        {"percussion_soft", 0, NULL, 'S'},
        {"midi_device", 1, NULL, 'M'},
        {"audio_device", 1, NULL, 'A'},
        {"help", 0, NULL, 'h'},
        {0, 0, 0, 0}
    };
    
    int c;
    while ((c = getopt_long(argc, argv, "s:b:d:V:c:t:f:x:K:T:r:D:W:l:LP:FShM:A:", opts, NULL)) != -1) {
        switch (c) {
            case 's':
                g_config.sampleRate = static_cast<unsigned int>(atoi(optarg));
                break;
            case 'b':
                g_config.bufferSize = static_cast<unsigned int>(atoi(optarg));
                break;
            case 'd':
                for (int i = 0; i < 9 && optarg[i] != '\0'; i++) {
                    short val = optarg[i] - '0';
                    if (val > 8) val = 8;  // drawbars are 0-8, as in the original
                    g_config.drawbars[i] = (val > 0) ? val / 10.0f : 0.0f;
                }
                break;
            case 'V':
                g_config.volume = atoi(optarg) / 10.0f;
                break;
            case 'c':
                g_config.chorusLevel = atoi(optarg) / 100.0f;
                break;
            case 't':
                g_config.tremulantLevel = atoi(optarg) / 100.0f;
                break;
            case 'f':
                g_config.tremulantFreq = atof(optarg);
                break;
            case 'x':
                g_config.crosstalk = atoi(optarg) / 100.0f;
                break;
            case 'K':
                g_config.keyClickLevel = atoi(optarg) / 100.0f;
                break;
            case 'T':
                g_config.reverbRoom = atof(optarg);
                break;
            case 'r':
                g_config.reverbDamping = atof(optarg);
                break;
            case 'D':
                g_config.reverbDry = atof(optarg);
                break;
            case 'W':
                g_config.reverbWet = atof(optarg);
                break;
            case 1:  // --no_leslie
                g_config.leslieEnabled = false;
                break;
            case 2:  // --leslie_width
                g_config.leslieWidth = atof(optarg);
                break;
            case 3:  // --drive (enables distortion)
                g_config.distortionEnabled = true;
                g_config.distDrive = std::max(0, std::min(100, atoi(optarg))) / 100.0f;
                break;
            case 4:  // --dist_tone
                g_config.distTone = std::max(0, std::min(100, atoi(optarg))) / 100.0f;
                break;
            case 5:  // --dist_output
                g_config.distOutput = std::max(0, std::min(100, atoi(optarg))) / 100.0f;
                break;
            case 6:  // --oversample
                g_config.oversample = atoi(optarg);
                break;
            case 7:  // --no_distortion
                g_config.distortionEnabled = false;
                break;
            case 8:  // --speaker
                g_config.speakerEnabled = true;
                break;
            case 9:  // --no_speaker
                g_config.speakerEnabled = false;
                break;
            case 'l':  // --leslie_speed 1=slow, 2=fast (original CLI)
                g_config.leslieFast = (atoi(optarg) == 2);
                break;
            case 'L':  // --leslie_disable (original CLI)
                g_config.leslieEnabled = false;
                break;
            case 'P':  // --percussion (original CLI: 2 = 2nd harm, 3 = 3rd harm)
                {
                    int v = atoi(optarg);
                    g_config.percussionHarmonic = (v == 2 || v == 3) ? v : 0;
                }
                break;
            case 'F':  // --percussion_fast (original CLI)
                g_config.percFast = true;
                break;
            case 'S':  // --percussion_soft (original CLI)
                g_config.percSoft = true;
                break;
            case 'M':
                g_config.midiPort = static_cast<unsigned int>(atoi(optarg));
                break;
            case 'A':
                g_config.audioDevice = static_cast<unsigned int>(atoi(optarg));
                break;
            case 'h':
                printUsage(argv[0]);
                return 0;
            default:
                printUsage(argv[0]);
                return -1;
        }
    }
    return 1;
}

void configureSynth(TonewheelSynth& synth) {
    // Set drawbars
    for (int i = 0; i < 9; i++) {
        synth.setDrawbar(i, g_config.drawbars[i]);
    }
    
    // Set parameters
    synth.setVolume(g_config.volume);
    synth.setChorusLevel(g_config.chorusLevel);
    synth.setTremulantLevel(g_config.tremulantLevel);
    synth.setTremulantFrequency(g_config.tremulantFreq);
    synth.setCrosstalk(g_config.crosstalk);
    synth.setTransientMs(g_config.transientMs);
    synth.setKeyClickLevel(g_config.keyClickLevel);

    // Percussion (simplified port of the monolith's perc_envelope)
    synth.setPercussionHarmonic(
        g_config.percussionHarmonic == 2 ? PercussionHarmonic::Second :
        g_config.percussionHarmonic == 3 ? PercussionHarmonic::Third :
                                           PercussionHarmonic::Off);
    synth.setPercussionFast(g_config.percFast);
    synth.setPercussionSoft(g_config.percSoft);
    
    // Set effects
    synth.setLeslieEnabled(g_config.leslieEnabled);
    synth.setLeslieSpeed(45.0f, 400.0f);  // horn RPMs of the original presets
    synth.setLeslieSpeedMode(g_config.leslieFast);
    synth.setLeslieStereoWidth(g_config.leslieWidth);
    synth.setReverbRoom(g_config.reverbRoom);
    synth.setReverbDamping(g_config.reverbDamping);
    synth.setReverbDry(g_config.reverbDry);
    synth.setReverbWet(g_config.reverbWet);

    // Distortion (oversampled tube saturation, pre-Leslie)
    synth.setDistortionEnabled(g_config.distortionEnabled);
    synth.setDistortionDrive(g_config.distDrive);
    synth.setDistortionTone(g_config.distTone);
    synth.setDistortionOutput(g_config.distOutput);
    synth.setOversampling(g_config.oversample);

    // Speaker simulation (IIR speaker response, pre-Leslie)
    synth.setSpeakerEnabled(g_config.speakerEnabled);
}

int audioCallback(void* outputBuffer, void* inputBuffer,
                  unsigned int nBufferFrames, double streamTime,
                  RtAudioStreamStatus status, void* userData) {
    (void)inputBuffer;
    (void)streamTime;
    
    (void)status;  // no iostream on the audio thread

    TonewheelSynth* synth = static_cast<TonewheelSynth*>(userData);
    float* output = static_cast<float*>(outputBuffer);

    // Poll MIDI and collect messages. Scratch vectors are reused across
    // callbacks so an idle block allocates nothing.
    static thread_local std::vector<MidiMessage> midiMessages;
    static thread_local std::vector<unsigned char> message;
    midiMessages.clear();

    if (g_midiIn) {
        do {
            g_midiIn->getMessage(&message);
            if (!message.empty()) {
                MidiMessage msg;
                msg.data = message;
                midiMessages.push_back(msg);
            }
        } while (!message.empty());
    }

    // Process MIDI events
    synth->processMidi(midiMessages);

    // Generate audio (planar stereo output)
    synth->process(output, nBufferFrames);
    
    return 0;
}

void signalHandler(int signo) {
    std::cout << "\nExit requested...\n";
    
    if (g_dac && g_dac->isStreamRunning()) {
        try {
            g_dac->stopStream();
        } catch (RtAudioError& e) {
            e.printMessage();
        }
    }
    
    if (g_dac && g_dac->isStreamOpen()) {
        g_dac->closeStream();
    }
    
    delete g_synth;
    delete g_midiIn;
    delete g_dac;
    
    std::cout << "Goodbye!\n";
    exit(0);
}

int main(int argc, char** argv) {
    // Parse command line arguments
    int parseResult = parseArguments(argc, argv);
    if (parseResult != 1) {
        return parseResult == 0 ? 0 : 1;  // --help exits 0, bad options exit 1
    }
    
    // Setup signal handlers
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);
    
    std::cout << "\n========================================\n"
              << "  TONEWHEEL ORGAN SYNTH - Standalone\n"
              << "========================================\n\n";
    
    // Create synth engine
    std::cout << "Initializing synthesizer...\n";
    g_synth = new TonewheelSynth(g_config.sampleRate, g_config.bufferSize);
    configureSynth(*g_synth);
    
    // Setup MIDI
    std::cout << "Initializing MIDI...\n";
    try {
        g_midiIn = new RtMidiIn();
    } catch (RtMidiError& error) {
        std::cerr << "MIDI Error: " << error.getMessage() << std::endl;
        delete g_synth;
        return 1;
    }
    
    unsigned int nPorts = g_midiIn->getPortCount();
    std::cout << "Found " << nPorts << " MIDI input device(s)\n";
    
    if (nPorts == 0) {
        std::cerr << "No MIDI input devices found!\n";
        delete g_synth;
        delete g_midiIn;
        return 1;
    }
    
    // List MIDI devices
    for (unsigned int i = 0; i < nPorts; i++) {
        try {
            std::cout << "  " << (i + 1) << ": " << g_midiIn->getPortName(i) << "\n";
        } catch (RtMidiError& error) {
            error.printMessage();
        }
    }
    
    // Open MIDI port
    if (g_config.midiPort == 0 || g_config.midiPort > nPorts) {
        std::cout << "Opening default MIDI device (#1)\n";
        g_midiIn->openPort(0);
    } else {
        std::cout << "Opening MIDI device #" << g_config.midiPort << "\n";
        g_midiIn->openPort(g_config.midiPort - 1);
    }
    
    // Don't use callback - we'll poll in audio thread
    g_midiIn->ignoreTypes(false, false, false);
    
    // Setup RtAudio
    std::cout << "\nInitializing Audio...\n";
    try {
        g_dac = new RtAudio();
    } catch (RtAudioError& error) {
        std::cerr << "Audio Error: " << error.getMessage() << std::endl;
        delete g_synth;
        delete g_midiIn;
        return 1;
    }
    
    unsigned int audioCount = g_dac->getDeviceCount();
    std::cout << "Found " << audioCount << " audio output device(s)\n";
    
    if (audioCount == 0) {
        std::cerr << "No audio output devices found!\n";
        delete g_synth;
        delete g_midiIn;
        delete g_dac;
        return 1;
    }
    
    // List audio devices
    for (unsigned int i = 0; i < audioCount; i++) {
        RtAudio::DeviceInfo info = g_dac->getDeviceInfo(i);
        std::cout << "  " << (i + 1) << ": " << info.name << "\n";
    }
    
    // Configure audio stream
    RtAudio::StreamParameters params;
    if (g_config.audioDevice == 0 || g_config.audioDevice > audioCount) {
        std::cout << "Opening default audio device\n";
        params.deviceId = g_dac->getDefaultOutputDevice();
    } else {
        std::cout << "Opening audio device #" << g_config.audioDevice << "\n";
        params.deviceId = g_config.audioDevice - 1;
    }
    params.nChannels = 2;
    params.firstChannel = 0;
    
    RtAudio::StreamOptions options;
    options.flags = RTAUDIO_MINIMIZE_LATENCY | RTAUDIO_HOG_DEVICE | 
                    RTAUDIO_SCHEDULE_REALTIME | RTAUDIO_NONINTERLEAVED;
    
    unsigned int bufferSize = g_config.bufferSize;
    
    try {
        g_dac->openStream(&params, nullptr, RTAUDIO_FLOAT32,
                         g_config.sampleRate, &bufferSize, 
                         &audioCallback, g_synth, &options);
        g_dac->startStream();
    } catch (RtAudioError& e) {
        std::cerr << "Audio Error: " << e.getMessage() << std::endl;
        delete g_synth;
        delete g_midiIn;
        delete g_dac;
        return 1;
    }
    
    std::cout << "\n========================================\n"
              << "  Ready! Press Enter to quit...\n"
              << "========================================\n";
    
    // Wait for user input
    std::cin.get();
    
    // Cleanup
    signalHandler(0);
    
    return 0;
}