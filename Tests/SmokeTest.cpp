// Checks the chord presets, every sound, extensions, and chord pulling from MIDI and audio.
#include "../Source/PluginProcessor.h"
#include "../Source/ChordExtractor.h"
#include "../Source/PresetFile.h"
#include "../Source/PluginEditor.h"
#include <thread>
#include <set>

namespace
{
    int failures = 0;
    // Lets the plugin's background timers run for a moment (parameters reach the undo history this way)
    void pump (int ms)
    {
        std::thread t ([ms] { juce::Thread::sleep (ms); juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); }); });
        juce::MessageManager::getInstance()->runDispatchLoop();
        t.join();
    }
    void check (bool ok, const juce::String& what, const juce::String& detail = {})
    {
        std::printf ("%s %s %s\n", ok ? "  ok  " : "  FAIL", what.toRawUTF8(), detail.toRawUTF8());
        if (! ok) ++failures;
    }
    void set (SoulKeysProcessor& p, const juce::String& id, float v)
    {
        auto* param = p.apvts.getParameter (id);
        param->setValueNotifyingHost (param->convertTo0to1 (v));
    }
    // Plays one key for `seconds`; returns peak level
    float play (SoulKeysProcessor& p, int key, float seconds, bool& finite)
    {
        juce::AudioBuffer<float> buf (2, 512);
        float peak = 0.0f;
        const int blocks = (int) (seconds * 48000.0 / 512.0);
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, key, 0.8f), 0);
            if (b == blocks - 1) midi.addEvent (juce::MidiMessage::noteOff (1, key), 0);
            p.processBlock (buf, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                {
                    const float v = buf.getSample (ch, i);
                    finite = finite && std::isfinite (v);
                    peak = std::max (peak, std::abs (v));
                }
        }
        return peak;
    }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    SoulKeysProcessor p;
    p.setRateAndBufferSizeDetails (48000.0, 512);
    p.prepareToPlay (48000.0, 512);

    // 1. Every preset gives 12 playable chords
    int badChords = 0, total = 0;
    juce::StringArray sample;
    for (int s = 0; s < ChordPresets::count(); ++s)
    {
        set (p, "chordSet", (float) s);
        for (int pc = 0; pc < 12; ++pc)
        {
            const auto c = p.chordForKey (pc, 0);
            ++total;
            const bool ok = c.notes.size() >= 4 && c.name.isNotEmpty()
                         && std::all_of (c.notes.begin(), c.notes.end(), [] (int n) { return n >= 24 && n <= 100; });
            if (! ok) ++badChords;
            if (s == 0) sample.add (ChordQ::noteName (pc) + "=" + c.name);
        }
    }
    check (ChordPresets::count() == 50, "50 chord presets", juce::String (ChordPresets::count()));
    check (badChords == 0, "every key of every preset plays a full chord", juce::String (total - badChords) + "/" + juce::String (total));
    std::printf ("        preset 1: %s\n", sample.joinIntoString (", ").toRawUTF8());

    // 2. Extensions switch
    set (p, "chordSet", 1.0f);
    for (auto [ext, label] : { std::pair { 1, "7th" }, { 2, "9th" }, { 3, "11th" } })
    {
        set (p, "extensions", (float) ext);
        const auto c = p.chordForKey (0, 0);
        const bool ok = (ext == 1 && (c.name.endsWith ("7") || c.name.contains ("7("))) || (ext == 2 && c.name.contains ("9")) || (ext == 3 && c.name.contains ("11"));
        check (ok, juce::String ("extensions ") + label, c.name);
    }
    set (p, "extensions", 0.0f);

    // 3. Every sound renders without blowing up or going silent
    set (p, "chordSet", 0.0f);
    for (size_t s = 0; s < soundPresets().size(); ++s)
    {
        p.applySoundPreset (0, (int) s);
        bool finite = true;
        const float peak = play (p, 60 + (int) s % 12, 1.0f, finite);
        play (p, 0, 0.6f, finite); // let it ring out
        check (finite && peak > 0.02f && peak < 3.0f, juce::String ("sound: ") + soundPresets()[s].name, "peak " + juce::String (peak, 3));
    }

    // 4. Chords from a MIDI file
    {
        juce::MidiMessageSequence seq;
        const std::vector<std::vector<int>> chords { { 48, 52, 55, 59 }, { 45, 52, 55, 60, 59 }, { 41, 53, 57, 60, 64 }, { 43, 53, 59, 62 } };
        double t = 0.0;
        for (auto& c : chords)
        {
            for (int n : c) { seq.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), t * 960); seq.addEvent (juce::MidiMessage::noteOff (1, n), (t + 1.9) * 960); }
            t += 2.0;
        }
        seq.addEvent (juce::MidiMessage::noteOn (10, 36, 1.0f), 0); // a drum hit to ignore
        seq.updateMatchedPairs();
        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (960);
        mf.addTrack (seq);
        auto r = ChordExtractor::fromMidi (mf, "test");
        juce::StringArray got;
        for (int i = 0; i < r.chordsFound; ++i) got.add (r.set.chords[(size_t) ChordPresets::whitePcs[(size_t) i]].name);
        check (r.chordsFound == 4 && got[0] == "Cmaj7" && got[3].startsWith ("G7"), "chords from MIDI", got.joinIntoString (", "));
    }

    // 5. Chords from audio (synthesised C, Am, F, G7 played two seconds each)
    {
        const double sr = 44100.0;
        const std::vector<std::vector<int>> chords { { 48, 60, 64, 67 }, { 45, 57, 60, 64 }, { 41, 53, 57, 60 }, { 43, 55, 59, 62, 65 } };
        juce::AudioBuffer<float> audio (1, (int) (sr * 8.0));
        audio.clear();
        for (size_t c = 0; c < chords.size(); ++c)
            for (int n : chords[c])
            {
                const double f = juce::MidiMessage::getMidiNoteInHertz (n);
                for (int i = 0; i < (int) (sr * 2.0); ++i)
                {
                    const double t = i / sr;
                    const float env = (float) std::exp (-t * 0.8);
                    float s = 0.0f;
                    for (int h = 1; h <= 4; ++h) s += (float) std::sin (juce::MathConstants<double>::twoPi * f * h * t) / (float) (h * h);
                    audio.addSample (0, (int) c * (int) (sr * 2.0) + i, 0.08f * env * s);
                }
            }
        auto r = ChordExtractor::fromAudio (audio, sr, "test");
        juce::StringArray got;
        std::vector<int> roots;
        for (int i = 0; i < std::min (r.chordsFound, 7); ++i)
        {
            const auto& c = r.set.chords[(size_t) ChordPresets::whitePcs[(size_t) i]];
            got.add (c.name);
            roots.push_back (c.root);
        }
        const bool ok = roots.size() >= 4 && roots[0] == 0 && roots[1] == 9 && roots[2] == 5 && roots[3] == 7;
        check (ok, "chords from audio (expect C, A, F, G roots)", got.joinIntoString (", "));
    }

    // 6. Chords pulled from a file survive save and reload
    {
        juce::MidiMessageSequence seq;
        for (int n : { 50, 53, 57, 60 }) { seq.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0); seq.addEvent (juce::MidiMessage::noteOff (1, n), 1900); }
        seq.updateMatchedPairs();
        juce::MidiFile mf; mf.setTicksPerQuarterNote (960); mf.addTrack (seq);
        p.setUserChords (0, ChordExtractor::fromMidi (mf, "save test").set);
        juce::MemoryBlock state;
        p.getStateInformation (state);
        SoulKeysProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        check (q.hasUserChords (0) && q.chordForKey (0, 0).name == p.chordForKey (0, 0).name, "file chords saved with the project", q.chordForKey (0, 0).name);
    }

    // 7. Key: move preset 1 (written in Eb) to C
    {
        SoulKeysProcessor k;
        set (k, "chordSet", 0.0f);
        set (k, "key", 1.0f); // index 1 = C
        check (k.chordForKey (0, 0).name == "Cmaj9", "key change moves the chord set", k.chordForKey (0, 0).name);
    }

    // 8. Key & Scale chords
    {
        SoulKeysProcessor k;
        set (k, "chordSet", (float) SoulKeysProcessor::scaleSlot);
        set (k, "key", 1.0f);   // C
        set (k, "scale", 0.0f); // Major
        juce::StringArray major;
        for (int pc : ChordPresets::whitePcs) major.add (k.chordForKey (pc, 0).name);
        check (major.joinIntoString (" ") == "Cmaj9 Dm9 Em7 Fmaj9 G9 Am9 Bm7(b5)", "C major scale chords", major.joinIntoString (" "));
        set (k, "key", 10.0f);  // A
        set (k, "scale", 1.0f); // Minor
        juce::StringArray minor;
        for (int pc : ChordPresets::whitePcs) minor.add (k.chordForKey (pc, 0).name);
        check (minor[0] == "Am9" && minor[3] == "Dm9", "A minor scale chords", minor.joinIntoString (" "));
        set (k, "extensions", 3.0f);
        check (k.chordForKey (0, 0).name == "Am11", "scale chords follow the 11th switch", k.chordForKey (0, 0).name);
    }

    // 9. Split mode: low keys use zone A, high keys zone B, same register, and both sound
    {
        SoulKeysProcessor k;
        k.setRateAndBufferSizeDetails (48000.0, 512);
        k.prepareToPlay (48000.0, 512);
        set (k, "split", 1.0f);
        set (k, "splitPoint", 60.0f);
        set (k, "chordSet", 0.0f);
        set (k, "chordSetB", 1.0f);
        check (k.zoneOf (48) == 0 && k.zoneOf (60) == 1 && k.zoneOf (72) == 1, "split point sends keys to the right zone");
        const auto a = k.chordForKey (0, 0), b = k.chordForKey (0, 1);
        check (a.name != b.name, "zones play different chord sets", a.name + " / " + b.name);
        k.applySoundPreset (1, 7); // zone B: tape piano
        bool finite = true;
        const float peakA = play (k, 48, 0.6f, finite);
        const float peakB = play (k, 72, 0.6f, finite);
        check (finite && peakA > 0.02f && peakB > 0.02f, "both zones make sound", juce::String (peakA, 3) + " / " + juce::String (peakB, 3));
        const auto before = k.chordForKey (0, 0).name;
        k.swapZones();
        check (k.chordForKey (0, 1).name == before, "swap A / B", k.chordForKey (0, 1).name);
        set (k, "split", 0.0f);
        check (k.zoneOf (72) == 0, "split off: every key uses zone A");
    }

    // 10. Chord names typed by hand
    {
        juce::StringArray got;
        for (auto n : { "Ebmaj9", "F#m11", "C13(b9)", "Bbm7b5", "G7sus", "Db6/9", "Am", "E7#9", "Gbmaj9#11", "Bb13sus4", "Fdim7", "C/E" })
            got.add (Voicing::parseName (n).name);
        check (got.joinIntoString (" ") == "Ebmaj9 Gbm11 C13(b9) Bbm7(b5) G7sus4 Db6/9 Am7 E7(#9) Gbmaj9(#11) Bb13sus4 Fdim7 Cadd9", "read chord names", got.joinIntoString (" "));
    }

    // 11. Bonus presets import, and a saved preset comes back identical
    {
        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile ("Bonus Presets");
        int ok = 0;
        juce::String errors;
        for (auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.soulkeys"))
        {
            ChordSet set; juce::String error;
            if (PresetFile::load (f, set, error)) ++ok; else errors << f.getFileName() << ": " << error << " ";
        }
        check (ok == 3, "bonus presets load", errors);

        // Preset Pack 2: all 50 load, every key gets a full chord, names don't clash with the factory presets
        int packOk = 0, fullKeys = 0;
        juce::String packErrors;
        std::set<juce::String> packNames;
        for (auto& f : juce::File::getCurrentWorkingDirectory().getChildFile ("Preset Pack 2").findChildFiles (juce::File::findFiles, false, "*.soulkeys"))
        {
            ChordSet set; juce::String error;
            if (! PresetFile::load (f, set, error)) { packErrors << f.getFileName() << ": " << error << "  "; continue; }
            ++packOk;
            packNames.insert (set.name);
            for (auto& c : set.chords) if (c.notes.size() >= 4 && c.root >= 0) ++fullKeys;
        }
        check (packOk == 50 && fullKeys == 600 && packNames.size() == 50, "preset pack 2: 50 presets, 600 full chords",
               juce::String (packOk) + " presets, " + juce::String (fullKeys) + " chords " + packErrors);

        SoulKeysProcessor k;
        const auto before = k.numChordSets();
        const auto importError = k.importPreset (folder.getChildFile ("Philly Rooftop.soulkeys"), 0);
        check (importError.isEmpty() && k.chordForKey (0, 0).name == "Dmaj9" && k.chordForKey (1, 0).name == "B13(b9)",
               "import a preset and play it", importError + " " + k.chordForKey (0, 0).name);

        set (k, "chordSet", 3.0f);
        set (k, "key", 1.0f); // move to C before saving
        const auto saveError = k.saveZoneAsPreset (0, "Smoke Test Preset");
        juce::StringArray names;
        for (int pc = 0; pc < 12; ++pc) names.add (k.chordForKey (pc, 0).name);
        check (saveError.isEmpty() && k.numChordSets() > before && k.chordSetName (0, juce::roundToInt (k.apvts.getRawParameterValue ("chordSet")->load())) == "My: Smoke Test Preset",
               "save chords as a new preset", saveError);
        ChordSet reread; juce::String error;
        PresetFile::load (PresetFile::folder().getChildFile ("Smoke Test Preset.soulkeys"), reread, error);
        juce::StringArray rereadNames;
        for (auto& c : reread.chords) rereadNames.add (c.name);
        check (rereadNames == names, "saved preset reads back the same", rereadNames[0]);
        PresetFile::folder().getChildFile ("Smoke Test Preset.soulkeys").deleteFile();
        PresetFile::folder().getChildFile ("Philly Rooftop.soulkeys").deleteFile();
    }

    // 12. Recorder captures the chords that were played
    {
        SoulKeysProcessor k;
        k.setRateAndBufferSizeDetails (48000.0, 512);
        k.prepareToPlay (48000.0, 512);
        set (k, "countIn", 0.0f);
        k.startRecording();
        bool finite = true;
        play (k, 60, 0.5f, finite);
        play (k, 62, 0.5f, finite);
        k.stopRecording();
        std::vector<SoulKeysProcessor::RecEvent> take;
        k.drainRecording (take);
        int ons = 0, offs = 0;
        for (auto& e : take) (e.on ? ons : offs)++;
        const int expected = (int) (k.chordForKey (0, 0, true).notes.size() + k.chordForKey (2, 0, true).notes.size()); // C4 and D4: passing octave
        check (ons == expected && offs == expected, "recorder captures every chord note", juce::String (ons) + " on / " + juce::String (offs) + " off");
    }

    // 13. Voicing styles and top note
    {
        SoulKeysProcessor k;
        auto span = [] (const Chord& c) { return c.notes.back() - c.notes.front(); };
        auto upperSpan = [] (const Chord& c) { std::vector<int> u; for (int n : c.notes) if (n >= 48) u.push_back (n); return u.empty() ? 0 : u.back() - u.front(); };
        const auto closeChord = k.chordForKey (2, 0); // Fm9
        set (k, "voicing", 2.0f);
        const auto drop2 = k.chordForKey (2, 0);
        set (k, "voicing", 1.0f);
        const auto open = k.chordForKey (2, 0);
        check (upperSpan (drop2) > upperSpan (closeChord) && span (open) >= span (drop2), "drop 2 and open spread the chord",
               juce::String (upperSpan (closeChord)) + " / " + juce::String (upperSpan (drop2)) + " / " + juce::String (span (open)));
        set (k, "voicing", 3.0f);
        const auto rootless = k.chordForKey (2, 0);
        const bool noRoot = std::none_of (rootless.notes.begin(), rootless.notes.end(), [] (int n) { return n % 12 == 5; }); // F
        check (noRoot && rootless.notes.front() >= 48, "rootless leaves out the root and bass", rootless.name);
        set (k, "voicing", 0.0f);
        bool topOk = true;
        juce::String tops;
        for (auto [degree, interval] : { std::pair { 2, 3 }, { 4, 10 }, { 5, 14 }, { 1, 0 } }) // Fm9: 3rd = Ab, 7th = Eb, 9th = G, root = F
        {
            set (k, "topNote", (float) degree);
            const auto c = k.chordForKey (2, 0);
            topOk = topOk && c.notes.back() % 12 == (5 + interval) % 12;
            tops << ChordQ::noteName (c.notes.back()) << " ";
        }
        check (topOk, "top note puts the chosen chord tone on top (Ab, Eb, G, F)", tops);
    }

    // 14. MIDI output
    {
        SoulKeysProcessor k;
        k.setRateAndBufferSizeDetails (48000.0, 512);
        k.prepareToPlay (48000.0, 512);
        set (k, "midiOut", 2.0f);  // MIDI only
        set (k, "strum", 0.0f);
        set (k, "humanize", 0.0f);
        set (k, "split", 1.0f);
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 50, 0.8f), 0);
        midi.addEvent (juce::MidiMessage::noteOn (1, 72, 0.8f), 0);
        k.processBlock (buf, midi);
        int ch1 = 0, ch2 = 0;
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if (m.isNoteOn()) (m.getChannel() == 1 ? ch1 : ch2)++;
        }
        const int expectA = (int) k.chordForKey (2, 0, true).notes.size(), expectB = (int) k.chordForKey (0, 1, true).notes.size(); // D3 / C5: passing octaves
        check (ch1 == expectA && ch2 == expectB && buf.getMagnitude (0, 512) < 1.0e-6f, "MIDI only: chords go out as MIDI, zone A ch 1, zone B ch 2, no sound",
               juce::String (ch1) + "+" + juce::String (ch2) + " notes");
        set (k, "midiOut", 0.0f);
        juce::MidiBuffer midi2;
        midi2.addEvent (juce::MidiMessage::noteOn (1, 52, 0.8f), 0);
        k.processBlock (buf, midi2);
        check (midi2.isEmpty(), "MIDI output off sends nothing");
    }

    // 14a. Two-octave layout: chords on the main octave, passing chords on the next
    {
        SoulKeysProcessor k;
        check (! k.isPassingKey (48) && ! k.isPassingKey (59) && k.isPassingKey (60) && k.isPassingKey (71) && ! k.isPassingKey (72) && k.isPassingKey (36),
               "C3-B3 chords, C4-B4 passing, repeating every two octaves");
        bool allLead = true;
        juce::String bad;
        for (int index = 0; index < ChordPresets::count(); ++index)
        {
            set (k, "chordSet", (float) index);
            for (int pc = 0; pc < 12; ++pc)
            {
                const auto main = k.chordForKey (pc, 0), passing = k.chordForKey (pc, 0, true);
                if (passing.notes.size() < 3 || passing.name == main.name) { allLead = false; bad << index << ":" << pc << " "; }
            }
        }
        check (allLead, "every built-in preset has a passing chord on every key", bad);
        set (k, "chordSet", 0.0f);
        const auto target = k.chordForKey (0, 0), lead = k.chordForKey (0, 0, true);
        const bool majorTarget = ChordQ::info (target.quality).family == ChordQ::major;
        check (! majorTarget || (lead.root == (target.root + 7) % 12 && ChordQ::info (lead.quality).family == ChordQ::dominant),
               "a major chord's passing chord is its V", target.name + " <- " + lead.name);

        // Key & Scale sets and saved presets get them too
        set (k, "chordSet", (float) SoulKeysProcessor::scaleSlot);
        check (k.chordForKey (0, 0, true).notes.size() >= 3, "Key & Scale chords have passing chords", k.chordForKey (0, 0, true).name);

        // Hand-picked passing chords in a preset file win over the automatic ones
        ChordSet ps;
        const juce::String json = R"({"name":"Passing test","white":["Dmaj9","Em9","F#m7","Gmaj9","A13","Bm9","C#m7b5"],"passing":[{"key":"C","chord":"Eb13"}]})";
        juce::String error;
        check (PresetFile::fromJson (json, ps, error) && ps.passing[0].name == "Eb13" && ps.passing[2].isEmpty(), "preset files can hand-pick passing chords", error);
        ChordSet back;
        PresetFile::fromJson (PresetFile::toJson (ps), back, error);
        check (back.passing[0].name == "Eb13", "passing chords survive saving", back.passing[0].name);
        auto saved = k.zoneChordsAsSet (0);
        check (! saved.passing[5].isEmpty(), "saving a zone as a preset writes its passing chords", saved.passing[5].name);

        // Split: zone B's main octave starts at the split, zone A's two octaves below
        set (k, "split", 1.0f);
        set (k, "splitPoint", 60.0f);
        check (! k.isPassingKey (60) && k.isPassingKey (72) && ! k.isPassingKey (36) && k.isPassingKey (48), "split zones each get chords + passing octaves");
    }

    // 14c. Next-chord suggestions show in every zone, even when the zones use different keys/scales
    {
        SoulKeysProcessor k;
        k.prepareToPlay (48000.0, 512);
        set (k, "split", 1.0f);
        set (k, "splitPoint", 60.0f);
        set (k, "suggest", 1.0f);
        set (k, SoulKeysProcessor::pid (0, "chordSet"), (float) SoulKeysProcessor::scaleSlot);
        set (k, SoulKeysProcessor::pid (1, "chordSet"), (float) SoulKeysProcessor::scaleSlot);
        set (k, SoulKeysProcessor::pid (1, "key"), 3.0f);    // zone B in Eb
        set (k, SoulKeysProcessor::pid (1, "scale"), 1.0f);  // ...and a different scale
        ChordMapView mapA (k, 0), mapB (k, 1);
        bool finite = true;
        play (k, 36 + 7, 0.3f, finite);  // a zone A chord (main octave, G key)
        mapA.refresh(); mapB.refresh();
        auto count = [] (const std::array<int, 12>& a) { return (int) std::count_if (a.begin(), a.end(), [] (int r) { return r > 0; }); };
        check (count (mapA.getSuggested()) > 0, "zone A suggests after a zone A chord");
        check (count (mapB.getSuggested()) > 0, "zone B suggests after a zone A chord in a different key and scale");
        play (k, 60 + 2, 0.3f, finite);  // now a zone B chord
        mapA.refresh(); mapB.refresh();
        check (count (mapA.getSuggested()) > 0 && count (mapB.getSuggested()) > 0, "both zones suggest after a zone B chord");
        set (k, "suggest", 0.0f);
        mapA.refresh(); mapB.refresh();
        check (count (mapA.getSuggested()) == 0 && count (mapB.getSuggested()) == 0, "suggestions switch off in every zone");
    }

    // 14b. Silence when nothing plays (no tape hiss leaking from an unused zone)
    {
        SoulKeysProcessor k;
        k.setRateAndBufferSizeDetails (48000.0, 512);
        k.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buf (2, 512);
        float peak = 0.0f;
        for (int b = 0; b < 300; ++b) { juce::MidiBuffer none; k.processBlock (buf, none); if (b > 20) peak = std::max (peak, buf.getMagnitude (0, 512)); }
        check (peak < 1.0e-4f, "silent when nothing is playing", juce::String (peak, 6));
    }

    // 15. Undo and compare
    {
        SoulKeysProcessor k;
        set (k, "chordSet", 7.0f);
        (void) k.apvts.copyState(); // copies parameter changes into the state, as the plugin's timer does
        k.undoManager.beginNewTransaction();
        set (k, "chordSet", 20.0f);
        (void) k.apvts.copyState(); // copies parameter changes into the state, as the plugin's timer does
        k.undoManager.beginNewTransaction();
        k.undoManager.undo();
        (void) k.apvts.copyState(); // copies parameter changes into the state, as the plugin's timer does
        check (juce::roundToInt (k.apvts.getRawParameterValue ("chordSet")->load()) == 7, "undo restores the previous setting");
        k.undoManager.redo();
        (void) k.apvts.copyState(); // copies parameter changes into the state, as the plugin's timer does
        check (juce::roundToInt (k.apvts.getRawParameterValue ("chordSet")->load()) == 20, "redo");

        k.switchCompare (1);
        set (k, "chordSet", 33.0f);
        k.switchCompare (0);
        const int one = juce::roundToInt (k.apvts.getRawParameterValue ("chordSet")->load());
        k.switchCompare (1);
        const int two = juce::roundToInt (k.apvts.getRawParameterValue ("chordSet")->load());
        check (one == 20 && two == 33, "compare 1 / 2 keeps two setups", juce::String (one) + " / " + juce::String (two));
    }

    // 16. Next-chord suggestions: after G7 the C chord should come first
    {
        std::array<Chord, 12> options;
        const char* names[] { "Cmaj9", "Db9", "Dm9", "Eb13", "Em7", "Fmaj9", "F#m7b5", "G13", "Abmaj7", "Am9", "Bb9", "Bm7b5" };
        for (int i = 0; i < 12; ++i) options[(size_t) i] = Voicing::parseName (names[i]);
        const auto scores = Suggest::score (Voicing::parseName ("G7"), options);
        const int best = (int) (std::max_element (scores.begin(), scores.end()) - scores.begin());
        check (best == 0, "suggestion after G7 is Cmaj9", options[(size_t) best].name);
    }

    // 17. Smarter suggestions: progressions, styles, Safe <-> Adventurous, habits, ranking
    {
        std::array<Chord, 12> options;
        const char* names[] { "Cmaj9", "Db9", "Dm9", "Eb13", "Em7", "Fmaj9", "F#m7b5", "G13", "Abmaj7", "Am9", "Bb9", "Bm7b5" };
        for (int i = 0; i < 12; ++i) options[(size_t) i] = Voicing::parseName (names[i]);
        auto best = [] (const std::array<float, 12>& sc) { return (int) (std::max_element (sc.begin(), sc.end()) - sc.begin()); };

        Suggest::Context ctx;
        ctx.history = { Voicing::parseName ("Cmaj9"), Voicing::parseName ("Am9") };   // I - vi ...
        check (best (Suggest::score (ctx, options)) == 2, "I-vi suggests the ii next", options[(size_t) best (Suggest::score (ctx, options))].name);
        ctx.history = { Voicing::parseName ("Dm9"), Voicing::parseName ("G13") };     // ii - V ...
        const auto iiV = Suggest::score (ctx, options);
        Suggest::Context single; single.history = { Voicing::parseName ("G13") };
        check (best (iiV) == 0 && iiV[0] - Suggest::score (single, options)[0] > 1.0f, "ii-V pushes hard towards the I", juce::String (iiV[0], 2));

        const auto r = Suggest::rank (iiV);
        int ranked = 0;
        for (int v : r) if (v > 0) ++ranked;
        check (r[0] == 1 && ranked == 3, "suggestions are ranked 1, 2, 3", juce::String (ranked));

        Suggest::Context a; a.history = { Voicing::parseName ("Fmaj9") };
        Suggest::Context b = a; b.style = Suggest::gospel;
        Suggest::Context c = a; c.style = Suggest::jazz;
        check (Suggest::score (a, options) != Suggest::score (b, options) && Suggest::score (b, options) != Suggest::score (c, options), "styles change the suggestions");

        Suggest::Context safe; safe.history = { Voicing::parseName ("G13") };
        Suggest::Context wild = safe; wild.adventure = 1.0f;
        check (Suggest::rank (Suggest::score (safe, options)) != Suggest::rank (Suggest::score (wild, options)), "Adventurous changes the picks",
               options[(size_t) best (Suggest::score (wild, options))].name);

        Suggest::Context learn; learn.history = { Voicing::parseName ("Cmaj9") };
        const auto before = Suggest::rank (Suggest::score (learn, options));
        std::map<juce::String, int> habits { { "Abmaj7", 4 } };
        learn.habits = &habits;
        const auto after = Suggest::rank (Suggest::score (learn, options));
        check (before[8] == 0 && after[8] > 0, "chords you keep playing next get suggested", juce::String (after[8]));

        // The processor keeps the history and learns habits from what you play
        SoulKeysProcessor k;
        k.prepareToPlay (48000.0, 512);
        bool finite = true;
        play (k, 48, 0.2f, finite);   // C
        play (k, 57, 0.2f, finite);   // A
        play (k, 48, 0.2f, finite);   // C
        play (k, 57, 0.2f, finite);   // A
        k.updateChordHistory();
        const auto aName = k.chordForKey (9, 0).name, cName = k.chordForKey (0, 0).name;
        const auto* h = k.habitsAfter (cName);
        check (k.chordHistory().size() == 3 && h != nullptr && h->count (aName) && h->at (aName) == 2, "learns which chord you play next",
               juce::String ((int) k.chordHistory().size()));
        k.forgetHabits();
        check (k.habitsAfter (cName) == nullptr, "forget habits");

        // Audition: you hear the chord, but it doesn't count as played
        const auto histBefore = k.chordHistory().size();
        const int lastBefore = k.lastKeyPc[0].load();
        k.audition (0, 2);
        juce::AudioBuffer<float> buf (2, 512);
        float peak = 0.0f;
        for (int i = 0; i < 20; ++i) { juce::MidiBuffer m; k.processBlock (buf, m); peak = std::max (peak, buf.getMagnitude (0, 512)); }
        k.updateChordHistory();
        check (peak > 0.01f && k.chordHistory().size() == histBefore && k.lastKeyPc[0].load() == lastBefore, "clicking a chord plays it without counting it",
               juce::String (peak, 3));
    }

    // 18. Recorder: tempo, count-in, metronome, quantize, playback
    {
        auto idle = [] (SoulKeysProcessor& p, double seconds, float& peak)
        {
            juce::AudioBuffer<float> buf (2, 512);
            for (int b = 0; b < (int) (seconds * 48000.0 / 512.0); ++b)
            {
                juce::MidiBuffer m;
                p.processBlock (buf, m);
                peak = std::max (peak, buf.getMagnitude (0, 512));
            }
        };
        SoulKeysProcessor k;
        k.setRateAndBufferSizeDetails (48000.0, 512);
        k.prepareToPlay (48000.0, 512);
        set (k, "tempo", 120.0f);
        check (std::abs (k.currentTempo() - 120.0) < 0.01, "no DAW tempo: uses the TEMPO setting", juce::String (k.currentTempo()));
        set (k, "syncTempo", 0.0f);
        set (k, "tempo", 100.0f);
        check (std::abs (k.currentTempo() - 100.0) < 0.01, "sync off: uses the TEMPO setting");
        set (k, "tempo", 120.0f);

        // Count-in on: 1 bar at 120 = 2 seconds of clicks; chords in it aren't recorded
        set (k, "countIn", 1.0f);
        set (k, "metronome", 1.0f);
        k.startRecording();
        float clickPeak = 0.0f;
        idle (k, 0.1, clickPeak);
        check (k.isCountingIn() && clickPeak > 0.05f, "count-in clicks before recording", juce::String (clickPeak, 3));
        bool finite = true;
        play (k, 60, 0.3f, finite);
        float p2 = 0.0f;
        idle (k, 1.7, p2);
        check (k.isRecording(), "recording starts after the count-in");
        play (k, 62, 0.4f, finite);
        k.stopRecording();
        std::vector<SoulKeysProcessor::RecEvent> take;
        k.drainRecording (take);
        double firstOn = 1.0e9;
        for (auto& e : take) if (e.on) firstOn = std::min (firstOn, e.time);
        check (! take.empty() && firstOn >= 0.0 && firstOn < 0.3 && k.takeTempo() == 120.0, "only chords after the count-in are recorded, from bar 1",
               juce::String (firstOn, 3) + " s");

        // Metronome off and no count-in: silence while recording nothing
        set (k, "metronome", 0.0f);
        set (k, "countIn", 0.0f);
        float quiet = 0.0f;
        idle (k, 1.0, quiet);   // let the chord ring out
        quiet = 0.0f;
        k.startRecording();
        idle (k, 0.6, quiet);
        k.stopRecording();
        check (quiet < 0.02f && clickPeak > 10.0f * quiet, "metronome off: no clicks", juce::String (quiet, 4));

        // Quantize: a chord 0.13 s in at 120 BPM snaps to the 8th note at 0.25 s; the strum is kept
        std::vector<TakeEvent> ev { { 0.13, 60, 0.8f, true, 0 }, { 0.15, 64, 0.8f, true, 0 }, { 0.60, 60, 0.0f, false, 0 }, { 0.62, 64, 0.0f, false, 0 } };
        auto q = Take::quantize (ev, 120.0, 2, 1.0f, 0.0f);
        check (std::abs (q[0].time - 0.25) < 1e-6 && std::abs (q[1].time - 0.27) < 1e-6 && std::abs (q[2].time - 0.72) < 1e-6,
               "quantize snaps chords to the grid and keeps the strum and length", juce::String (q[0].time, 3) + " " + juce::String (q[1].time, 3));
        q = Take::quantize (ev, 120.0, 2, 0.5f, 0.0f);
        check (std::abs (q[0].time - 0.19) < 1e-6, "quantize strength 50 % moves halfway", juce::String (q[0].time, 3));
        q = Take::quantize (ev, 120.0, 2, 1.0f, 1.0f);
        check (std::abs (q[0].time - (0.25 + 0.5 / 3.0 * 0.5)) < 1e-6, "swing delays the off-beat 8ths", juce::String (q[0].time, 3));
        q = Take::quantize (ev, 120.0, 0, 1.0f, 0.0f);
        check (std::abs (q[0].time - 0.13) < 1e-9, "quantize off keeps your timing");
        std::vector<TakeEvent> late { { 4.6, 60, 0.8f, true, 1 }, { 5.0, 60, 0.0f, false, 1 }, { 5.1, 62, 0.8f, true, 1 } };
        const auto prepared = Take::prepare (late, 120.0, 0, 1.0f, 0.0f);
        check (std::abs (prepared.front().time - 0.6) < 1e-6 && prepared.size() == 4 && ! prepared.back().on && prepared.back().zone == 1,
               "takes skip empty bars and close held notes", juce::String (prepared.front().time, 3));

        // Playback through the plugin's sound
        k.startPlayback (Take::prepare (take, 120.0, 2, 1.0f, 0.0f), 120.0);
        float playPeak = 0.0f;
        idle (k, 0.5, playPeak);
        check (k.isPlaying() && playPeak > 0.01f, "PLAY plays the take", juce::String (playPeak, 3));
        idle (k, 3.0, playPeak);
        check (! k.isPlaying(), "playback stops at the end of the take");
        k.startPlayback (Take::prepare (take, 120.0, 0, 1.0f, 0.0f), 120.0);
        idle (k, 0.1, playPeak);
        k.stopPlayback();
        idle (k, 0.05, playPeak);
        check (! k.isPlaying(), "STOP stops playback");
    }

    std::printf (failures == 0 ? "PASS\n" : "FAIL (%d)\n", failures);
    return failures == 0 ? 0 : 1;
}
