#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "Chords.h"
#include "SoundEngine.h"
#include "Take.h"

// One key plays a whole neo soul chord. White keys = the chord set's chords,
// black keys = related chords that lead into the next white key.
// Split mode: keys below the split point use zone A, keys above use zone B,
// each with its own chord set, key, scale, extensions, octave and sound.
class SoulKeysProcessor : public juce::AudioProcessor
{
public:
    static constexpr int numZones = 2;
    static constexpr int scaleSlot = 50;  // chord-set index of "Key & Scale"
    static constexpr int fileSlot = 51;   // chord-set index of "From file"
    static constexpr int libraryStart = 52; // first of "My Presets" (your saved and imported presets)
    static constexpr int maxLibrary = 200;

    SoulKeysProcessor();
    ~SoulKeysProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    using AudioProcessor::processBlock;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    juce::UndoManager undoManager;            // must be created before apvts
    juce::AudioProcessorValueTreeState apvts;

    // Compare: two complete setups to flip between
    int compareSlot() const { return activeSlot; }
    void switchCompare (int slot);
    void copyCompareSlot();                   // current setup -> the other slot
    juce::MidiKeyboardState keyboardState;

    // Parameter id for a zone: zone A uses the plain id, zone B adds "B"
    static juce::String pid (int zone, const char* base) { return zone == 0 ? juce::String (base) : juce::String (base) + "B"; }

    int numChordSets() const;

    // My Presets: .soulkeys files in Documents/Dodge City Plugins/Soul Keys/Presets
    void reloadLibrary();
    juce::String importPreset (const juce::File& file, int zone);          // returns an error, or empty when it worked
    juce::String saveZoneAsPreset (int zone, const juce::String& name);   // the zone's chords as currently set (key applied)
    ChordSet zoneChordsAsSet (int zone) const;

    // Recording what's played. With Count-in on, REC gives one bar of clicks first.
    using RecEvent = TakeEvent;
    void startRecording();
    void stopRecording();
    bool isRecording() const { return recState.load() == 2; }
    bool isCountingIn() const { return recState.load() == 1; }
    int countInBeatsLeft() const { return countInLeft.load(); }
    void drainRecording (std::vector<RecEvent>& into);
    double takeTempo() const { return recBpm.load(); }               // the tempo the last take was recorded at
    bool hostTempoKnown() const { return hostBpmKnown.load(); }
    double currentTempo() const;   // the DAW's tempo with "Sync to DAW tempo" on (when the DAW sends one), else the Tempo setting

    // Plays a take back through the plugin's own sound (times in seconds, bar lines every 4 beats at bpm)
    void startPlayback (std::vector<RecEvent> events, double bpm);
    void stopPlayback();
    bool isPlaying() const { return playing.load() || playRequest.load(); }
    double playbackPosition() const { return playPos.load(); }

    // Hear the chord on a key without it counting as played (no suggestions, history or recording change)
    void audition (int zone, int slot);

    // Chords played so far (message thread only): used to spot progressions and learn your habits
    struct Played { Chord chord; int zone = 0; int slot = 0; };
    void updateChordHistory();
    const std::vector<Played>& chordHistory() const { return history; }
    const std::map<juce::String, int>* habitsAfter (const juce::String& chordName) const;
    void forgetHabits() { habits.clear(); }
    double hostBpm() const { return bpm.load(); }
    juce::String chordSetName (int zone, int index) const;
    ChordSet getChordSet (int zone, int index) const;   // as written, before key transposition
    void setUserChords (int zone, const ChordSet& set); // also selects "From file" for that zone
    bool hasUserChords (int zone) const;

    bool splitOn() const { return param (splitParam) > 0.5f; }
    int splitPoint() const { return juce::roundToInt (param (splitPointParam)); }
    int zoneOf (int key) const { return splitOn() && key >= splitPoint() ? 1 : 0; }

    // Two-octave layout: a main octave with the preset's chords, then a passing octave whose keys lead into
    // the chord on the same key. Without split the main octave is C3-B3 and the passing octave C4-B4, repeating
    // every two octaves; with split, zone B starts its main octave at the first C from the split point and
    // zone A starts two octaves below that.
    bool isPassingKey (int key) const;
    int mainOctaveStart (int zone) const;

