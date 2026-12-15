#include "MidiInput.h"
#include "Metrics.h"
#include "Neural.h"
#include <map>
#include "AudioAnalysisEngine.h"
#include "MidiGenerationEngine.h"
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"
#include <iostream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <chrono>
#include <cstdint>
#include <tuple>

namespace fs = std::filesystem;
namespace dataset {
constexpr int rate = 22050;
struct Cancelled {};
void check(const std::atomic<bool>& cancel) {
    if (cancel.load()) throw Cancelled{};
}
std::string json(const std::string &s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : s) {
        if (c=='"' || c=='\\') out << '\\' << c;
        else if (c<32) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c);
        else out << c;
    }
    return out.str()+'"';
}
std::ofstream output(const fs::path& path) {
    std::ofstream f;
    f.exceptions(std::ios::badbit|std::ios::failbit);
    f.open(path,std::ios::binary);
    f << std::setprecision(12);
    return f;
}
struct Reader {
    drwav wav{};
    explicit Reader(const fs::path &path) {
#ifdef _WIN32
        auto ok = drwav_init_file_w(&wav,path.c_str(),nullptr);
#else
        auto ok = drwav_init_file(&wav,path.c_str(),nullptr);
#endif
        if (!ok) throw std::runtime_error("Invalid WAV");
    }
    ~Reader(){drwav_uninit(&wav);}
};
struct Score {
    Metrics metrics;
    uint64_t tp=0,fp=0,fn=0,evaluated=0;
    void add(const Score &other) {
        metrics.merge(other.metrics);
        tp+=other.tp; fp+=other.fp; fn+=other.fn; evaluated+=other.evaluated;
    }
};
enum Mode { Fast, High, AI, Hybrid, ModeCount };
struct Comparison {
    std::string group;
    std::array<Score,ModeCount> scores{};
    bool attempted=false;
    std::string failure;
};
struct Stats : Score {
    std::vector<Comparison> comparisons;
    void record(Comparison row) {
        add(row.scores[High]);
        comparisons.push_back(std::move(row));
    }
    uint64_t wav=0,midi=0,pairs=0,duplicates=0,errors=0,silent=0,fullScale=0,notes=0;
    uint64_t samples=0,ignored=0,groups[3]{};
    double seconds=0;
};
std::string scanWav(const fs::path& path, Stats& stats, std::atomic<bool>& cancel) {
    Reader reader(path);
    auto &w=reader.wav;
    if (!w.channels || w.channels>64 || !w.sampleRate || !w.totalPCMFrameCount)
        throw std::runtime_error("Empty or unsupported WAV");
    std::vector<float> buf(4096*w.channels);
    uint64_t frames=0;
    double peak=0,power=0;
    while (auto n=drwav_read_pcm_frames_f32(&w,4096,buf.data())) {
        check(cancel);
        for (size_t i=0;i<n*w.channels;++i) {
            double x=buf[i];
            if (!std::isfinite(x)) throw std::runtime_error("Non-finite WAV sample");
            power+=x*x;
            peak=std::max(peak,std::abs(x));
        }
        frames+=n;
    }
    if (frames!=w.totalPCMFrameCount) throw std::runtime_error("Incomplete WAV");
    double sec=double(frames)/w.sampleRate;
    ++stats.wav; stats.seconds+=sec;
    stats.silent+=peak<.00001; stats.fullScale+=peak>=.9999;
    std::ostringstream line;
    line<<std::setprecision(12)<<",\"seconds\":"<<sec<<",\"rate\":"<<w.sampleRate
        <<",\"channels\":"<<w.channels<<",\"peak\":"<<peak<<",\"rms\":"<<sqrt(power/frames/w.channels);
    return line.str();
}
// Group variants and velocity-only edits of the same timed score.
std::string scoreId(Song &song) {
    std::sort(song.notes.begin(),song.notes.end(),[](auto a,auto b){
        return std::tie(a.start,a.pitch,a.end,a.velocity)<std::tie(b.start,b.pitch,b.end,b.velocity);
    });
    uint64_t h=14695981039346656037ULL;
    for (auto n:song.notes) {
        for(auto v:{std::llround(n.start*rate),std::llround(n.end*rate),(long long)n.pitch}) {
            h^=uint64_t(v); h*=1099511628211ULL;
        }
    }
    std::ostringstream key;
    key<<std::hex<<std::setw(16)<<std::setfill('0')<<h;
    return key.str();
}
// Stream a mono PCM file in fixed-size blocks. The reference uses the same
// rounded sample boundaries as the oscillator, including leading rests.
void synth(const Song &s,int timbre,const fs::path &path,std::atomic<bool>& cancel,Audio *audio) {
    const int frames=int(std::llround(s.length*rate));
    auto out=output(path);
    auto putLE=[&](uint32_t x,int count){while(count--){out.put(char(x&255)); x>>=8;}};
    out<<"RIFF";putLE(36+frames*2,4);out<<"WAVEfmt ";putLE(16,4);
    putLE(1,2);putLE(1,2);putLE(rate,4);putLE(rate*2,4);putLE(2,2);putLE(16,2);
    out<<"data"; putLE(frames*2,4);
    if(audio){audio->rate=rate;audio->stereo.resize(size_t(frames)*2);}
    struct Voice {int a,b; double omega,gain;};
    std::vector<Voice> active;
    size_t i=0;
    for(int base=0;base<frames;base+=4096) {
        check(cancel);
        const int stop=std::min(base+4096,frames);
        double mix[4096]{};
        while(i<s.notes.size() && std::llround(s.notes[i].start*rate)<stop) {
            auto n=s.notes[i++];
            active.push_back({int(std::llround(n.start*rate)),int(std::llround(n.end*rate)),
                2*dsp::pi*440*std::exp2((n.pitch-69)/12.)/rate,n.velocity/127.});
        }
        if(active.size()>4096) throw std::runtime_error("Too many concurrent events");
        for(auto v:active) {
            if(v.omega>=dsp::pi) throw std::runtime_error("Pitch above Nyquist");
            for(int j=std::max(base,v.a);j<std::min(stop,v.b);++j) {
                double t=(j-v.a)/double(rate), x=(j-v.a)*v.omega;
                double env=std::min({1.,t*250.,(v.b-j)/(.009*rate)});
                double y=sin(x);
                if (timbre && 2*v.omega<dsp::pi) y+=.35*sin(2*x);
                if (timbre==2 && 3*v.omega<dsp::pi) y+=.26*sin(3*x);
                if(timbre==1) env*=.12+.88*exp(-4*t);
                mix[j-base]+=y*env*v.gain;
            }
        }
        active.erase(std::remove_if(active.begin(),active.end(),[&](auto v){return v.b<=stop;}),active.end());
        for(int j=base;j<stop;++j) {
            int pcm=int(std::lround(32767*std::tanh(.22*mix[j-base])));
            putLE(uint16_t(pcm),2);
            if(audio) audio->stereo[j*2]=audio->stereo[j*2+1]=pcm/32768.f;
        }
    }
    out.close();
}
// Compare pitch-class sets at the centre of each 80 ms frame. No chord
// labels or accuracy claims for unrelated real recordings.
void measureNotes(const Project &p,const Song &s,Score &stats,std::atomic<bool>& cancel) {
    check(cancel);
    const auto blocks=render(p);
    const auto bass=p.separateBass?renderLead(p,true):std::vector<LeadNote>{};
    Attacks reference,detected;
    for(const auto &n:s.notes)reference.add(n.start,n.pitch);
    const Block *previous=nullptr;
    for(const auto &block:blocks) {
        for(int n:block.notes) {
            if(p.neural && previous && previous->end==block.start &&
               std::binary_search(previous->notes.begin(),previous->notes.end(),n))continue;
            detected.add(block.start,n);
        }
        previous=&block;
    }
    stats.metrics.timing(reference,detected);
    size_t i=0,k=0,j=0;
    std::vector<Note> held;
    for(double t=.04;t<s.length;t+=.08) {
        check(cancel);
        while(i<s.notes.size() && s.notes[i].start<=t) held.push_back(s.notes[i++]);
        held.erase(std::remove_if(held.begin(),held.end(),[&](auto n){return n.end<=t;}),held.end());
        while(k<blocks.size() && blocks[k].end<=t) ++k;
        while(j<bass.size() && bass[j].end<=t) ++j;
        Pitches truth,guess;
        for(auto n:held)truth.insert(n.pitch);
        int low=-1;
        if(k<blocks.size() && blocks[k].start<=t) {
            for(int n:blocks[k].notes)guess.insert(n);
            low=p.neural?guess.low():blocks[k].low;
        }
        if(p.separateBass)low=j<bass.size() && bass[j].start<=t?bass[j].pitch:-1;
        stats.metrics.frame(truth,guess,low);
        stats.tp+=(truth.classes & guess.classes).count();
        stats.fp+=(guess.classes & ~truth.classes).count();
        stats.fn+=(truth.classes & ~guess.classes).count();
    }
    ++stats.evaluated;
}
void evaluate(const Audio &a,const Song &s,Stats &stats,std::atomic<bool>& cancel,
              int selection,const std::string &group) {
    Comparison row;
    row.group=group;
    auto dspMode=[&](Mode mode,const Project *notes=nullptr){
        auto result=dsp::analyse(a,mode!=Fast,cancel,nullptr,notes);
        result.bass=true;
        measureNotes(result,s,row.scores[mode],cancel);
    };
    dspMode(High);
    if(selection==2) {
        dspMode(Fast);
        check(cancel);
        row.attempted=true;
        try {
            std::atomic<int> progress{0};
            // Reuse the exact transcription, including note boundaries, in Hybrid.
            const auto notes=neural::analyse(a,neural::installed(),cancel,progress);
            check(cancel);
            if(!notes.neural)throw std::runtime_error("Missing neural result");
            measureNotes(notes,s,row.scores[AI],cancel);
            dspMode(Hybrid,&notes);
        } catch(const std::exception &) {
            check(cancel);
            const auto paths=neural::installed();
            std::error_code ec;
            if(!fs::is_regular_file(paths.model,ec))row.failure="modelo_ausente";
            else if(!fs::is_regular_file(paths.library,ec))row.failure="runtime_ausente";
            else row.failure=row.scores[AI].evaluated?"fusion_hybrid":"motor_neuronal";
        }
    }
    check(cancel);
    stats.record(std::move(row));
}

