#include "Take.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <array>

namespace Take
{
    juce::StringArray gridNames() { return { "Off", "1/4", "1/8", "1/8 triplet", "1/16", "1/16 triplet", "1/32" }; }

    double gridBeats (int g)
    {
        switch (g)
        {
            case 1: return 1.0;
            case 2: return 0.5;
            case 3: return 1.0 / 3.0;
            case 4: return 0.25;
            case 5: return 1.0 / 6.0;
            case 6: return 0.125;
            default: return 0.0;
        }
    }

    bool isTriplet (int g) { return g == 3 || g == 5; }

    std::vector<TakeEvent> quantize (const std::vector<TakeEvent>& in, double bpm, int grid, float strength, float swing)
    {
        auto events = in;
        std::stable_sort (events.begin(), events.end(), [] (const TakeEvent& a, const TakeEvent& b) { return a.time < b.time; });
        const double step = gridBeats (grid);
        if (step <= 0.0 || bpm <= 0.0 || (strength <= 0.0f && swing <= 0.0f))
            return events;
        const double secPerBeat = 60.0 / bpm;
        const double clusterGap = 0.06;  // notes struck within 60 ms are one chord (a strum)

        std::array<std::deque<double>, 128> openShift;  // per note: shifts of its note-ons still held
        double clusterStart = -1.0e9, clusterShift = 0.0;
        for (auto& e : events)
        {
            const int n = juce::jlimit (0, 127, e.note);
            if (e.on)
            {
                if (e.time - clusterStart > clusterGap)
                {
                    clusterStart = e.time;
                    const double beats = e.time / secPerBeat;
                    const double idx = std::round (beats / step);
                    double target = idx * step;
                    if (! isTriplet (grid) && swing > 0.0f && ((long long) idx % 2 != 0))
                        target += (double) swing * step / 3.0;
                    clusterShift = (double) juce::jlimit (0.0f, 1.0f, strength) * (target - beats) * secPerBeat;
                    if (strength <= 0.0f && ! isTriplet (grid) && ((long long) idx % 2 != 0))
                        clusterShift = (double) swing * step / 3.0 * secPerBeat;  // swing alone, without snapping
                }
                e.time += clusterShift;
                openShift[(size_t) n].push_back (clusterShift);
            }
            else if (! openShift[(size_t) n].empty())
            {
                e.time += openShift[(size_t) n].front();
                openShift[(size_t) n].pop_front();
            }
        }
        std::stable_sort (events.begin(), events.end(), [] (const TakeEvent& a, const TakeEvent& b) { return a.time < b.time; });
        return events;
    }

    std::vector<TakeEvent> prepare (const std::vector<TakeEvent>& in, double bpm, int grid, float strength, float swing)
    {
        auto events = quantize (in, bpm, grid, strength, swing);
        double firstOn = -1.0;
        for (auto& e : events) if (e.on) { firstOn = e.time; break; }
        if (firstOn < 0.0 && std::none_of (events.begin(), events.end(), [] (const TakeEvent& e) { return e.on; }))
            return {};
        // Skip whole empty bars before the first note, so it starts promptly but stays on the bar grid
        const double barSecs = 4.0 * 60.0 / std::max (1.0, bpm);
        const double trim = firstOn > 0.0 ? std::floor (firstOn / barSecs) * barSecs : 0.0;
        std::vector<TakeEvent> out;
        std::array<int, 128> open {};
        std::array<double, 128> onTime {};
        std::array<int, 128> onZone {};
        double end = 0.0;
        for (auto e : events)
        {
            e.time = std::max (0.0, e.time - trim);
            const auto n = (size_t) juce::jlimit (0, 127, e.note);
            if (e.on) { ++open[n]; onTime[n] = e.time; onZone[n] = e.zone; }
            else
            {
                if (open[n] == 0) continue;  // an off without its on (key held when recording started)
                --open[n];
                e.time = std::max (e.time, onTime[n] + 0.02);
            }
            end = std::max (end, e.time);
            out.push_back (e);
        }
        for (int n = 0; n < 128; ++n) // close anything still held when recording stopped
            for (; open[(size_t) n] > 0; --open[(size_t) n])
                out.push_back ({ end + 0.25, n, 0.0f, false, onZone[(size_t) n] });
        std::stable_sort (out.begin(), out.end(), [] (const TakeEvent& a, const TakeEvent& b) { return a.time < b.time; });
        return out;
    }
}
