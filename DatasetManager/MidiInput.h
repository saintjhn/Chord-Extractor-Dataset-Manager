#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

struct Note { double start, end; int pitch, velocity; };
struct Song { std::vector<Note> notes; double length=0, bpm=120; };

inline Song readMidi(const std::filesystem::path &path) {
    using Error = std::runtime_error;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) throw Error("Cannot open MIDI");
    const std::streamoff bytes=input.tellg();
    if (bytes < 14 || bytes > 32*1024*1024) throw Error("Invalid MIDI size (32 MiB limit)");
    std::vector<unsigned char> data(static_cast<size_t>(bytes));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(data.data()),bytes)) throw Error("MIDI read failed");
    size_t pos=0, limit=data.size();
    auto byte=[&]() -> unsigned {
        if (pos>=limit) throw Error("Truncated MIDI");
        return data[pos++];
    };
    auto read=[&](unsigned n) {
        unsigned result=0;
        while (n--) result=(result<<8)|byte();
        return result;
    };
    auto vlq=[&]() {
        unsigned result=0;
        for (int i=0;i<4;i++) {
            unsigned b=byte();
            result=(result<<7)|(b&127);
            if (!(b&128)) return result;
        }
        throw Error("Invalid MIDI variable length");
    };
    auto skip=[&](size_t n) {
        if (n>limit-pos) throw Error("Invalid MIDI field length");
        pos+=n;
    };
    if (read(4)!=0x4d546864) throw Error("Missing MThd");
    const auto header=read(4);
    if (header<6) throw Error("Short MIDI header");
    const auto format=read(2), tracks=read(2), ppq=read(2);
    if (format>1 || !tracks || tracks>1024 || (!format && tracks!=1))
        throw Error("Expected MIDI format 0 or 1 (1024 tracks maximum)");
    if (!ppq || (ppq&0x8000)) throw Error("Expected PPQ timing");
    skip(header-6);
    struct Event {
        uint64_t tick;
        int key; // -1 tempo, -2 end of track
        unsigned value;
    };
    std::vector<Event> events;
    unsigned count=0, notes=0;
    for (unsigned track=0;track<tracks;++track) {
        if (read(4)!=0x4d54726b) throw Error("Missing MTrk");
        auto size=read(4);
        if (size>data.size()-pos) throw Error("Truncated MIDI track");
        limit=pos+size;
        uint64_t tick=0;
        unsigned running=0;
        bool ended=false;
        while (pos<limit) {
            if (++count>2000000) throw Error("MIDI event limit exceeded");
            tick+=vlq();
            unsigned status=byte();
            if (status<128) {
                if (!running) throw Error("Missing MIDI running status");
                --pos;
                status=running;
            }
            running=status<240 ? status : 0;
            if (status==255) {
                auto type=byte(), len=vlq();
                if (type==0x51) {
                    if (len!=3) throw Error("Invalid tempo length");
                    auto us=read(3);
                    if (!us) throw Error("Invalid tempo");
                    events.push_back({tick,-1,us});
                } else if (type==0x2f) {
                    if (len || pos!=limit) throw Error("Invalid end of track");
                    ended=true;
                    events.push_back({tick,-2,0});
                } else skip(len);
            } else if (status==240 || status==247) {
                skip(vlq());
            } else {
                if (status>=240) throw Error("Invalid MIDI status");
                unsigned op=status>>4, channel=status&15;
                unsigned pitch=byte(), velocity=(op==12 || op==13) ? 0 : byte();
                if (pitch>127 || velocity>127) throw Error("Invalid MIDI data byte");
                if ((op==8 || op==9) && channel!=9) {
                    if (op==8) velocity=0;
                    if (velocity && ++notes>300000) throw Error("MIDI note limit exceeded");
                    events.push_back({tick,int(channel*128+pitch),velocity});
                }
            }
        }
        if (!ended) throw Error("Missing end of track");
        limit=data.size();
    }
    if (pos!=limit) throw Error("Unexpected data after MIDI tracks");
    if (!notes) throw Error("No melodic notes (channel 10 excluded)");
    std::stable_sort(events.begin(),events.end(),[](auto &a,auto &b){return a.tick<b.tick;});
    Song song;
    song.notes.reserve(notes);
    // FIFO matching preserves overlapping attacks on the same channel and key.
    std::vector<std::deque<size_t>> pending(16*128);
    unsigned tempo=500000;
    uint64_t last=0;
    long double microticks=0;
    for (const auto &event : events) {
        microticks+=(event.tick-last)*static_cast<long double>(tempo);
        last=event.tick;
        if (microticks>3600000000.L*ppq) throw Error("MIDI exceeds one hour");
        song.length=double(microticks/(1000000.L*ppq));
        if (event.key==-2) continue;
        if (event.key==-1) {
            tempo=event.value;
            if (!last) song.bpm=60000000./tempo;
            continue;
        }
        auto &q=pending[event.key];
        if (event.value) {
            q.push_back(song.notes.size());
            song.notes.push_back({song.length,-1,event.key%128,int(event.value)});
        } else if (!q.empty()) {
            song.notes[q.front()].end=song.length;
            q.pop_front();
        }
    }
    for (const auto &note : song.notes)
        if (note.end<=note.start) throw Error("Unterminated or zero-length MIDI note");
    return song;
}