void ratio(std::ostream &o,double num,double den) {
    if(den>0)o<<num/den;else o<<"null";
}
void comparisonReport(std::ostream &o,const Stats &s) {
    const char *names[]={"fast","high_accuracy","ai_notes","hybrid"};
    std::map<std::string,unsigned> failures;
    unsigned complete=0,attempts=0;
    for(const auto &row:s.comparisons) {
        attempts+=row.attempted;
        if(!row.failure.empty())++failures[row.failure];
        if(row.scores[Hybrid].evaluated)++complete;
    }
    o<<",\n  \"intentos_ia\": "<<attempts<<", \"pares_comparables\": "<<complete
     <<", \"fallos_evaluacion\": {";
    bool first=true;
    for(auto &entry:failures){
        if(!first)o<<',';
        o<<json(entry.first)<<':'<<entry.second;first=false;
    }
    o<<"},\n  \"modos\": {";
    for(int m=0;m<ModeCount;++m) {
        Score total;
        // For paired comparisons, each composition gets one vote, regardless
        // of its duration or number of variants. Exclude incomplete rows.
        std::map<std::string,std::pair<double,unsigned>> groups;
        for(const auto &row:s.comparisons) {
            const auto &v=row.scores[m];
            total.add(v);
            const auto den=2*v.tp+v.fp+v.fn;
            if(!row.scores[Hybrid].evaluated || !den)continue;
            auto &g=groups[row.group];g.first+=2.*v.tp/den;++g.second;
        }
        double sum=0;
        for(const auto &g:groups)sum+=g.second.first/g.second.second;
        if(m)o<<',';
        o<<"\n    "<<json(names[m])<<": {\"evaluados\":"<<total.evaluated
         <<",\"tp\":"<<total.tp<<",\"fp\":"<<total.fp<<",\"fn\":"<<total.fn<<",\"precision\":";
        ratio(o,total.tp,total.tp+total.fp);
        o<<",\"sensibilidad\":";ratio(o,total.tp,total.tp+total.fn);
        o<<",\"f1\":";ratio(o,2.*total.tp,2*total.tp+total.fp+total.fn);
        o<<",\"composiciones_comparables\":"<<groups.size()<<",\"f1_pareado_por_composicion\":";
        ratio(o,sum,groups.size());
        total.metrics.write(o);
        o<<'}';
    }
    o<<"\n  }";
}
// At 120 BPM and 11025 PPQ one MIDI tick equals one audio sample.
void reference(const Song &s,const fs::path& dir) {
    auto csv=output(dir/"notes.csv");
    csv<<"start_sample,end_sample,pitch,velocity\n";
    struct Edge { unsigned tick; int key,vel; };
    std::vector<Edge> edges;
    for (auto n:s.notes) {
        auto a=unsigned(std::llround(n.start*rate)),b=unsigned(std::llround(n.end*rate));
        if (b<=a) throw std::runtime_error("Note shorter than one sample");
        edges.push_back({a,n.pitch,n.velocity});edges.push_back({b,n.pitch,0});
        csv<<a<<','<<b<<','<<n.pitch<<','<<n.velocity<<'\n';
    }
    csv.close();
    std::stable_sort(edges.begin(),edges.end(),[](auto a,auto b){
        return a.tick!=b.tick ? a.tick<b.tick : (!a.vel && b.vel);
    });
    Bytes track{0,255,81,3,7,161,32};
    unsigned last=0;
    for (auto e:edges) {
        delta(track,e.tick-last); last=e.tick;
        track.push_back(e.vel?144:128);track.push_back(e.key);track.push_back(e.vel);
    }
    delta(track,unsigned(std::llround(s.length*rate))-last);
    track.insert(track.end(),{255,47,0});
    Bytes bytes{'M','T','h','d',0,0,0,6,0,0,0,1};
    put(bytes,rate/2,2);
    bytes.insert(bytes.end(),{'M','T','r','k'});put(bytes,unsigned(track.size()),4);
    bytes.insert(bytes.end(),track.begin(),track.end());
    if(!saveMidi(dir/"reference.mid",bytes))throw std::runtime_error("MIDI write failed");
}
using Log=std::function<void(std::wstring)>;
void account(Stats &s,const Song &song,const std::string &split) {
    ++s.midi;
    s.notes+=song.notes.size();
    s.samples+=std::llround(song.length*rate);
    ++s.groups[split=="train"?0:split=="validation"?1:2];
}

