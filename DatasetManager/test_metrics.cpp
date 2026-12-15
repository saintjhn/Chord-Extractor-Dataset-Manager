#undef NDEBUG
#include "Metrics.h"
#include <cassert>
#include <sstream>
using namespace dataset;

int main() {
    Metrics m;
    Pitches chord,shifted,empty;
    for(int key:{36,60,64,67})chord.insert(key);
    for(int key:{48,60,64,67})shifted.insert(key);
    m.frame(chord,shifted,48);
    assert(m.chords.matched==1 && m.bass.matched==1 && !m.bassExact);
    assert(m.paired==4 && m.exact==3);
    m.frame(chord,chord,36);
    m.frame(empty,chord,36);
    m.frame(chord,empty,-1);
    assert(m.bass.reference==3 && m.bass.predicted==3 && m.bassExact==1);
    assert(m.chords.reference==3 && m.chords.predicted==3 && m.chords.matched==2);
    Pitches interval;
    interval.insert(60);interval.insert(67);
    m.frame(interval,interval,-1);
    assert(m.chords.reference==3 && interval.low()==-1);
    Attacks a,b;
    a.add(.1,60);a.add(.1,72);a.add(.5,60);a.add(1,60);
    b.add(.15,72);b.add(.17,60);b.add(.4,60);b.add(1.11,60);
    m.timing(a,b);
    assert(m.attacks.reference==3 && m.attacks.predicted==4 && m.attacks.matched==2);
    assert(std::abs(m.absolute-150)<1e-8 && std::abs(m.bias+50)<1e-8);
    Metrics all;
    std::ostringstream out;
    all.write(out);
    assert(out.str().find("\"desfase_medio_ms\":null")!=std::string::npos);
    all.merge(m);all.merge(m);
    assert(all.exact==18 && all.paired==20 && all.attacks.matched==4);
}
