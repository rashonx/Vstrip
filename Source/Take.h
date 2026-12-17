#pragma once

#include <juce_core/juce_core.h>
#include <vector>

// A recorded take: the chord notes that actually played, with times in seconds from the start of recording
// (bar 1, beat 1 = time 0; notes hit just before the downbeat can be slightly negative).
struct TakeEvent
{
    double time = 0.0;
    int note = 60;
    float velocity = 0.8f;
    bool on = true;
    int zone = 0;
};

namespace Take
{
    juce::StringArray gridNames();          // "Off", "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32"
    double gridBeats (int gridIndex);       // length of one grid step in beats (0 for Off)
    bool isTriplet (int gridIndex);

    // Moves each chord (notes struck together, so the strum stays intact) towards the nearest grid line.
    // strength 0..1 (1 = exactly on the grid), swing 0..1 delays every second grid step (1 = full triplet swing).
    // Note-offs move with their note-on so note lengths are kept.
    std::vector<TakeEvent> quantize (const std::vector<TakeEvent>& events, double bpm, int grid, float strength, float swing);

    // Ready to play or export: quantized, sorted, empty bars before the first note removed (bar lines are kept),
    // nothing before time 0, and every note closed.
    std::vector<TakeEvent> prepare (const std::vector<TakeEvent>& events, double bpm, int grid, float strength, float swing);
}