bool appleSidecar(const fs::path &path,bool midi) {
    auto name=path.filename().u8string();
    if(name.size()<=2 || name.compare(0,2,"._")!=0)return false;
    char bytes[4]{};
    std::ifstream in(path,std::ios::binary);
    if(!in)return false;
    in.read(bytes,4);
    std::string header(bytes,size_t(in.gcount()));
    if(header==std::string("\x00\x05\x16\x07",4))return true;
    if(midi ? header=="MThd" : header=="RIFF" || header=="RF64" || header=="riff" || header=="RIFX")return false;
    return fs::is_regular_file(path.parent_path()/fs::u8path(name.substr(2)));
}

std::string manifestRow(const std::string &split,const std::string &id,int variant) {
    auto prefix=split+"/"+id+"/";
    return "{\"wav\":"+json(prefix+std::to_string(variant)+".wav")+
           ",\"midi\":"+json(prefix+"reference.mid")+",\"split\":"+json(split)+",\"score\":"+json(id)+"}";
}

// Accept only the layout emitted by this manager. Never open arbitrary paths from JSON.
void reusePairs(const fs::path &base,int eval,Stats &stats,std::ostream &inventory,
                std::atomic<bool>& cancel,const Log &log) {
    std::ifstream rows(base/"pares.jsonl",std::ios::binary);
    if(!rows)throw std::runtime_error("Missing manifest");
    std::unordered_set<std::string> seen, counted;
    Song song;
    std::string line, cached;
    size_t index=0;
    while(std::getline(rows,line)) {
        ++index;
        check(cancel);
        if(!line.empty() && line.back()=='\r')line.pop_back();
        try {
            auto start=line.find('/');
            if(start==std::string::npos || start<9 || line.size()<start+20)
                throw std::runtime_error("Invalid manifest row");
            auto split=line.substr(8,start-8), id=line.substr(start+1,16);
            int v=line[start+18]-'0';
            if((split!="train" && split!="test" && split!="validation") ||
               id.find_first_not_of("0123456789abcdef")!=std::string::npos ||
               v<0 || v>2 || line!=manifestRow(split,id,v))
                throw std::runtime_error("Invalid pair path or format");
            auto group=split+"/"+id;
            if(!seen.insert(group+char('0'+v)).second)
                throw std::runtime_error("Repeated pair");
            auto dir=base/split/id, ref=dir/"reference.mid", wav=dir/(std::to_string(v)+".wav");
            if(fs::is_symlink(base/split)||fs::is_symlink(dir)||fs::is_symlink(ref)||fs::is_symlink(wav))
                throw std::runtime_error("Unexpected symlink");
            if(cached!=group) {
                song=readMidi(ref);
                cached=group;
            }
            Reader input(wav);
            auto &w=input.wav;
            if(w.sampleRate!=rate || w.channels!=1 || w.bitsPerSample!=16 ||
               w.totalPCMFrameCount!=uint64_t(std::llround(song.length*rate)) ||
               fs::file_size(wav)!=44+2*w.totalPCMFrameCount)
                throw std::runtime_error("WAV format or duration mismatch");
            if(counted.insert(group).second)account(stats,song,split);
            log(L"Par "+std::to_wstring(index)+L"   Evaluados "+std::to_wstring(stats.evaluated));
            if(eval && song.length>=.5 && song.length<=600) {
                Audio a;
                a.rate=rate;
                a.stereo.resize(2*w.totalPCMFrameCount);
                float mono[4096];
                size_t pos=0;
                while(auto n=drwav_read_pcm_frames_f32(&w,4096,mono)){
                    check(cancel);
                    for(size_t i=0;i<n;++i){
                        a.stereo[pos++]=mono[i]; a.stereo[pos++]=mono[i];
                    }
                }
                if(pos!=a.stereo.size())throw std::runtime_error("Incomplete WAV");
                evaluate(a,song,stats,cancel,eval,group);
            }
            ++stats.pairs;
            inventory<<line<<'\n';
        } catch(const std::exception &e) {
            ++stats.errors;
            inventory<<"{\"row\":"<<index<<",\"error\":"<<json(e.what())<<"}\n";
        }
    }
    if(!index || rows.bad()){
        ++stats.errors;
        inventory<<"{\"error\":\"Empty or unreadable manifest\"}\n";
    }
}

