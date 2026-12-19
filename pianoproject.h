#pragma once
#include "pianokeysamples.h"
#include "pianosynth.h"
#include "pianomodel.h"
#include "pianofx.h"
#include "pianorack.h"
#include <fstream>
#include <filesystem>
#include <stdexcept>
#include <type_traits>
#include <string>

// Versioned project data, independent of Windows/audio/UI. PCM, sampled-piano
// libraries and SoundFonts are embedded once and shared by restored tracks.
namespace PianoProject
{
    constexpr uint32_t VERSION = 2, MAX_SECTIONS = 32, MAX_TRACKS = 64;
    constexpr uint64_t MAX_BYTES = 1024ull * 1024 * 1024;
    struct Event { double pos = 0; uint8_t on = 0, key = 0, vel = 0, layer = 0; };
    struct Patch
    {
        int engine = 1, voice = 0, preset = 1, teA = 50, teB = 50, koStart = 0;
        int release = 100, releaseVolume = 100, resonance = 20, volume = 100;
        int fxPreset = 0;
        int layerMode = 0, layerVoice = 6, layerVolume = 60, layerOctave = 0, splitKey = 60;
        uint32_t flags = 1; // release sounds, mute
        float koRate = 44100;
        PianoSynth::Lab lab;
        PianoFx::Params fx;
        PianoModel::Params model;
    };
    struct Track
    {
        Patch patch;
        PianoRack::Params inserts;
        std::shared_ptr<const PianoSampler::Library> piano;
        PianoKeySamples::Bank samples;
        std::shared_ptr<const std::vector<float>> ko;
        std::shared_ptr<const std::vector<uint8_t>> font;
    };
    struct Section
    {
        std::string name = "Loop 1";
        double length = 4;
        int repeats = 4;
        bool free = false;
        std::vector<Event> events;
        std::vector<Track> tracks;
    };
    struct Project
    {
        int bpm = 100, beatsPerBar = 4, master = 80, loopVolume = 100, active = 0;
        bool automatic = false;
        int loopBars = 1, quantize = 0, customBeats = 24, customTenths = 50;
        int drums = 0, drumPattern = 0, drumKit = 0, drumVolume = 70, metro = 0, metroVolume = 50, swing = 0;
        int fxPreset = 0;
        std::array<int,28> drumTone{};
        Track live;
        std::vector<Section> sections;
    };
    inline uint64_t Hash(uint64_t hash, const void* data, size_t count)
    { const auto* p = (const uint8_t*)data; while (count--) { hash ^= *p++; hash *= 1099511628211ull; } return hash; }
    struct Writer
    {
        std::ofstream stream; uint64_t hash = 1469598103934665603ull, bytes = 0;
        explicit Writer(const std::filesystem::path& p) : stream(p, std::ios::binary | std::ios::trunc) { if (!stream) throw std::runtime_error("cannot create project file"); }
        void Data(const void* p, size_t n)
        { if (n > MAX_BYTES - bytes) throw std::runtime_error("project exceeds 1 GB"); stream.write((const char*)p, n); if (!stream) throw std::runtime_error("project write failed"); bytes += n; hash = Hash(hash, p, n); }
        template<class T> void Pod(const T& value) { static_assert(std::is_trivially_copyable<T>::value, "plain data only"); Data(&value, sizeof(value)); }
        void String(const std::string& s) { uint32_t n = (uint32_t)s.size(); if (n > 128) throw std::runtime_error("name too long"); Pod(n); Data(s.data(), n); }
        void Finish() { stream.write((const char*)&hash, 8); stream.flush(); if (!stream) throw std::runtime_error("project flush failed"); }
    };
    struct Reader
    {
        std::ifstream stream; uint64_t hash = 1469598103934665603ull, left = 0; uint32_t version=VERSION;
        explicit Reader(const std::filesystem::path& p) : stream(p, std::ios::binary | std::ios::ate)
        { if (!stream) throw std::runtime_error("cannot open project"); auto n = stream.tellg(); if (n < 16 || (uint64_t)n > MAX_BYTES + 8) throw std::runtime_error("invalid project size"); left = (uint64_t)n - 8; stream.seekg(0); }
        void Data(void* p, size_t n)
        { if (n > left) throw std::runtime_error("truncated project"); stream.read((char*)p, n); if (!stream) throw std::runtime_error("project read failed"); left -= n; hash = Hash(hash, p, n); }
        template<class T> T Pod() { T value{}; Data(&value, sizeof(value)); return value; }
        uint32_t Count(uint32_t max) { auto n = Pod<uint32_t>(); if (n > max) throw std::runtime_error("project count out of range"); return n; }
        std::string String() { auto n = Count(128); std::string s(n, ' '); Data(s.data(), n); return s; }
        void Finish() { uint64_t expected = 0; if (left) throw std::runtime_error("unexpected project data"); stream.read((char*)&expected, 8); if (!stream || expected != hash) throw std::runtime_error("project checksum failed"); }
    };
    template<class T> inline int Id(std::vector<std::shared_ptr<const T>>& list, const std::shared_ptr<const T>& ptr)
    { if (!ptr) return -1; for (int i = 0; i < (int)list.size(); ++i) if (list[i] == ptr) return i; list.push_back(ptr); return (int)list.size() - 1; }
    struct Assets
    {
        std::vector<std::shared_ptr<const PianoSampler::Library>> libraries;
        std::vector<std::shared_ptr<const PianoSampler::Sample>> samples;
        std::vector<std::shared_ptr<const std::vector<float>>> ko;
        std::vector<std::shared_ptr<const std::vector<uint8_t>>> fonts;
        void Add(const Track& t)
        {
            Id(libraries, t.piano); Id(ko, t.ko); Id(fonts, t.font);
            Id(samples, t.samples.chromatic.sample);
            for (const auto& s : t.samples.keys) Id(samples, s.sample);
        }
    };
    inline void WriteSample(Writer& w, const PianoSampler::Sample& s)
    {
        w.Pod(s.key); w.Pod(s.vel); w.Pod(s.rate); w.Pod((uint32_t)s.release); w.Pod((uint32_t)s.frames);
        if (s.frames < 1 || s.data.size() != (size_t)s.frames * 2) throw std::runtime_error("invalid sample audio");
        w.Data(s.data.data(), s.data.size() * 2);
    }
    inline PianoSampler::Sample ReadSample(Reader& r)
    {
        PianoSampler::Sample s; s.key = r.Pod<int>(); s.vel = r.Pod<int>(); s.rate = r.Pod<int>();
        uint32_t release = r.Count(1), frames = r.Count(44100 * 180);
        if (s.key < 0 || s.key > 127 || s.vel < 1 || s.vel > 127 || s.rate < 8000 || s.rate > 192000 || !frames) throw std::runtime_error("invalid sample parameters");
        if ((uint64_t)frames * 4 > r.left) throw std::runtime_error("truncated sample");
        s.release = release != 0; s.frames = (int)frames; s.data.resize((size_t)frames * 2); r.Data(s.data.data(), s.data.size() * 2); return s;
    }
    template<class T> inline std::shared_ptr<const T> Ref(Reader& r, const std::vector<std::shared_ptr<const T>>& list)
    { int id = r.Pod<int>(); if (id == -1) return nullptr; if (id < 0 || id >= (int)list.size()) throw std::runtime_error("invalid asset reference"); return list[id]; }
    inline void WriteSlot(Writer& w, Assets& a, const PianoKeySamples::Slot& s)
    { w.Pod(Id(a.samples, s.sample)); w.Pod(s.pitch); w.Pod(s.volume); w.Pod(s.cutoff); w.Pod(s.drive); w.Pod((uint32_t)s.oneShot); w.Pod(s.startFrame); w.Pod(s.endFrame); }
    inline PianoKeySamples::Slot ReadSlot(Reader& r, Assets& a)
    {
        PianoKeySamples::Slot s; s.sample = Ref(r, a.samples); s.pitch = r.Pod<int>(); s.volume = r.Pod<int>(); s.cutoff = r.Pod<int>(); s.drive = r.Pod<int>(); s.oneShot = r.Count(1) != 0; s.startFrame = r.Pod<int>(); s.endFrame = r.Pod<int>();
        if (s.pitch < -48 || s.pitch > 48 || s.volume < 0 || s.volume > 200 || s.cutoff < 0 || s.cutoff > 100 || s.drive < 0 || s.drive > 100 || s.startFrame < 0 || s.endFrame < -1 ||
            (s.sample && (s.startFrame >= s.sample->frames || (s.endFrame != -1 && (s.endFrame <= s.startFrame || s.endFrame > s.sample->frames))))) throw std::runtime_error("invalid sample trim or settings");
        return s;
    }
    inline void WriteTrack(Writer& w, Assets& a, const Track& t)
    {
        w.Pod(t.patch); w.Pod(t.inserts); w.Pod(Id(a.libraries, t.piano)); w.Pod(Id(a.ko, t.ko)); w.Pod(Id(a.fonts, t.font));
        w.Pod((uint32_t)t.samples.enabled); w.Pod((uint32_t)t.samples.pitched); w.Pod(t.samples.root);
        WriteSlot(w, a, t.samples.chromatic); for (const auto& s : t.samples.keys) WriteSlot(w, a, s);
    }
    inline Track ReadTrack(Reader& r, Assets& a)
    {
        Track t; t.patch = r.Pod<Patch>(); const auto& p = t.patch;
        if(r.version>=2) { t.inserts=r.Pod<PianoRack::Params>(); if(!PianoRack::Valid(t.inserts)) throw std::runtime_error("invalid instrument rack"); }
        if (p.engine < 1 || p.engine > 6 || p.voice < 0 || p.voice >= PianoSynth::NUM_INSTRUMENTS + 5 || p.layerVoice < 0 || p.layerVoice >= PianoSynth::NUM_INSTRUMENTS + 5 ||
            p.layerMode < 0 || p.layerMode > 2 || p.volume < 0 || p.volume > 200 || p.preset < 1 || p.preset > 65536 || p.flags > 7 || !std::isfinite(p.koRate) || p.koRate < 8000 || p.koRate > 192000 ||
            p.model.model < 0 || p.model.model >= PianoModel::NUM_MODELS || *(const uint8_t*)&p.fx.on > 1) throw std::runtime_error("invalid track settings");
        t.piano = Ref(r, a.libraries); t.ko = Ref(r, a.ko); t.font = Ref(r, a.fonts);
        if ((p.engine == 2 && !t.font) || (p.engine == 4 && !t.piano)) throw std::runtime_error("project is missing an instrument asset");
        t.samples.enabled = r.Count(1) != 0; t.samples.pitched = r.Count(1) != 0; t.samples.root = r.Pod<int>();
        if (t.samples.root < 0 || t.samples.root > 127) throw std::runtime_error("invalid sample root");
        t.samples.chromatic = ReadSlot(r, a); for (auto& s : t.samples.keys) s = ReadSlot(r, a);
        return t;
    }
    inline void Save(const std::filesystem::path& path, const Project& p)
    {
        if (p.sections.empty() || p.sections.size() > MAX_SECTIONS) throw std::runtime_error("invalid loop count");
        Assets a; a.Add(p.live); for (const auto& s : p.sections) for (const auto& t : s.tracks) a.Add(t);
        if(a.libraries.size()>128||a.samples.size()>4096||a.ko.size()>2048||a.fonts.size()>128) throw std::runtime_error("too many distinct project assets");
        Writer w(path); uint64_t magic = 0x31544A52504F4C50ull; w.Pod(magic); w.Pod(VERSION); w.Pod((uint32_t)sizeof(Patch));
        w.Pod(p.bpm); w.Pod(p.beatsPerBar); w.Pod(p.master); w.Pod(p.loopVolume); w.Pod(p.active); w.Pod((uint32_t)p.automatic);
        w.Pod(p.loopBars); w.Pod(p.quantize); w.Pod(p.customBeats); w.Pod(p.customTenths);
        w.Pod(p.drums); w.Pod(p.drumPattern); w.Pod(p.drumKit); w.Pod(p.drumVolume); w.Pod(p.metro); w.Pod(p.metroVolume); w.Pod(p.swing);
        w.Pod(p.fxPreset); w.Data(p.drumTone.data(),sizeof(p.drumTone));
        w.Pod((uint32_t)a.libraries.size());
        for (const auto& lib : a.libraries) { w.Pod((uint32_t)lib->m_s.size()); for (const auto& s : lib->m_s) WriteSample(w, s); }
        w.Pod((uint32_t)a.samples.size()); for (const auto& s : a.samples) WriteSample(w, *s);
        w.Pod((uint32_t)a.ko.size()); for (const auto& k : a.ko) { w.Pod((uint32_t)k->size()); w.Data(k->data(), k->size() * 4); }
        w.Pod((uint32_t)a.fonts.size()); for (const auto& f : a.fonts) { w.Pod((uint32_t)f->size()); w.Data(f->data(), f->size()); }
        WriteTrack(w, a, p.live); w.Pod((uint32_t)p.sections.size());
        for (const auto& s : p.sections)
        {
            w.String(s.name); w.Pod(s.length); w.Pod(s.repeats); w.Pod((uint32_t)s.free); w.Pod((uint32_t)s.tracks.size());
            for (const auto& t : s.tracks) WriteTrack(w, a, t);
            w.Pod((uint32_t)s.events.size()); for (const auto& e : s.events) { w.Pod(e.pos); w.Pod(e.on); w.Pod(e.key); w.Pod(e.vel); w.Pod(e.layer); }
        }
        w.Finish();
    }
    inline Project Load(const std::filesystem::path& path)
    {
        Reader r(path); if(r.Pod<uint64_t>()!=0x31544A52504F4C50ull) throw std::runtime_error("unsupported project file");
        r.version=r.Pod<uint32_t>(); if(r.version<1||r.version>VERSION||r.Pod<uint32_t>()!=sizeof(Patch)) throw std::runtime_error("unsupported project version");
        Project p; p.bpm=r.Pod<int>(); p.beatsPerBar=r.Pod<int>(); p.master=r.Pod<int>(); p.loopVolume=r.Pod<int>(); p.active=r.Pod<int>(); p.automatic=r.Count(1)!=0;
        p.loopBars=r.Pod<int>(); p.quantize=r.Pod<int>(); p.customBeats=r.Pod<int>(); p.customTenths=r.Pod<int>();
        p.drums=r.Pod<int>(); p.drumPattern=r.Pod<int>(); p.drumKit=r.Pod<int>(); p.drumVolume=r.Pod<int>(); p.metro=r.Pod<int>(); p.metroVolume=r.Pod<int>(); p.swing=r.Pod<int>();
        p.fxPreset=r.Pod<int>(); r.Data(p.drumTone.data(),sizeof(p.drumTone));
        if (p.bpm<30 || p.bpm>300 || p.beatsPerBar<1 || p.beatsPerBar>12 || p.master<0 || p.master>200 || p.loopVolume<0 || p.loopVolume>200 || p.loopBars<0 || p.loopBars>6 || p.quantize<0 || p.quantize>2) throw std::runtime_error("invalid project tempo/settings");
        Assets a; uint32_t n=r.Count(128);
        for (uint32_t i=0;i<n;++i)
        {
            uint32_t count=r.Count(8192); std::vector<PianoSampler::Sample> s; s.reserve(count);
            for (uint32_t j=0;j<count;++j) s.push_back(ReadSample(r));
            PianoSampler::Sampler sampler; if (!sampler.Load(s)) throw std::runtime_error("empty sampled-piano library"); a.libraries.push_back(sampler.GetLibrary());
        }
        n=r.Count(4096); for (uint32_t i=0;i<n;++i) a.samples.push_back(std::make_shared<PianoSampler::Sample>(ReadSample(r)));
        n=r.Count(2048); for (uint32_t i=0;i<n;++i)
        {
            uint32_t count=r.Count(44100*180); if ((uint64_t)count*4>r.left) throw std::runtime_error("truncated K.O. audio");
            auto v=std::make_shared<std::vector<float>>(count); r.Data(v->data(), count*4);
            for (float x:*v) if (!std::isfinite(x) || fabsf(x)>16) throw std::runtime_error("invalid K.O. audio"); a.ko.push_back(v);
        }
        n=r.Count(128); for (uint32_t i=0;i<n;++i)
        { uint32_t count=r.Count(512*1024*1024); if (count>r.left) throw std::runtime_error("truncated SoundFont"); auto v=std::make_shared<std::vector<uint8_t>>(count); r.Data(v->data(),count); a.fonts.push_back(v); }
        p.live=ReadTrack(r,a); n=r.Count(MAX_SECTIONS); if (!n || p.active<0 || p.active>=(int)n) throw std::runtime_error("invalid active loop");
        for (uint32_t i=0;i<n;++i)
        {
            Section s; s.name=r.String(); s.length=r.Pod<double>(); s.repeats=r.Pod<int>(); s.free=r.Count(1)!=0;
            if (!std::isfinite(s.length) || s.length<0.1 || s.length>10000 || s.repeats<1 || s.repeats>128) throw std::runtime_error("invalid loop length/repeats");
            uint32_t count=r.Count(MAX_TRACKS); for(uint32_t j=0;j<count;++j) s.tracks.push_back(ReadTrack(r,a));
            count=r.Count(200000); for(uint32_t j=0;j<count;++j)
            { Event e; e.pos=r.Pod<double>(); e.on=r.Pod<uint8_t>(); e.key=r.Pod<uint8_t>(); e.vel=r.Pod<uint8_t>(); e.layer=r.Pod<uint8_t>();
              if(!std::isfinite(e.pos)||e.pos<0||e.pos>s.length||e.on>4||e.key>127||e.vel>127||e.layer>=s.tracks.size()) throw std::runtime_error("invalid loop event"); s.events.push_back(e); }
            p.sections.push_back(std::move(s));
        }
        r.Finish(); return p;
    }
}
