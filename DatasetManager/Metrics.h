#pragma once
#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <ostream>
#include <vector>

namespace dataset {
struct Pitches {
    std::bitset<128> keys;
    std::bitset<12> classes;
    int lowest=-1;
    void insert(int pitch) {
        if(pitch<0 || pitch>127)return;
        keys.set(pitch);
        classes.set(pitch%12);
        if(lowest<0 || pitch<lowest)lowest=pitch;
    }
    int low() const { return lowest<=52 ? lowest : -1; }
};

struct Attacks {
    std::array<std::vector<double>,12> times;
    void add(double time,int pitch) {
        auto &v=times[pitch%12];
        if(v.empty() || time-v.back()>1e-7)v.push_back(time);
    }
};

struct Counts {
    uint64_t reference=0,predicted=0,matched=0;
    void merge(const Counts &o) {
        reference+=o.reference; predicted+=o.predicted; matched+=o.matched;
    }
    void write(std::ostream &o) const {
        o<<"{\"referencia\":"<<reference<<",\"predichos\":"<<predicted
         <<",\"aciertos\":"<<matched<<",\"f1\":";
        if(reference+predicted)o<<2.*matched/(reference+predicted);else o<<"null";
        o<<'}';
    }
};

struct Metrics {
    Counts chords,bass,attacks;
    uint64_t bassExact=0,paired=0,exact=0;
    double absolute=0,bias=0;

    void frame(const Pitches &ref,const Pitches &out,int bassPitch) {
        const int low=ref.low();
        bass.reference+=low>=0;
        bass.predicted+=bassPitch>=0;
        if(low>=0 && bassPitch>=0 && low%12==bassPitch%12) {
            ++bass.matched;
            bassExact+=low==bassPitch;
        }
        // Exact unordered pitch classes, independent of chord naming.
        chords.reference+=ref.classes.count()>=3;
        chords.predicted+=out.classes.count()>=3;
        chords.matched+=ref.classes.count()>=3 && ref.classes==out.classes;
        // Match identical pitches before pairing the remaining octaves.
        exact+=(ref.keys & out.keys).count();
        std::array<unsigned,12> a{},b{};
        for(int i=0;i<128;++i) {
            a[i%12]+=ref.keys[i]; b[i%12]+=out.keys[i];
        }
        for(int i=0;i<12;++i)paired+=std::min(a[i],b[i]);
    }

    void timing(const Attacks &ref,const Attacks &out) {
        // Chronological one-to-one pairing maximizes the number of matches
        // inside a fixed tolerance for each pitch class.
        for(int pc=0;pc<12;++pc) {
            auto &a=ref.times[pc]; auto &b=out.times[pc];
            attacks.reference+=a.size(); attacks.predicted+=b.size();
            size_t i=0,j=0;
            while(i<a.size() && j<b.size()) {
                double d=b[j]-a[i];
                if(d < -.100000001){++j;continue;}
                if(d >  .100000001){++i;continue;}
                absolute+=std::abs(d)*1000.;bias+=d*1000.;
                ++attacks.matched;++i;++j;
            }
        }
    }

    void merge(const Metrics &o) {
        chords.merge(o.chords);bass.merge(o.bass);attacks.merge(o.attacks);
        bassExact+=o.bassExact; paired+=o.paired; exact+=o.exact;
        absolute+=o.absolute; bias+=o.bias;
    }
    void write(std::ostream &o) const {
        o<<",\"acordes_conjunto_exacto\":";chords.write(o);
        o<<",\"bajo_minimo_hasta_midi_52\":";bass.write(o);
        o<<",\"bajo_octava_correcta\":"<<bassExact;
        o<<",\"octavas\":{\"comparadas\":"<<paired<<",\"errores\":"<<paired-exact
         <<",\"tasa_error\":";
        if(paired)o<<double(paired-exact)/paired;else o<<"null";
        o<<"},\"ataques_100ms\":";attacks.write(o);
        o<<",\"error_absoluto_ms\":";
        if(attacks.matched)o<<absolute/attacks.matched;else o<<"null";
        o<<",\"desfase_medio_ms\":";
        if(attacks.matched)o<<bias/attacks.matched;else o<<"null";
    }
};
}