void summary(const fs::path& root,const Stats &s,bool stopped) {
    auto report=output(root/"resumen.json");
    report<<"{\n  \"version\": \"1.1.0\", \"cancelado\": "<<(stopped?"true":"false")
          <<",\n  \"wav\": "<<s.wav<<", \"segundos_wav\": "<<s.seconds<<", \"silenciosos\": "<<s.silent
          <<", \"pico_maximo\": "<<s.fullScale<<",\n  \"midi_unicos\": "<<s.midi
          <<", \"duplicados\": "<<s.duplicates<<", \"notas\": "<<s.notes
          <<",\n  \"pares\": "<<s.pairs<<", \"errores\": "<<s.errors
          <<", \"evaluados_dsp_high\": "<<s.evaluated<<",\n  \"tp\": "<<s.tp<<", \"fp\": "<<s.fp
          <<", \"fn\": "<<s.fn<<", \"f1_clases_de_altura\": ";
    auto den=2*s.tp+s.fp+s.fn;
    if(den) report<<2.*s.tp/den; else report<<"null";
    report<<",\n  \"auxiliares_omitidos\": "<<s.ignored<<", \"segundos_midi\": "<<double(s.samples)/rate
          <<", \"bytes_wav_por_variante\": "<<2*s.samples+44*s.midi
          <<",\n  \"composiciones\": {\"train\":"<<s.groups[0]<<",\"validation\":"<<s.groups[1]<<",\"test\":"<<s.groups[2]<<"}";
    report<<",\n  \"precision\": ";
    if(s.tp+s.fp)report<<double(s.tp)/(s.tp+s.fp);else report<<"null";
    report<<", \"sensibilidad\": ";
    if(s.tp+s.fn)report<<double(s.tp)/(s.tp+s.fn);else report<<"null";
    comparisonReport(report,s);
    report<<"\n}\n";report.close();
}
int run(fs::path wav,fs::path midi,fs::path outputDir,int variants,int eval,std::atomic<bool>& cancel,Log log) {
    if(eval<0 || eval>2)return 1;
    const bool reuse=variants==4;
    if(reuse) {
        wav.clear();
        if(midi.empty() || !fs::is_regular_file(midi/"pares.jsonl")){
            log(L"Elige en MIDI la carpeta que contiene pares.jsonl.");return 1;
        }
    }
    if((wav.empty()&&midi.empty())||outputDir.empty()||variants<0||variants>4||
       (!wav.empty()&&!fs::is_directory(wav))||(!midi.empty()&&!fs::is_directory(midi))) {
        log(L"Revisa las carpetas seleccionadas.");return 1;
    }
    fs::create_directories(outputDir);
    auto root=outputDir/("CE-Dataset-"+std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count()));
    if(!fs::create_directory(root))throw std::runtime_error("Output busy");
    output(root/".ce-dataset").close();
    auto inventory=output(root/"inventario.jsonl");
    std::ofstream manifest;
    if(!reuse)manifest=output(root/"pares.jsonl");
    Stats stats;
    std::unordered_set<std::string> seen;
    auto scan=[&](fs::path folder,bool isMidi){
        if(folder.empty())return;
        if(fs::exists(folder/".ce-dataset"))throw std::runtime_error("Generated input");
        for (fs::recursive_directory_iterator it(folder),end;it!=end;++it) {
            check(cancel);
            const auto &path=it->path();
            if(it->is_symlink()){it.disable_recursion_pending();continue;}
            if(it->is_directory()){
                if(fs::exists(path/".ce-dataset") || it.depth()>=64)it.disable_recursion_pending();
                continue;
            }
            if(!it->is_regular_file())continue;
            auto ext=path.extension().u8string();
            for(auto &c:ext) if(c>='A'&&c<='Z')c+='a'-'A';
            if(isMidi ? ext!=".mid" && ext!=".midi" : ext!=".wav")continue;
            if(appleSidecar(path,isMidi)){++stats.ignored;continue;}
            auto progress=L"WAV "+std::to_wstring(stats.wav)+L"   MIDI "+std::to_wstring(stats.midi)+L"   Pares "+std::to_wstring(stats.pairs);
#ifdef _WIN32
            progress+=L"   "+path.filename().wstring();
#endif
            log(progress);
            const auto key=json(path.u8string());
            fs::path temp;
            try {
                if(!isMidi) {
                    auto info=scanWav(path,stats,cancel);
                    inventory<<"{\"file\":"<<key<<info<<"}\n";
                    continue;
                }
                auto song=readMidi(path);
                auto id=scoreId(song);
                if(!seen.insert(id).second) {
                    ++stats.duplicates;inventory<<"{\"file\":"<<key<<",\"duplicate\":"<<json(id)<<"}\n";continue;
                }
                const auto bucket=std::stoul(id.substr(0,4),nullptr,16)%10;
                std::string split=bucket==0?"test":bucket==1?"validation":"train";
                account(stats,song,split);
                inventory<<"{\"file\":"<<key<<",\"score\":"<<json(id)<<",\"split\":"<<json(split)
                         <<",\"notes\":"<<song.notes.size()<<",\"seconds\":"<<song.length<<",\"initial_bpm\":"<<song.bpm<<"}\n";
                if(!variants)continue;
                const auto rel=fs::path(split)/id;
                if(fs::space(root).available<64000000ULL+uint64_t(variants*song.length*rate*2+song.notes.size()*70))
                    throw std::runtime_error("Insufficient disk space");
                auto staging=root/(id+".partial");
                if(!fs::create_directory(staging))throw std::runtime_error("Output conflict");
                temp=staging;
                reference(song,temp);
                Stats local;
                for(int v=0;v<variants;++v) {
                    Audio audio;
                    const bool measure=eval && song.length<=600 && song.length>=.5;
                    synth(song,v,temp/(std::to_string(v)+".wav"),cancel,measure?&audio:nullptr);
                    if(measure)evaluate(audio,song,local,cancel,eval,rel.generic_u8string());
                }
                check(cancel);
                fs::create_directories(root/split);
                fs::rename(temp,root/rel);
                temp.clear();
                stats.pairs+=variants;
                for(auto &row:local.comparisons)stats.record(std::move(row));
                for(int v=0;v<variants;++v)
                    manifest<<manifestRow(split,id,v)<<'\n';
            } catch (const std::exception &e) {
                ++stats.errors;
                inventory<<"{\"file\":"<<key<<",\"error\":"<<json(e.what())<<"}\n";
            } catch (Cancelled &) {
                if(!temp.empty())fs::remove_all(temp);
                throw;
            }
            if(!temp.empty())fs::remove_all(temp);
        }
    };
    bool stopped=false;
    try {
        if(reuse)reusePairs(midi,eval,stats,inventory,cancel,log);
        else {scan(wav,false);scan(midi,true);}
    } catch(Cancelled&){stopped=true;}
    inventory.close();if(manifest.is_open())manifest.close();summary(root,stats,stopped);
    const auto failures=std::count_if(stats.comparisons.begin(),stats.comparisons.end(),[](auto &row){return !row.failure.empty();});
    log(std::wstring(L"WAV ")+std::to_wstring(stats.wav)+L"   MIDI "+std::to_wstring(stats.midi)+
        L"   Pares "+std::to_wstring(stats.pairs)+L"   Errores "+std::to_wstring(stats.errors)+L"   Fallos IA "+std::to_wstring(failures));
    return stopped?2:failures || stats.errors || (!stats.wav&&!stats.midi)?1:0;
}
} // namespace dataset

