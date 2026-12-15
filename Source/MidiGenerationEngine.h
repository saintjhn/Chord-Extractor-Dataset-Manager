#pragma once
#include "Model.h"
#include <fstream>
struct Block {
    double start, end;
    Notes notes;
    int low;
};
inline double tempo(const Project &p) { return p.bpm > 0 ? p.bpm : 120; }
// Upper-voice estimate. Join sustained pitches before rejecting short transients.
inline std::vector<LeadNote> upperVoice(const Project &raw) {
    std::vector<LeadNote> result;
    for (auto &frame:raw.chords) {
        if(frame.custom.empty()) continue;
        int n=frame.custom.back();
        if(n<48 || n>100) continue;
        if(!result.empty() && result.back().pitch==n && frame.start-result.back().end<.035)
            result.back().end=frame.end;
        else result.push_back({frame.start,frame.end,n});
    }
    result.erase(std::remove_if(result.begin(),result.end(),[](auto n){return n.end-n.start<.07;}),result.end());
    return result;
}
inline std::vector<LeadNote> renderLead(const Project &p, bool bass = false) {
    std::vector<LeadNote> out;
    double unit=p.grid?240./tempo(p)/p.grid:0;
    auto snap=[&](double t){return std::clamp((unit?p.offset+round((t-p.offset)/unit)*unit:t)+p.monitor.shift*.001,0.,p.length);};
    for(auto n : (bass ? p.bassLine : p.melody)){
        n.start=snap(n.start); n.end=snap(n.end);
        n.pitch=std::clamp(n.pitch+p.transpose+12*(p.octave-4),0,127);
        if(n.end>n.start) out.push_back(n);
    }
    return out;
}
inline std::vector<Block> render(const Project &p) {
    std::vector<Block> blocks;
    Notes previous;
    double unit = p.grid ? 240. / tempo(p) / p.grid : 0;
    auto snap = [&](double t) { return (unit ? p.offset + round((t - p.offset) / unit) * unit : t) + p.monitor.shift*.001; };
    for (auto &c : p.chords) {

        double start = std::max(0., snap(c.start)), end = std::min(p.length, snap(c.end));
        if (end <= start)
            continue;
        if (p.neural || (p.hybrid && c.root < 0 && !c.custom.empty())) {
            Notes notes = c.custom;
            for (auto &n : notes) n = std::clamp(n + p.transpose + 12*(p.octave-4), 0, 127);
            std::sort(notes.begin(), notes.end());
            notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
            blocks.push_back({start, end, std::move(notes), -1});
            continue;
        }
        if (c.root < 0) {
            if (p.bass && !p.separateBass && c.bass >= 0)
                blocks.push_back({start, end, {}, std::clamp((p.octave - 1) * 12 + c.bass + p.transpose, 0, 127)});
            continue;
        }
        int root = (p.octave + 1) * 12 + c.root;
        Notes notes;
        for (int n : types[c.type].intervals) {
            if (p.simple && notes.size() == 3)
                break;
            notes.push_back(root + n);
        }
        int bass = c.bass < 0 ? c.root : c.bass;
        if (p.invert && bass != c.root) {
            notes.erase(
                std::remove_if(notes.begin(), notes.end(), [&](int m) { return m % 12 == bass; }),
                notes.end());
            notes.insert(notes.begin(), root - (c.root - bass + 12) % 12);
        }
        if (p.lead && !previous.empty()) {
            Notes best = notes;
            double cost = 1e9;
            for (size_t j = 0; j < notes.size(); j++) {
                for (int delta = -24; delta <= 12; delta += 12) {
                    double d = .3 * abs(notes.front() + delta - root);
                    for (size_t k = 0; k < notes.size(); k++)
                        d += abs(notes[k] + delta - previous[std::min(k, previous.size() - 1)]);
                    if (d < cost) {
                        best = notes;
                        for (int &m : best)
                            m += delta;
                        cost = d;
                    }
                }
                int next = notes.front() + 12;
                notes.erase(notes.begin());
                notes.push_back(next);
                std::sort(notes.begin(), notes.end());
            }
            notes = best;
        }
        if (!c.custom.empty())
            notes = c.custom;
        previous = notes;
        for (int &n : notes)
            n = std::clamp(n + p.transpose, 0, 127);
        std::sort(notes.begin(), notes.end());
        notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
        blocks.push_back({start, end, notes,
                          p.bass && !p.separateBass ? std::clamp((p.octave - 1) * 12 + bass + p.transpose, 0, 127) : -1});
    }
    return blocks;
}
using Bytes = std::vector<unsigned char>;
inline void put(Bytes &b, unsigned v, int count) {
    while (count--)
        b.push_back((v >> (8 * count)) & 255);
}
inline void delta(Bytes &b, unsigned t) {
    unsigned char bytes[5];
    int n = 0;
    bytes[n++] = t & 127;
    while ((t >>= 7) != 0)
        bytes[n++] = (t & 127) | 128;
    while (n)
        b.push_back(bytes[--n]);
}
inline Bytes midi(const Project &p, double host) {
    const bool bassTrack = p.bass && !p.neural;
    bool leadTrack=p.includeMelody && !p.melody.empty();
    int count=int(p.includeHarmony)+int(bassTrack)+int(leadTrack);
    if(!count) return {};
    bool multi=count>1;
    Bytes out = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, (unsigned char)(multi ? 1 : 0), 0, (unsigned char)(multi ? count+1 : 1), 1, 224};
    const double stop = p.to > 0 ? std::min(p.to, p.length) : p.length;
    if (!(p.from >= 0 && stop > p.from)) return {};
    const bool useHost = (p.sync || p.lockSeconds) && std::isfinite(host) && host > 0;
    const double micros = std::round(60000000. / (useHost ? host : tempo(p)));
    if (!(micros >= 1 && micros <= 0xffffff)) return {};
    // Host uses source beats, FL uses the exact project tempo. For standalone
    // playback match the integer microseconds written into the tempo event.
    const double ticksPerSecond = useHost ? (p.sync ? tempo(p) : host) * 8. : 480000000. / micros;
    const double ticks = std::round((stop - p.from) * ticksPerSecond);
    if (!(ticks >= 1 && ticks <= 0x0fffffff)) return {}; // four-byte SMF delta
    const unsigned finish = unsigned(ticks);
    // Round absolute boundaries once. A clipped sub-tick note must never
    // extend the selection or push the following track events forward.
    auto tick = [&](double s) {
        return unsigned(std::round((std::clamp(s, p.from, stop) - p.from) * ticksPerSecond));
    };
    auto track = [&](Bytes b, unsigned last) {
        delta(b, finish > last ? finish - last : 0);
        b.insert(b.end(), {255, 47, 0});
        out.insert(out.end(), {'M', 'T', 'r', 'k'});
        put(out, unsigned(b.size()), 4);
        out.insert(out.end(), b.begin(), b.end());
    };
    Bytes meta = {0, 255, 81, 3};
    put(meta, unsigned(micros), 3);
    if (p.meter)
        meta.insert(meta.end(), {0, 255, 88, 4, (unsigned char)p.meter, 2, 24, 8});
    if (multi) track(meta, 0);
    bool hasNotes = false;
    auto blocks = render(p);
    for (int channel = 0; channel < 3; channel++) {
        if(!(channel==0?p.includeHarmony:channel==1?bassTrack:leadTrack)) continue;
        Bytes events = multi ? Bytes{} : meta;
        if(leadTrack || p.separateBass) {
            std::string name=channel==0?(p.neural?"Notes":"Chords"):channel==1?"Bass":"Melody";
            events.insert(events.end(),{0,255,3,(unsigned char)name.size()});
            events.insert(events.end(),name.begin(),name.end());
        }
        if(channel==2 || (channel==1 && p.separateBass)){
            unsigned last=0;
            for(auto n:renderLead(p,channel==1)){
                auto begin=std::max(last,tick(n.start)),end=tick(n.end);
                if(end<=begin)continue;
                delta(events,begin-last);
                events.insert(events.end(),{(unsigned char)(144+channel),(unsigned char)n.pitch,(unsigned char)p.velocity});
                delta(events,end-begin);
                events.insert(events.end(),{(unsigned char)(128+channel),(unsigned char)n.pitch,0});
                last=end; hasNotes=true;
            }
            track(events,last);
            continue;
        }
        unsigned last = 0;
        // Preserve sustained pitches across changes in other voices.
        if (p.neural || (p.hybrid && channel == 1)) {
            Notes held;
            unsigned previousEnd = 0;
            auto change = [&](unsigned now, const Notes &next) {
                for (int pass = 0; pass < 2; ++pass) {
                    const auto &other = pass ? held : next;
                    for (int n : (pass ? next : held)) {
                        if (std::binary_search(other.begin(), other.end(), n)) continue;
                        delta(events, now - last);
                        last = now;
                        events.push_back((pass ? 144 : 128) + channel);
                        events.push_back(n);
                        events.push_back(pass ? p.velocity : 0);
                        hasNotes = true;
                    }
                }
                held = next;
            };
            for (auto &b : blocks) {
                const unsigned start = std::max(previousEnd, tick(b.start)), end = tick(b.end);
                if (end <= start) continue;
                if (start > previousEnd) change(previousEnd, {});
                change(start, channel ? (b.low >= 0 ? Notes{b.low} : Notes{}) : b.notes);
                previousEnd = end;
            }
            change(previousEnd, {});
            track(events, last);
            continue;
        }
        for (auto &b : blocks) {
            const unsigned onset = std::max(last, tick(b.start)), release = tick(b.end);
            if (release <= onset)
                continue;
            auto notes = channel ? (b.low >= 0 ? Notes{b.low} : Notes{}) : b.notes;
            if (notes.empty()) continue;
            hasNotes = true;
            for (int off = 0; off < 2; off++) {
                unsigned now = off ? release : onset;
                for (int n : notes) {
                    delta(events, now - last);
                    last = now;
                    events.push_back((off ? 128 : 144) + channel);
                    events.push_back(n);
                    events.push_back(off ? 0 : p.velocity);
                }
            }
        }
        track(events, last);
    }
    if (!hasNotes) return {};
    return out;
}
inline bool saveMidi(const std::filesystem::path &path, const Bytes &bytes) {
    if (bytes.empty()) return false;
    std::ofstream file(path, std::ios::binary);
    file.write((const char *)bytes.data(), bytes.size());
    file.close();
    return bool(file);
}
inline bool saveMidi(const std::filesystem::path &path, const Project &p, double host) {
    return saveMidi(path, midi(p, host));
}
