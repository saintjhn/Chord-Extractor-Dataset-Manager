#pragma once
#include "AudioFileLoader.h"
using Notes = std::vector<int>;
using Profile = std::array<double, 12>;
inline const char *names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
struct Quality {
    const char *name;
    Notes intervals;
};
inline const std::vector<Quality> types = {{"", {0, 4, 7}},
                                           {"m", {0, 3, 7}},
                                           {"dim", {0, 3, 6}},
                                           {"aug", {0, 4, 8}},
                                           {"7", {0, 4, 7, 10}},
                                           {"maj7", {0, 4, 7, 11}},
                                           {"m7", {0, 3, 7, 10}},
                                           {"6", {0, 4, 7, 9}},
                                           {"m6", {0, 3, 7, 9}},
                                           {"9", {0, 4, 7, 10, 14}},
                                           {"11", {0, 4, 7, 10, 14, 17}},
                                           {"13", {0, 4, 7, 10, 14, 17, 21}},
                                           {"sus2", {0, 2, 7}},
                                           {"sus4", {0, 5, 7}},
                                           {"add9", {0, 4, 7, 14}},
                                           {"m9", {0, 3, 7, 10, 14}},
                                           {"maj9", {0, 4, 7, 11, 14}},
                                           {"dim7", {0, 3, 6, 9}},
                                           {"m7(no5)", {0, 3, 10}},
                                           {"7(no5)", {0, 4, 10}}};
struct ChordBlock {
    double start = 0, end = 0;
    int root = -1, type = 0, bass = -1;
    double confidence = 0;
    Notes custom;
    std::string label() const {
        if (root < 0 && !custom.empty()) {
            std::string text;
            for (int n : custom) {
                if (!text.empty()) text += "+";
                text += names[n % 12];
            }
            return text;
        }
        if (root < 0)
            return bass < 0 ? "N" : std::string("N/") + names[bass];
        std::string s = std::string(names[root]) + types[type].name;
        if (bass >= 0 && bass != root)
            s += "/" + std::string(names[bass]);
        return s;
    }
};
struct Monitor {
    int level[4] = {100,100,100,75};
    int mute=0, solo=0, blend=50, shift=0;
    bool loop=false;
    double begin=0,end=0;
    double gain(int i) const {
        int bit=1<<i;
        return (mute&bit) || (solo && !(solo&bit)) ? 0. : .01*level[i];
    }
};
struct LeadNote { double start, end; int pitch; };
struct Project {
    std::vector<LeadNote> melody;
    // Empty can mean an intentional rest. Legacy projects use chord-derived bass.
    bool separateBass = false;
    std::vector<LeadNote> bassLine;
    bool includeHarmony=true, includeMelody=false;
    Monitor monitor;
    double length = 0, bpm = 0, offset = 0;
    int key = -1, meter = 0;
    std::vector<ChordBlock> chords;
    int velocity = 90, octave = 4, transpose = 0, grid = 0;
    bool invert = true, lead = false, simple = false, bass = false, sync = false;
    bool lockSeconds = true, neural = false, hybrid = false;
    double from = 0, to = 0;
};