int runDataset(fs::path wav,fs::path midi,fs::path dir,int variants,int eval,std::atomic<bool>& cancel,dataset::Log log){
    try { return dataset::run(wav,midi,dir,variants,eval,cancel,log); }
    catch (...) {log(L"Error de lectura o escritura. Comprueba permisos, espacio y rutas.");return 1;}
}
#ifdef _WIN32
#include "Window.h"
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int){
    int argc=0;
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(!argv)return 1;
    if(argc==1){LocalFree(argv);return launchWindow();}
    std::atomic<bool> cancel{false};
    int status=argc==6 && wcslen(argv[4])==1 && argv[4][0]>=L'0' && argv[4][0]<=L'4' &&
        (wcscmp(argv[5],L"0")==0 || wcscmp(argv[5],L"1")==0 || wcscmp(argv[5],L"2")==0) ? runDataset(argv[1],argv[2],argv[3],_wtoi(argv[4]),_wtoi(argv[5]),cancel,[](auto){}):1;
    LocalFree(argv);return status;
}
#else
int main(int argc,char **argv){
    std::atomic<bool> cancel{false};
    return argc==6?runDataset(argv[1],argv[2],argv[3],std::atoi(argv[4]),std::atoi(argv[5]),cancel,[](auto s){std::wcerr<<s<<L'\n';}):1;
}
#endif