    // The chord a key would play right now, for the display (passing = the passing-octave key)
    Chord chordForKey (int pitchClass, int zone, bool passing = false) const;

    void applySoundPreset (int zone, int index);
    void swapZones();

    // Key slot = pitch class, plus 12 for the passing octave (0..23)
    std::atomic<int> lastKeyPc[numZones] { -1, -1 };
    std::atomic<bool> keyHeld[numZones][24] {};
    // Zone of the most recent chord (either zone), so both zones can suggest a next chord
    std::atomic<int> lastZone { -1 };

private:
    struct Pending { double time; int note; float velocity; int sourceKey; int zone; };

    struct ZoneParams
    {
        std::atomic<float> *chordSet, *extensions, *octave, *key, *scale, *sound;
        std::atomic<float> *bell, *bark, *decay, *tone, *tremRate, *tremDepth, *chorus, *wobble, *age, *hiss, *reverb, *volume;
    };

    struct Zone
    {
        juce::Synthesiser synth;
        VoiceSettings voice;
        FxChain fx;
        FxSettings fxSettings;
        ChordSet user;            // chords pulled from a file
        ChordSet scaleSet;        // cached "Key & Scale" chords (audio thread only)
        int scaleKey = -1, scaleIndex = -1;
        std::array<int, 128> refs {};
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> buffer;
        ZoneParams p {};
    };

    float param (std::atomic<float>* p) const { return p->load(); }
    float param (const char* id) const { return apvts.getRawParameterValue (id)->load(); }
    Chord pickChord (int zone, int pc, bool forDisplay, bool passing = false) const;
    Chord resolveChord (int key, int zone, std::vector<int>* previousUpper, bool forDisplay) const;
    Chord resolveSlot (int pc, bool passing, int zone, std::vector<int>* previousUpper, bool forDisplay) const;
    void handleKeyOn (int key, float velocity, int samplePos, bool audition = false);
    void renderClicks (juce::AudioBuffer<float>& buffer, int numSamples);
    void playbackOff (int samplePos);
    void handleKeyOff (int key, int samplePos);
    void emitDue (int numSamples);

    std::array<Zone, numZones> zones;
    std::array<juce::ValueTree, 2> compareSlots;
    int activeSlot = 0;
    juce::MidiBuffer midiOut;
    std::vector<ChordSet> library;

    // Recorder: 0 idle, 1 count-in, 2 recording
    std::atomic<int> recState { 0 };
    std::atomic<bool> recStartRequest { false };
    std::atomic<int> countInLeft { 0 };
    std::atomic<double> recBpm { 120.0 };
    double recordStart = 0.0;     // sample of bar 1 beat 1 of the take
    std::atomic<double> bpm { 120.0 };
    std::atomic<bool> hostBpmKnown { false };

    // Metronome click
    int clickLeft = 0, clickPos = 0;
    bool clickAccent = false;

    // Playback
    juce::SpinLock playLock;
    std::vector<RecEvent> playIncoming, playEvents;
    double playIncomingBpm = 120.0, playBpm = 120.0, playStart = 0.0;
    size_t playIndex = 0;
    std::atomic<bool> playRequest { false }, stopRequest { false }, playing { false };
    std::atomic<double> playPos { 0.0 };
    std::array<std::array<int, 128>, numZones> playHeld {};

    // Audition
    std::atomic<int> auditionRequest { -1 };
    int auditionKey = -1;
    double auditionLeft = 0.0;

    // Chords played (audio thread -> message thread), history and habits
    juce::AbstractFifo playedFifo { 256 };
    std::array<int, 256> playedBuffer {};
    std::vector<Played> history;
    std::map<juce::String, std::map<juce::String, int>> habits;
    juce::AbstractFifo recFifo { 8192 };
    std::array<RecEvent, 8192> recBuffer {};
    std::atomic<float> *splitParam = nullptr, *splitPointParam = nullptr;
    mutable juce::CriticalSection chordLock;

    std::vector<Pending> pending;
    std::array<std::vector<int>, 128> notesFromKey;
    std::array<int, 128> keyZone {};
    std::array<int, 128> keySlot = [] { std::array<int, 128> a; a.fill (-1); return a; }();
    std::vector<int> lastUpper; // shared by both zones, so moves between them stay smooth
    double blockStart = 0.0;
    bool strumUp = true;
    juce::Random rng;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoulKeysProcessor)
};
