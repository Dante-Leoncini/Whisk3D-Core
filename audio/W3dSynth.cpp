// ============================================================================
//  W3dSynth.cpp -- los chips de sonido de las consolas, por software. Ver W3dSynth.h.
//
//  FORMATOS (JSON):
//
//  INSTRUMENTO (en "instruments" de una cancion o de un banco; todo es opcional menos "type"):
//    {"type": "pulse" | "triangle" | "saw" | "noise" | "fm" | "sample",
//     "volume": 1, "pan": 0,                        -1 izquierda .. 1 derecha
//     "attack": 0.002, "decay": 0, "sustain": 1, "release": 0.02,
//                                                   segundos; decay = constante de tiempo (exponencial) hasta sustain
//     "steps": 0,                                   volumen en escalones (16 = 4 bits, NES); 0 = continuo
//     "logSteps": false,                            escalones de 2 dB (el SN76489 de la Master System / Genesis)
//     "duty": 0.5, "pwm": 0, "pwmRate": 0,          pulso: ancho y su modulacion (C64)
//     "noise": "long" | "short" | "white" | "periodic",   NES largo / corto (metalico), SN76489 blanco / periodico
//     "vibrato": 0, "vibratoRate": 5.5, "vibratoDelay": 0,  semitonos, Hz, segundos
//     "sweep": 0,                                   semitonos por segundo (negativo cae: el bombo de la NES)
//     "transpose": 0, "note": "C4",                 "note" FIJA la nota (una bateria: la pista dice cuando)
//     "oneShot": false,                             suena entera aunque la nota se suelte antes (un golpe de bateria)
//     "cutoff": 0, "resonance": 0, "cutoffEnv": 0,  filtro pasa-bajos con resonancia (SID): Hz (0 = sin),
//                                                   0..1, y cuantas octavas lo abre la envolvente
//     FM (YM2612): "algorithm": 0..7, "feedback": 0..7, "dac9": true, "ladder": 2,
//       "ops": [ {"mul":1, "dt":0, "tl":0, "ar":31, "d1r":0, "d1l":0, "d2r":0, "rr":15, "ks":0} x 4 ]
//                (en el orden de los algoritmos: alg 0 = op1 -> op2 -> op3 -> op4; los portadores suenan)
//     SAMPLE: "file": "bombo.wav" (relativo al JSON), "root": "C4", "loop": false,
//       "bits": 0 (8 = el DAC de la Genesis o el Amiga), "rate": 0 (Hz: retenido a esa frecuencia, 13000 = lo-fi)}
//
//  CANCION (.w3dsong):
//    {"name": "titulo", "bpm": 120, "beats": 64, "loopBeat": 0, "gain": 1,
//     "instruments": { "melodia": {...}, ... },
//     "tracks": [ {"name": "melodia", "instrument": "melodia", "volume": 0.3, "pan": 0, "transpose": 0,
//                  "reverb": 0, "echo": {"delay": 0.5, "level": 0.35, "feedback": 0.5, "repeats": 3},
//                  "notes": [ [pulso, nota, duracion, intensidad], ... ] } ] }
//    pulso y duracion en PULSOS (negras); nota como "E5" o numero MIDI; intensidad 0..1 (opcional, 1).
//    "echo" = el eco de los compositores de consola: la pista se repite atrasada y mas baja con sus mismas voces.
//
//  BANCO (.w3dbank): {"name": "genesis", "instruments": { ... }}. Al tocar una cancion con un banco, cada pista
//  busca su instrumento en el banco como "<cancion>.<instrumento>", despues "<instrumento>", y si no esta usa el de
//  la cancion: la misma cancion suena con otro chip.
// ============================================================================
#include "W3dSynth.h"
#include "W3dAudio.h"
#include "W3dAudioBackend.h"
#include "base/w3dlog.h"
#include "io/w3dFilesystem.h"
#include "io/JsonW3d.h"
#include <vector>
#include <map>
#include <string>
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

namespace w3dEngine {

// el nombre de una nota -> MIDI (vale tambien sin el modulo de audio: lo usan las herramientas)
float W3dNoteNumber(const char* name) {
    if (!name || !*name) return -1.0f;
    const char c = name[0];
    if ((c >= '0' && c <= '9') || c == '-' || c == '.') return (float)atof(name);
    static const int base[7] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
    const char u = (c >= 'a' && c <= 'g') ? (char)(c - 32) : c;
    if (u < 'A' || u > 'G') return -1.0f;
    int n = base[u - 'A'];
    const char* p = name + 1;
    while (*p == '#' || *p == 'b') { n += (*p == '#') ? 1 : -1; p++; }
    if (!*p) return -1.0f;
    const int oct = atoi(p);
    return (float)(12 * (oct + 1) + n);
}

#ifdef W3D_ENABLE_AUDIO

// ---------------------------------------------------------------------------
//  EL INSTRUMENTO
// ---------------------------------------------------------------------------
enum { CH_PULSE = 0, CH_TRIANGLE, CH_SAW, CH_NOISE, CH_FM, CH_SAMPLE };
enum { NOISE_LONG = 0, NOISE_SHORT, NOISE_WHITE, NOISE_PERIODIC };

struct FmOp { int mul, dt, tl, ar, d1r, d1l, d2r, rr, ks; };

struct Instrument {
    int type;
    float volume, pan;
    float attack, decay, sustain, release;
    int steps; bool logSteps;
    float duty, pwm, pwmRate;
    int noise;
    float vib, vibRate, vibDelay, sweep, transpose, fixedNote;
    float cutoff, resonance, cutoffEnv;
    int algorithm, feedback; bool dac9; int ladder;
    FmOp op[4];
    W3dSound* sample; float root; bool sampleLoop; int bits; int rate;
    bool oneShot;
    Instrument() : type(CH_PULSE), volume(1.0f), pan(0.0f), attack(0.002f), decay(0.0f), sustain(1.0f),
                   release(0.02f), steps(0), logSteps(false), duty(0.5f), pwm(0.0f), pwmRate(0.0f),
                   noise(NOISE_LONG), vib(0.0f), vibRate(5.5f), vibDelay(0.0f), sweep(0.0f), transpose(0.0f),
                   fixedNote(-1.0f), cutoff(0.0f), resonance(0.0f), cutoffEnv(0.0f), algorithm(7), feedback(0),
                   dac9(true), ladder(2), sample(0), root(60.0f), sampleLoop(false), bits(0), rate(0),
                   oneShot(false) {
        for (int i = 0; i < 4; i++) {
            FmOp& o = op[i];
            o.mul = 1; o.dt = 0; o.tl = (i == 0) ? 0 : 127; o.ar = 31; o.d1r = 0; o.d1l = 0; o.d2r = 0; o.rr = 15; o.ks = 0;
        }
    }
    ~Instrument() { if (sample) W3dSoundFree(sample); }
};

typedef std::map<std::string, Instrument*> InstrumentMap;

static void FreeInstruments(InstrumentMap& m) {
    for (InstrumentMap::iterator it = m.begin(); it != m.end(); ++it) delete it->second;
    m.clear();
}

static int Clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }

// una nota de una fila JSON (numero o nombre)
static float RowNote(JVal* row, size_t i, float def) {
    if (JRowIsNum(row, i)) return JRowNum(row, i, def);
    if (row->nums.empty() && i < row->list.size() && row->list[i] && row->list[i]->type == 2) {
        const float n = W3dNoteNumber(row->list[i]->str.c_str());
        return n < 0.0f ? def : n;
    }
    return def;
}
static float FieldNote(JVal* o, const char* k, float def) {
    std::map<std::string, JVal*>::iterator it = o->obj.find(k);
    if (it == o->obj.end()) return def;
    if (it->second->type == 1) return (float)it->second->num;
    if (it->second->type == 2) { const float n = W3dNoteNumber(it->second->str.c_str()); return n < 0.0f ? def : n; }
    return def;
}

static Instrument* ParseInstrument(JVal* o, const std::string& folder, const std::string& name) {
    if (!o || o->type != 4) return 0;
    Instrument* in = new Instrument();
    const std::string t = JS(o, "type", "pulse");
    if      (t == "pulse" || t == "square") in->type = CH_PULSE;
    else if (t == "triangle") in->type = CH_TRIANGLE;
    else if (t == "saw")      in->type = CH_SAW;
    else if (t == "noise")    in->type = CH_NOISE;
    else if (t == "fm")       in->type = CH_FM;
    else if (t == "sample")   in->type = CH_SAMPLE;
    else w3dLogfW("[synth] instrumento '%s': tipo '%s' desconocido (queda pulso)", name.c_str(), t.c_str());
    in->volume  = JF(o, "volume", 1.0f);
    in->pan     = JF(o, "pan", 0.0f);
    in->attack  = JF(o, "attack", in->type == CH_SAMPLE ? 0.0f : 0.002f);
    in->decay   = JF(o, "decay", 0.0f);
    in->sustain = JF(o, "sustain", 1.0f);
    in->release = JF(o, "release", 0.02f);
    in->steps   = JI(o, "steps", 0);
    in->logSteps = JB(o, "logSteps", false);
    in->duty    = JF(o, "duty", 0.5f);
    in->pwm     = JF(o, "pwm", 0.0f);
    in->pwmRate = JF(o, "pwmRate", 0.0f);
    const std::string nz = JS(o, "noise", "long");
    in->noise = nz == "short" ? NOISE_SHORT : nz == "white" ? NOISE_WHITE : nz == "periodic" ? NOISE_PERIODIC : NOISE_LONG;
    in->vib      = JF(o, "vibrato", 0.0f);
    in->vibRate  = JF(o, "vibratoRate", 5.5f);
    in->vibDelay = JF(o, "vibratoDelay", 0.0f);
    in->sweep    = JF(o, "sweep", 0.0f);
    in->transpose = JF(o, "transpose", 0.0f);
    in->fixedNote = FieldNote(o, "note", -1.0f);
    in->oneShot   = JB(o, "oneShot", false);
    in->cutoff    = JF(o, "cutoff", 0.0f);
    in->resonance = JF(o, "resonance", 0.0f);
    in->cutoffEnv = JF(o, "cutoffEnv", 0.0f);
    in->algorithm = Clampi(JI(o, "algorithm", 7), 0, 7);
    in->feedback  = Clampi(JI(o, "feedback", 0), 0, 7);
    in->dac9      = JB(o, "dac9", true);
    in->ladder    = Clampi(JI(o, "ladder", 2), 0, 16);
    JVal* ops = JChild(o, "ops", 5);
    if (ops) {
        for (size_t i = 0; i < 4 && i < ops->list.size(); i++) {
            JVal* jo = ops->list[i];
            if (!jo || jo->type != 4) continue;
            FmOp& f = in->op[i];
            f.mul = Clampi(JI(jo, "mul", 1), 0, 15);
            f.dt  = Clampi(JI(jo, "dt", 0), -3, 3);
            f.tl  = Clampi(JI(jo, "tl", 0), 0, 127);
            f.ar  = Clampi(JI(jo, "ar", 31), 0, 31);
            f.d1r = Clampi(JI(jo, "d1r", 0), 0, 31);
            f.d1l = Clampi(JI(jo, "d1l", 0), 0, 15);
            f.d2r = Clampi(JI(jo, "d2r", 0), 0, 31);
            f.rr  = Clampi(JI(jo, "rr", 15), 0, 15);
            f.ks  = Clampi(JI(jo, "ks", 0), 0, 3);
        }
    }
    if (in->type == CH_SAMPLE) {
        const std::string file = JS(o, "file", "");
        in->root = FieldNote(o, "root", 60.0f);
        in->sampleLoop = JB(o, "loop", false);
        in->bits = Clampi(JI(o, "bits", 0), 0, 16);
        in->rate = Clampi(JI(o, "rate", 0), 0, 192000);
        if (!file.empty()) {
            const std::string path = (file[0] == '/' || folder.empty()) ? file : folder + "/" + file;
            in->sample = W3dSoundLoad(path.c_str());
            if (!in->sample) w3dLogfW("[synth] instrumento '%s': no pude cargar '%s'", name.c_str(), path.c_str());
        }
    }
    return in;
}

static void ParseInstruments(JVal* root, const std::string& folder, InstrumentMap& out) {
    JVal* ins = JChild(root, "instruments", 4);
    if (!ins) return;
    for (std::map<std::string, JVal*>::iterator it = ins->obj.begin(); it != ins->obj.end(); ++it) {
        Instrument* in = ParseInstrument(it->second, folder, it->first);
        if (!in) continue;
        InstrumentMap::iterator old = out.find(it->first);
        if (old != out.end()) delete old->second;
        out[it->first] = in;
    }
}

static std::string FolderOf(const std::string& p) {
    const size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? std::string() : p.substr(0, s);
}
static std::string BaseNoExt(const std::string& p) {
    const size_t s = p.find_last_of("/\\");
    std::string b = s == std::string::npos ? p : p.substr(s + 1);
    const size_t d = b.find_last_of('.');
    return d == std::string::npos ? b : b.substr(0, d);
}

static JVal* ReadJson(const char* path, std::vector<unsigned char>& bytes) {
    if (!path || !*path) return 0;
    if (!w3dFileSystem::ReadFileBytes(std::string(path), bytes) || bytes.empty()) {
        w3dLogfW("[synth] no pude leer '%s'", path);
        return 0;
    }
    JParser jp((const char*)&bytes[0], bytes.size());
    JVal* root = jp.Value();
    if (jp.error || !root || root->type != 4) {
        w3dLogfE("[synth] '%s' no es un JSON valido", path);
        delete root;
        return 0;
    }
    return root;
}

// ---------------------------------------------------------------------------
//  LA CANCION Y EL BANCO
// ---------------------------------------------------------------------------
struct SongNote { float beat, note, dur, vel; };
struct SongTrack {
    std::string name, instrument;
    float volume, pan, transpose, reverb;
    std::vector<SongNote> notes;
};

class W3dSong {
public:
    std::string name;
    float bpm, beats, loopBeat, gain;
    std::vector<SongTrack> tracks;
    InstrumentMap instruments;
    W3dSong() : bpm(120.0f), beats(0.0f), loopBeat(0.0f), gain(1.0f) {}
    ~W3dSong() { FreeInstruments(instruments); }
};

class W3dBank {
public:
    std::string name;
    InstrumentMap instruments;
    ~W3dBank() { FreeInstruments(instruments); }
    const Instrument* Find(const std::string& k) const {
        InstrumentMap::const_iterator it = instruments.find(k);
        return it == instruments.end() ? 0 : it->second;
    }
};

W3dSong* W3dSongLoad(const char* path) {
    std::vector<unsigned char> bytes;
    JVal* root = ReadJson(path, bytes);
    if (!root) return 0;
    W3dSong* s = new W3dSong();
    s->name = JS(root, "name", BaseNoExt(path));
    s->bpm = JF(root, "bpm", 120.0f);
    if (s->bpm < 1.0f) s->bpm = 1.0f;
    s->loopBeat = JF(root, "loopBeat", 0.0f);
    s->gain = JF(root, "gain", 1.0f);
    ParseInstruments(root, FolderOf(path), s->instruments);
    float last = 0.0f;
    JVal* tracks = JChild(root, "tracks", 5);
    for (size_t t = 0; tracks && t < tracks->list.size(); t++) {
        JVal* jt = tracks->list[t];
        if (!jt || jt->type != 4) continue;
        SongTrack tr;
        tr.name = JS(jt, "name", "");
        tr.instrument = JS(jt, "instrument", tr.name);
        tr.volume = JF(jt, "volume", 1.0f);
        tr.pan = JF(jt, "pan", 0.0f);
        tr.transpose = JF(jt, "transpose", 0.0f);
        tr.reverb = JF(jt, "reverb", 0.0f);
        JVal* notes = JChild(jt, "notes", 5);
        for (size_t i = 0; notes && i < notes->list.size(); i++) {
            JVal* r = notes->list[i];
            if (!r || r->type != 5 || JRowLen(r) < 2) continue;
            SongNote n;
            n.beat = JRowNum(r, 0, 0.0f);
            n.note = RowNote(r, 1, -1.0f);
            n.dur = JRowNum(r, 2, 1.0f);
            n.vel = JRowNum(r, 3, 1.0f);
            if (n.note < 0.0f || n.dur <= 0.0f) continue;
            tr.notes.push_back(n);
            if (n.beat + n.dur > last) last = n.beat + n.dur;
        }
        s->tracks.push_back(tr);
    }
    s->beats = JF(root, "beats", last);
    if (s->beats <= 0.0f) s->beats = last > 0.0f ? last : 1.0f;
    // EL ECO de los compositores (la pista repetida, atrasada y mas baja): se agrega como notas, dando la vuelta en
    // el largo de la cancion (asi el loop no tiene costura: la cola del final suena al empezar)
    for (size_t t = 0; tracks && t < tracks->list.size() && t < s->tracks.size(); t++) {
        JVal* echo = JChild(tracks->list[t], "echo", 4);
        if (!echo) continue;
        const float delay = JF(echo, "delay", 0.5f), level = JF(echo, "level", 0.35f);
        const float feedback = JF(echo, "feedback", 0.5f);
        const int repeats = Clampi(JI(echo, "repeats", 3), 0, 16);
        SongTrack& tr = s->tracks[t];
        const size_t n0 = tr.notes.size();
        for (int k = 1; k <= repeats && delay > 0.0f; k++) {
            const float g = level * (float)pow((double)feedback, (double)(k - 1));
            if (g < 0.02f) break;
            for (size_t i = 0; i < n0; i++) {
                SongNote n = tr.notes[i];
                n.beat += delay * (float)k;
                if (n.beat >= s->beats) n.beat = fmodf(n.beat, s->beats);
                n.vel *= g;
                tr.notes.push_back(n);
            }
        }
    }
    delete root;
    return s;
}

W3dBank* W3dBankLoad(const char* path) {
    std::vector<unsigned char> bytes;
    JVal* root = ReadJson(path, bytes);
    if (!root) return 0;
    W3dBank* b = new W3dBank();
    b->name = JS(root, "name", BaseNoExt(path));
    ParseInstruments(root, FolderOf(path), b->instruments);
    delete root;
    return b;
}

// ---------------------------------------------------------------------------
//  LAS TABLAS DEL FM (como el chip: seno en LOGARITMO y la vuelta por una tabla de potencias de 2; la envolvente se
//  SUMA en el logaritmo antes de volver: un producto sin multiplicar)
// ---------------------------------------------------------------------------
static unsigned short s_logsin[256];   // -log2(seno) de un cuarto de vuelta, en 1/256 de octava (6 dB)
static unsigned short s_pow2[256];     // 2^(-i/256) en 13 bits
static bool s_tables = false;
static void BuildTables() {
    if (s_tables) return;
    for (int i = 0; i < 256; i++) {
        const double sn = sin(((double)i + 0.5) * 3.14159265358979 / 512.0);
        int v = (int)floor(-log(sn) / log(2.0) * 256.0 + 0.5);
        s_logsin[i] = (unsigned short)(v > 65535 ? 65535 : v);
        s_pow2[i] = (unsigned short)floor(8191.0 * pow(2.0, -(double)i / 256.0) + 0.5);
    }
    s_tables = true;
}
// un operador: fase de 10 bits (+ la modulacion), atenuacion de la envolvente en unidades de 0.09375 dB (10 bits)
static inline int FmOpOut(unsigned phase, int mod, int att10) {
    const int idx = ((int)(phase >> 22) + mod) & 1023;
    int i = idx & 255;
    if (idx & 256) i = 255 - i;
    const int a = (int)s_logsin[i] + (att10 << 2);
    if (a >= 13 * 256) return 0;
    const int v = (int)s_pow2[a & 255] >> (a >> 8);
    return (idx & 512) ? -v : v;
}

// ---------------------------------------------------------------------------
//  LAS VOCES
// ---------------------------------------------------------------------------
enum { MAX_SVOICES = 48, MAX_PLAYERS = 4, CONTROL_EVERY = 32 };
enum { ST_OFF = 0, ST_ATTACK, ST_DECAY, ST_RELEASE };
enum { OP_ATTACK = 0, OP_D1, OP_D2, OP_RELEASE };

struct Voice {
    bool active;
    int id, player, track;
    const Instrument* in;
    unsigned long long born;
    float note, amp, gL, gR, send;
    // envelope (todos menos el FM)
    int stage; float level, atkStep, decMul, relStep;
    long long offIn;          // muestras hasta soltarse sola (-1 = no)
    float t;                  // segundos desde que empezo (vibrato, barrido)
    int control;              // muestras hasta recalcular el tono
    // oscilador
    unsigned phase, inc;
    float duty;
    // ruido
    unsigned lfsr, nacc, ninc; int nout;
    // filtro
    float flow, fband, ff, fq;
    // el capacitor de la salida (saca la continua)
    float dcx, dcy;
    // FM
    unsigned opPhase[4], opInc[4];
    int opAtt[4];             // Q16 de la atenuacion (10 bits)
    int opStage[4];
    int opRate[4][4];         // incremento Q16 por muestra de cada etapa (ataque, D1, D2, liberacion)
    int opD1L[4], opTL[4];
    int fb0, fb1;
    // sample
    const short* pcm; int sFrames, sChan, sLoopS, sLoopE;
    double spos, sstep, holdAcc, holdStep; float hold[2];
};

struct Event { double beat; int track; int note; bool on; };
static bool EventBefore(const Event& a, const Event& b) {
    if (a.beat != b.beat) return a.beat < b.beat;
    return !a.on && b.on;   // a la misma altura, primero se sueltan
}

struct Player {
    bool active;
    int id;
    W3dSong* song;
    W3dBank* bank;
    float volume, speed, fade, fadeStep;
    bool loop, ended;
    double beat;
    size_t ev;
    std::vector<Event> events;
    std::vector<int> noteVoice;              // la voz de cada nota (por indice global)
    std::vector<size_t> trackBase;           // indice global de la primera nota de cada pista
    std::vector<const Instrument*> inst;     // el instrumento resuelto de cada pista
};

class Engine {
public:
    Voice v[MAX_SVOICES];
    Player p[MAX_PLAYERS];
    int rate;
    int nextId;
    unsigned long long clock;
    int egRate[64];    // incremento Q16 por muestra de cada rate de la envolvente del FM (0..63)
    float dcR;         // el polo del bloqueador de continua (un pasa-altos de 15 Hz)

    explicit Engine(int r) : rate(r > 0 ? r : 44100), nextId(1), clock(0) {
        BuildTables();
        dcR = (float)exp(-6.2831853 * 15.0 / (double)rate);
        for (int i = 0; i < MAX_SVOICES; i++) v[i].active = false;
        for (int i = 0; i < MAX_PLAYERS; i++) { p[i].active = false; p[i].song = 0; p[i].bank = 0; }
        // la envolvente del YM2612 corre a 53267/3 Hz: un rate 4k+m avanza, en promedio, (4+m)/8 * 2^(k-11)
        // unidades por paso (de las 1024 del rango); aca, por muestra de salida
        const double eg = 53267.0 / 3.0 / (double)rate;
        for (int r = 0; r < 64; r++) {
            const double per = ((4.0 + (double)(r & 3)) / 8.0) * pow(2.0, (double)((r >> 2) - 11)) * eg;
            double q = per * 65536.0;
            if (q > 2e9) q = 2e9;
            egRate[r] = r == 0 ? 0 : (int)q;
        }
    }

    int NewId() { int id = nextId++; if (nextId > 0x3fffffff) nextId = 1; return id; }

    Voice* Allocate() {
        Voice* best = 0;
        for (int i = 0; i < MAX_SVOICES; i++) if (!v[i].active) return &v[i];
        // llena: la que se esta soltando mas baja; si no, la mas vieja
        float lowest = 2.0f;
        for (int i = 0; i < MAX_SVOICES; i++)
            if (v[i].stage == ST_RELEASE && v[i].level < lowest) { lowest = v[i].level; best = &v[i]; }
        if (best) return best;
        best = &v[0];
        for (int i = 1; i < MAX_SVOICES; i++) if (v[i].born < best->born) best = &v[i];
        return best;
    }

    static float Hz(float note) { return 440.0f * (float)pow(2.0, ((double)note - 69.0) / 12.0); }

    // el tono del cuadro de control: vibrato, barrido, ancho del pulso, filtro
    void Control(Voice& x) {
        const Instrument& in = *x.in;
        float n = x.note + in.sweep * x.t;
        if (in.vib > 0.0f && x.t >= in.vibDelay)
            n += in.vib * (float)sin(6.2831853 * (double)in.vibRate * (double)(x.t - in.vibDelay));
        const float f = Hz(n);
        if (in.type == CH_FM) {
            for (int o = 0; o < 4; o++) {
                const float mul = in.op[o].mul == 0 ? 0.5f : (float)in.op[o].mul;
                const float dt = 1.0f + 0.0012f * (float)in.op[o].dt;
                double q = (double)f * mul * dt * 4294967296.0 / (double)rate;
                if (q > 4294967295.0) q = 4294967295.0;
                x.opInc[o] = (unsigned)q;
            }
        } else if (in.type == CH_SAMPLE) {
            int srate = 0; W3dSoundPCM(in.sample, 0, 0, &srate, 0, 0);
            x.sstep = pow(2.0, ((double)n - (double)in.root) / 12.0) * (double)srate / (double)rate;
        } else if (in.type == CH_NOISE) {
            double q = (double)f * 16.0 * 65536.0 / (double)rate;   // el reloj del registro: 16 veces la nota
            if (q > 64.0 * 65536.0) q = 64.0 * 65536.0;
            x.ninc = (unsigned)q;
        } else {
            double q = (double)f * 4294967296.0 / (double)rate;
            if (q > 2147483647.0) q = 2147483647.0;
            x.inc = (unsigned)q;
        }
        if (in.type == CH_PULSE) {
            float d = in.duty;
            if (in.pwm > 0.0f) d += in.pwm * (float)sin(6.2831853 * (double)in.pwmRate * (double)x.t);
            x.duty = d < 0.02f ? 0.02f : (d > 0.98f ? 0.98f : d);
        }
        if (in.cutoff > 0.0f) {
            float fc = in.cutoff * (float)pow(2.0, (double)(in.cutoffEnv * x.level));
            const float top = (float)rate / 6.0f;
            if (fc > top) fc = top;
            x.ff = 2.0f * (float)sin(3.14159265 * (double)fc / (double)rate);
            x.fq = 1.0f - (in.resonance < 0.0f ? 0.0f : (in.resonance > 0.95f ? 0.95f : in.resonance));
        }
    }

    int NoteOn(const Instrument* in, float note, float amp, float pan, float send, int player, int track, float durSeg) {
        if (!in) return 0;
        Voice& x = *Allocate();
        memset(&x, 0, sizeof(Voice));
        x.active = true; x.id = NewId(); x.player = player; x.track = track; x.in = in;
        x.born = clock;
        x.note = (in->fixedNote >= 0.0f ? in->fixedNote : note) + in->transpose;
        x.amp = amp * in->volume;
        float pp = pan + in->pan; if (pp < -1.0f) pp = -1.0f; if (pp > 1.0f) pp = 1.0f;
        x.gL = pp <= 0.0f ? 1.0f : 1.0f - pp;
        x.gR = pp >= 0.0f ? 1.0f : 1.0f + pp;
        x.send = send;
        x.offIn = durSeg > 0.0f ? (long long)(durSeg * (float)rate) : -1;
        // la envolvente ADSR
        x.stage = ST_ATTACK;
        x.level = 0.0f;
        x.atkStep = in->attack > 0.0001f ? 1.0f / (in->attack * (float)rate) : 2.0f;
        x.decMul = in->decay > 0.0001f ? (float)exp(-1.0 / ((double)in->decay * (double)rate)) : 0.0f;
        x.lfsr = (in->noise == NOISE_WHITE || in->noise == NOISE_PERIODIC) ? 0x8000u : 1u;
        x.nout = 1;
        x.phase = 0;
        if (in->type == CH_FM) {
            const int kc = Clampi((int)(4.0f * (x.note / 12.0f - 1.25f)), 0, 31);
            for (int o = 0; o < 4; o++) {
                const FmOp& f = in->op[o];
                const int ksv = kc >> (3 - f.ks);
                const int ar = f.ar ? Clampi(2 * f.ar + ksv, 0, 63) : 0;
                x.opRate[o][OP_ATTACK]  = ar >= 62 ? -1 : egRate[ar];   // -1 = de golpe
                x.opRate[o][OP_D1]      = egRate[f.d1r ? Clampi(2 * f.d1r + ksv, 0, 63) : 0];
                x.opRate[o][OP_D2]      = egRate[f.d2r ? Clampi(2 * f.d2r + ksv, 0, 63) : 0];
                x.opRate[o][OP_RELEASE] = egRate[Clampi(4 * f.rr + 2 + ksv, 0, 63)];
                x.opD1L[o] = (f.d1l >= 15 ? 1023 : f.d1l * 32) << 16;
                x.opTL[o] = f.tl << 3;
                x.opAtt[o] = 1023 << 16;
                x.opStage[o] = OP_ATTACK;
                if (x.opRate[o][OP_ATTACK] < 0) { x.opAtt[o] = 0; x.opStage[o] = OP_D1; }
                x.opPhase[o] = 0;
            }
        }
        if (in->type == CH_SAMPLE) {
            x.pcm = W3dSoundPCM(in->sample, &x.sFrames, &x.sChan, 0, &x.sLoopS, &x.sLoopE);
            if (!x.pcm || x.sFrames <= 0) { x.active = false; return 0; }
            x.spos = 0.0; x.holdAcc = 1.0;
            x.holdStep = in->rate > 0 ? (double)in->rate / (double)rate : 0.0;
        }
        Control(x);
        x.control = CONTROL_EVERY;
        return x.id;
    }

    void Release(Voice& x) {
        if (!x.active || x.stage == ST_RELEASE || x.in->oneShot) return;
        x.stage = ST_RELEASE;
        const float r = x.in->release > 0.001f ? x.in->release : 0.001f;
        x.relStep = (x.level > 0.0f ? x.level : 1.0f) / (r * (float)rate);
        for (int o = 0; o < 4; o++) x.opStage[o] = OP_RELEASE;
    }
    Voice* FindVoice(int id) {
        if (id <= 0) return 0;
        for (int i = 0; i < MAX_SVOICES; i++) if (v[i].active && v[i].id == id) return &v[i];
        return 0;
    }

    // ---- una voz, 'n' muestras ----
    void RenderVoice(Voice& x, int* acc, int* send, int n, float gain) {
        const Instrument& in = *x.in;
        float playerGain = 1.0f;
        if (x.player >= 0) playerGain = p[x.player].volume * p[x.player].fade;
        const float base = x.amp * gain * playerGain * 32767.0f;
        const float dtSec = 1.0f / (float)rate;
        for (int i = 0; i < n; i++) {
            if (x.offIn >= 0) { if (x.offIn == 0) Release(x); x.offIn--; }
            if (--x.control <= 0) { Control(x); x.control = CONTROL_EVERY; }
            x.t += dtSec;
            float s = 0.0f, env = 1.0f;
            if (in.type != CH_FM) {
                switch (x.stage) {
                case ST_ATTACK:
                    x.level += x.atkStep;
                    if (x.level >= 1.0f) { x.level = 1.0f; x.stage = ST_DECAY; }
                    break;
                case ST_DECAY:
                    x.level = in.sustain + (x.level - in.sustain) * x.decMul;
                    break;
                default:
                    x.level -= x.relStep;
                    if (x.level <= 0.0f) { x.active = false; return; }
                    break;
                }
                env = x.level;
                if (in.steps > 1) {
                    const float m = (float)(in.steps - 1);
                    env = (float)floor(env * m + 0.5f) / m;
                } else if (in.logSteps) {   // 15 escalones de 2 dB (SN76489); el 16 es apagado
                    if (env < 0.0001f) env = 0.0f;
                    else {
                        int a = (int)floor(-20.0 * log10((double)env) / 2.0 + 0.5);
                        env = a >= 15 ? 0.0f : (float)pow(10.0, -2.0 * (double)a / 20.0);
                    }
                }
            }
            switch (in.type) {
            case CH_PULSE: {
                const float t = (float)x.phase * (1.0f / 4294967296.0f);
                const float dt = (float)x.inc * (1.0f / 4294967296.0f);
                s = t < x.duty ? 1.0f : -1.0f;
                s += PolyBlep(t, dt);
                float t2 = t + 1.0f - x.duty; if (t2 >= 1.0f) t2 -= 1.0f;
                s -= PolyBlep(t2, dt);
                // sin CONTINUA: un pulso de +-1 al 12.5 % promedia -0.75 (gasta margen y hace click al arrancar y
                // soltar). Las consolas la sacan con el filtro de la salida; aca se centra la onda (misma forma)
                s -= 2.0f * x.duty - 1.0f;
                x.phase += x.inc;
                break;
            }
            case CH_SAW: {
                const float t = (float)x.phase * (1.0f / 4294967296.0f);
                const float dt = (float)x.inc * (1.0f / 4294967296.0f);
                s = 2.0f * t - 1.0f - PolyBlep(t, dt);
                x.phase += x.inc;
                break;
            }
            case CH_TRIANGLE: {   // 32 escalones de 4 bits: 15..0..15
                const int step = (int)(x.phase >> 27);
                const int lv = step < 16 ? 15 - step : step - 16;
                s = ((float)lv - 7.5f) * (1.0f / 7.5f);
                x.phase += x.inc;
                break;
            }
            case CH_NOISE: {
                x.nacc += x.ninc;
                int guard = 0;
                while (x.nacc >= 65536u && guard++ < 64) {
                    x.nacc -= 65536u;
                    unsigned fb;
                    switch (in.noise) {
                    case NOISE_SHORT:    fb = (x.lfsr ^ (x.lfsr >> 6)) & 1u; x.lfsr = (x.lfsr >> 1) | (fb << 14); break;
                    case NOISE_WHITE:    fb = (x.lfsr ^ (x.lfsr >> 3)) & 1u; x.lfsr = (x.lfsr >> 1) | (fb << 15); break;
                    case NOISE_PERIODIC: fb = x.lfsr & 1u; x.lfsr = (x.lfsr >> 1) | (fb << 15); break;
                    default:             fb = (x.lfsr ^ (x.lfsr >> 1)) & 1u; x.lfsr = (x.lfsr >> 1) | (fb << 14); break;
                    }
                    if (!x.lfsr) x.lfsr = 1u;
                    x.nout = (x.lfsr & 1u) ? 1 : -1;
                }
                s = (float)x.nout;
                break;
            }
            case CH_FM: {
                int out = RenderFm(x);
                if (out == INT_MIN_MARK) { x.active = false; return; }
                s = (float)out * (1.0f / 256.0f);
                break;
            }
            case CH_SAMPLE: {
                int pos = (int)x.spos;
                const int endTurn = (in.sampleLoop && x.sLoopE > 0) ? x.sLoopE : x.sFrames;
                if (pos >= endTurn) {
                    if (in.sampleLoop) {
                        const int st = x.sLoopE > 0 ? x.sLoopS : 0;
                        x.spos -= (double)(endTurn - st); pos = (int)x.spos;
                        if (pos < 0 || pos >= x.sFrames) { x.spos = (double)st; pos = st; }
                    } else { x.active = false; return; }
                }
                float a;
                if (x.holdStep > 0.0) {   // el DAC a otra frecuencia: retiene la muestra (sin interpolar)
                    x.holdAcc += x.holdStep;
                    if (x.holdAcc >= 1.0) {
                        x.holdAcc -= floor(x.holdAcc);
                        int sv = x.sChan == 2 ? (x.pcm[pos * 2] + x.pcm[pos * 2 + 1]) / 2 : x.pcm[pos];
                        if (in.bits > 0 && in.bits < 16) { const int sh = 16 - in.bits; sv = (sv >> sh) << sh; }
                        x.hold[0] = (float)sv;
                    }
                    a = x.hold[0];
                } else {
                    int pos1 = pos + 1; if (pos1 >= endTurn) pos1 = in.sampleLoop ? (x.sLoopE > 0 ? x.sLoopS : 0) : pos;
                    const float fr = (float)(x.spos - (double)pos);
                    float s0 = x.sChan == 2 ? 0.5f * ((float)x.pcm[pos * 2] + (float)x.pcm[pos * 2 + 1]) : (float)x.pcm[pos];
                    float s1 = x.sChan == 2 ? 0.5f * ((float)x.pcm[pos1 * 2] + (float)x.pcm[pos1 * 2 + 1]) : (float)x.pcm[pos1];
                    a = s0 + (s1 - s0) * fr;
                    if (in.bits > 0 && in.bits < 16) { const int sh = 16 - in.bits; int iv = (int)a; iv = (iv >> sh) << sh; a = (float)iv; }
                }
                s = a * (1.0f / 32768.0f);
                x.spos += x.sstep;
                break;
            }
            }
            if (in.cutoff > 0.0f) {   // pasa-bajos de estado variable (Chamberlin), con resonancia
                x.flow += x.ff * x.fband;
                const float high = s - x.flow - x.fq * x.fband;
                x.fband += x.ff * high;
                if (x.fband > 8.0f) x.fband = 8.0f; else if (x.fband < -8.0f) x.fband = -8.0f;
                s = x.flow;
            }
            // LA SALIDA DE LA CONSOLA: un capacitor en serie (pasa-altos de 15 Hz) saca la continua. El FM la genera
            // solo (con portador y modulador 1:1 una banda lateral cae en 0 Hz) y en la Genesis real la saca ese
            // capacitor; sin el, la melodia de FM corria la mezcla hasta un tercio de la escala
            const float se = s * env;
            const float hp = se - x.dcx + dcR * x.dcy;
            x.dcx = se; x.dcy = hp;
            const float val = hp * base;
            const int l = (int)(val * x.gL), r = (int)(val * x.gR);
            acc[i * 2] += l;
            acc[i * 2 + 1] += r;
            if (send && x.send > 0.0f) send[i] += (int)(val * x.send);
        }
    }

    enum { INT_MIN_MARK = -2147483647 };
    static float PolyBlep(float t, float dt) {
        if (dt <= 0.0f) return 0.0f;
        if (t < dt) { const float x = t / dt; return x + x - x * x - 1.0f; }
        if (t > 1.0f - dt) { const float x = (t - 1.0f) / dt; return x * x + x + x + 1.0f; }
        return 0.0f;
    }

    // el YM2612: una muestra del canal (en la escala de 9 bits del DAC: -256..255), o INT_MIN_MARK si se apago
    int RenderFm(Voice& x) {
        const Instrument& in = *x.in;
        int att[4];
        bool alive = false;
        for (int o = 0; o < 4; o++) {
            int& a = x.opAtt[o];
            switch (x.opStage[o]) {
            case OP_ATTACK:
                a -= (int)(((long long)(a + 65536) * (long long)x.opRate[o][OP_ATTACK]) >> 20);
                if (a <= 0) { a = 0; x.opStage[o] = OP_D1; }
                break;
            case OP_D1:
                a += x.opRate[o][OP_D1];
                if (a >= x.opD1L[o]) x.opStage[o] = OP_D2;
                break;
            case OP_D2:
                a += x.opRate[o][OP_D2];
                break;
            default:
                a += x.opRate[o][OP_RELEASE];
                break;
            }
            if (a > (1023 << 16)) a = 1023 << 16;
            int t = (a >> 16) + x.opTL[o];
            att[o] = t > 1023 ? 1023 : t;
            if (att[o] < 1000 || x.opStage[o] != OP_RELEASE) alive = true;
        }
        if (!alive) return INT_MIN_MARK;
        const int fbmod = in.feedback ? (x.fb0 + x.fb1) >> (10 - in.feedback) : 0;
        const int o1 = FmOpOut(x.opPhase[0], fbmod, att[0]);
        x.fb1 = x.fb0; x.fb0 = o1;
        int o2, o3, o4, out;
        switch (in.algorithm) {
        case 0: o2 = FmOpOut(x.opPhase[1], o1 >> 1, att[1]); o3 = FmOpOut(x.opPhase[2], o2 >> 1, att[2]);
                o4 = FmOpOut(x.opPhase[3], o3 >> 1, att[3]); out = o4; break;
        case 1: o2 = FmOpOut(x.opPhase[1], 0, att[1]); o3 = FmOpOut(x.opPhase[2], (o1 + o2) >> 1, att[2]);
                o4 = FmOpOut(x.opPhase[3], o3 >> 1, att[3]); out = o4; break;
        case 2: o2 = FmOpOut(x.opPhase[1], 0, att[1]); o3 = FmOpOut(x.opPhase[2], o2 >> 1, att[2]);
                o4 = FmOpOut(x.opPhase[3], (o1 + o3) >> 1, att[3]); out = o4; break;
        case 3: o2 = FmOpOut(x.opPhase[1], o1 >> 1, att[1]); o3 = FmOpOut(x.opPhase[2], 0, att[2]);
                o4 = FmOpOut(x.opPhase[3], (o2 + o3) >> 1, att[3]); out = o4; break;
        case 4: o2 = FmOpOut(x.opPhase[1], o1 >> 1, att[1]); o3 = FmOpOut(x.opPhase[2], 0, att[2]);
                o4 = FmOpOut(x.opPhase[3], o3 >> 1, att[3]); out = o2 + o4; break;
        case 5: o2 = FmOpOut(x.opPhase[1], o1 >> 1, att[1]); o3 = FmOpOut(x.opPhase[2], o1 >> 1, att[2]);
                o4 = FmOpOut(x.opPhase[3], o1 >> 1, att[3]); out = o2 + o3 + o4; break;
        case 6: o2 = FmOpOut(x.opPhase[1], o1 >> 1, att[1]); o3 = FmOpOut(x.opPhase[2], 0, att[2]);
                o4 = FmOpOut(x.opPhase[3], 0, att[3]); out = o2 + o3 + o4; break;
        default: o2 = FmOpOut(x.opPhase[1], 0, att[1]); o3 = FmOpOut(x.opPhase[2], 0, att[2]);
                 o4 = FmOpOut(x.opPhase[3], 0, att[3]); out = o1 + o2 + o3 + o4; break;
        }
        for (int o = 0; o < 4; o++) x.opPhase[o] += x.opInc[o];
        if (out > 8191) out = 8191; else if (out < -8192) out = -8192;
        if (!in.dac9) return out >> 5;
        int d = out >> 5;   // el DAC de 9 bits
        if (in.ladder) { if (d > 0) d += in.ladder; else if (d < 0) d -= in.ladder; }   // el "ladder effect"
        return d;
    }

    // ---- las canciones ----
    const Instrument* Resolve(const W3dSong* s, const W3dBank* b, const std::string& k) {
        if (b) {
            const Instrument* in = b->Find(s->name + "." + k);
            if (!in) in = b->Find(k);
            if (in) return in;
        }
        InstrumentMap::const_iterator it = s->instruments.find(k);
        return it == s->instruments.end() ? 0 : it->second;
    }

    int Play(W3dSong* s, W3dBank* b, float volume, bool loop) {
        if (!s) return 0;
        Player* pl = 0;
        for (int i = 0; i < MAX_PLAYERS; i++) if (!p[i].active) { pl = &p[i]; break; }
        if (!pl) return 0;
        pl->active = true; pl->id = NewId(); pl->song = s; pl->bank = b;
        pl->volume = volume; pl->speed = 1.0f; pl->fade = 1.0f; pl->fadeStep = 0.0f;
        pl->loop = loop; pl->ended = false; pl->beat = 0.0; pl->ev = 0;
        pl->events.clear(); pl->noteVoice.clear(); pl->trackBase.clear(); pl->inst.clear();
        size_t total = 0;
        for (size_t t = 0; t < s->tracks.size(); t++) {
            const SongTrack& tr = s->tracks[t];
            pl->trackBase.push_back(total);
            const Instrument* in = Resolve(s, b, tr.instrument);
            if (!in) w3dLogfW("[synth] cancion '%s': la pista '%s' no tiene el instrumento '%s'",
                              s->name.c_str(), tr.name.c_str(), tr.instrument.c_str());
            pl->inst.push_back(in);
            for (size_t i = 0; i < tr.notes.size(); i++) {
                const SongNote& n = tr.notes[i];
                Event on; on.beat = n.beat; on.track = (int)t; on.note = (int)(total + i); on.on = true;
                Event off = on; off.on = false;
                double end = (double)n.beat + (double)n.dur;
                if (end > (double)s->beats) end -= (double)s->beats;   // cruza el final: se suelta en la vuelta
                off.beat = end;
                pl->events.push_back(on);
                pl->events.push_back(off);
            }
            total += tr.notes.size();
        }
        pl->noteVoice.assign(total, 0);
        std::sort(pl->events.begin(), pl->events.end(), EventBefore);
        return pl->id;
    }

    Player* FindPlayer(int id) {
        if (id <= 0) return 0;
        for (int i = 0; i < MAX_PLAYERS; i++) if (p[i].active && p[i].id == id) return &p[i];
        return 0;
    }
    void ReleasePlayer(int idx) {
        for (int i = 0; i < MAX_SVOICES; i++) if (v[i].active && v[i].player == idx) Release(v[i]);
    }
    void KillPlayer(int idx) {
        for (int i = 0; i < MAX_SVOICES; i++) if (v[i].active && v[i].player == idx) v[i].active = false;
        p[idx].active = false;
    }

    void Fire(int idx, const Event& e) {
        Player& pl = p[idx];
        const SongTrack& tr = pl.song->tracks[e.track];
        const SongNote& n = tr.notes[e.note - pl.trackBase[e.track]];
        int& vid = pl.noteVoice[e.note];
        if (e.on) {
            if (pl.ended) return;
            const Instrument* in = pl.inst[e.track];
            vid = NoteOn(in, n.note + tr.transpose, n.vel * tr.volume * pl.song->gain, tr.pan, tr.reverb, idx, e.track, 0.0f);
        } else {
            Voice* x = FindVoice(vid);
            if (x) Release(*x);
            vid = 0;
        }
    }

    // ---- la mezcla: voces y secuenciador, con las notas en la muestra exacta ----
    void Render(int* acc, int* send, int frames, float gain) {
        int done = 0;
        while (done < frames) {
            int chunk = frames - done;
            for (int i = 0; i < MAX_PLAYERS; i++) {
                Player& pl = p[i];
                if (!pl.active) continue;
                if (pl.fadeStep > 0.0f && chunk > CONTROL_EVERY) chunk = CONTROL_EVERY;
                const double bps = (double)pl.song->bpm * (double)pl.speed / 60.0 / (double)rate;
                double next = (double)pl.song->beats;
                if (!pl.ended && pl.ev < pl.events.size()) next = pl.events[pl.ev].beat;
                if (pl.ended) continue;
                const double need = (next - pl.beat) / bps;
                int k = need <= 0.0 ? 0 : (int)ceil(need - 1e-9);
                if (k < chunk) chunk = k;
            }
            if (chunk > 0) {
                for (int i = 0; i < MAX_SVOICES; i++)
                    if (v[i].active) RenderVoice(v[i], acc + done * 2, send ? send + done : 0, chunk, gain);
                for (int i = 0; i < MAX_PLAYERS; i++) {
                    Player& pl = p[i];
                    if (!pl.active) continue;
                    pl.beat += (double)chunk * (double)pl.song->bpm * (double)pl.speed / 60.0 / (double)rate;
                    if (pl.fadeStep > 0.0f) {
                        pl.fade -= pl.fadeStep * (float)chunk;
                        if (pl.fade <= 0.0f) { KillPlayer(i); continue; }
                    }
                }
                clock += (unsigned long long)chunk;
                done += chunk;
            }
            // las notas que tocan en esta muestra (y el final / la vuelta)
            for (int i = 0; i < MAX_PLAYERS; i++) {
                Player& pl = p[i];
                if (!pl.active) continue;
                if (pl.ended) {   // termino (sin loop): espera a que se apaguen sus voces
                    bool any = false;
                    for (int k = 0; k < MAX_SVOICES; k++) if (v[k].active && v[k].player == i) { any = true; break; }
                    if (!any) pl.active = false;
                    continue;
                }
                int guard = 0;
                while (pl.ev < pl.events.size() && pl.events[pl.ev].beat <= pl.beat + 1e-9 && guard++ < 4096) {
                    Fire(i, pl.events[pl.ev]);
                    pl.ev++;
                }
                if (pl.beat >= (double)pl.song->beats - 1e-9) {
                    if (pl.loop) {
                        const double lb = (double)pl.song->loopBeat;
                        pl.beat = lb + (pl.beat - (double)pl.song->beats);
                        pl.ev = 0;
                        while (pl.ev < pl.events.size() && pl.events[pl.ev].beat < lb - 1e-9) {
                            if (!pl.events[pl.ev].on) Fire(i, pl.events[pl.ev]);   // (las que cruzan la vuelta)
                            pl.ev++;
                        }
                    } else {
                        pl.ended = true;
                        ReleasePlayer(i);
                    }
                }
            }
        }
    }
};

// ---------------------------------------------------------------------------
//  EL SINTETIZADOR DEL JUEGO (engancha al mixer la primera vez)
// ---------------------------------------------------------------------------
static Engine* s_engine = 0;
static void SynthMix(int* acc, int* send, int frames, int rate, float gain, void*) {
    if (!s_engine || s_engine->rate != rate) return;
    s_engine->Render(acc, send, frames, gain);
}
static Engine* Live() {
    const int rate = W3dAudioRate();
    if (rate <= 0) return 0;
    if (!s_engine) {
        s_engine = new Engine(rate);
        W3dAudioSynthHook(SynthMix, 0);
    }
    return s_engine;
}

int W3dSongPlay(W3dSong* s, W3dBank* bank, float volume, bool loop) {
    Engine* e = Live();
    if (!e || !s) return 0;
    W3dAudioBackendLock();
    const int id = e->Play(s, bank, volume, loop);
    W3dAudioBackendUnlock();
    return id;
}
void W3dSongStop(int song, float fadeSeg) {
    if (!s_engine) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_PLAYERS; i++) {
        Player& pl = s_engine->p[i];
        if (!pl.active || pl.id != song) continue;
        if (fadeSeg > 0.0f) pl.fadeStep = 1.0f / (fadeSeg * (float)s_engine->rate);
        else { pl.ended = true; s_engine->ReleasePlayer(i); }
    }
    W3dAudioBackendUnlock();
}
void W3dSongSetVolume(int song, float volume) {
    if (!s_engine) return;
    W3dAudioBackendLock();
    Player* pl = s_engine->FindPlayer(song);
    if (pl) pl->volume = volume;
    W3dAudioBackendUnlock();
}
void W3dSongSetSpeed(int song, float speed) {
    if (!s_engine) return;
    W3dAudioBackendLock();
    Player* pl = s_engine->FindPlayer(song);
    if (pl) pl->speed = speed < 0.05f ? 0.05f : (speed > 8.0f ? 8.0f : speed);
    W3dAudioBackendUnlock();
}
bool W3dSongPlaying(int song) {
    if (!s_engine) return false;
    W3dAudioBackendLock();
    const bool r = s_engine->FindPlayer(song) != 0;
    W3dAudioBackendUnlock();
    return r;
}
float W3dSongBeat(int song) {
    if (!s_engine) return -1.0f;
    W3dAudioBackendLock();
    Player* pl = s_engine->FindPlayer(song);
    const float b = pl ? (float)pl->beat : -1.0f;
    W3dAudioBackendUnlock();
    return b;
}

// lo que suena con una cancion o un banco que se va a borrar: se corta antes
static void ForgetSongBank(const W3dSong* s, const W3dBank* b) {
    if (!s_engine) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_PLAYERS; i++) {
        Player& pl = s_engine->p[i];
        if (pl.active && ((s && pl.song == s) || (b && pl.bank == b))) s_engine->KillPlayer(i);
    }
    if (b) {
        for (int i = 0; i < MAX_SVOICES; i++) {
            Voice& x = s_engine->v[i];
            if (!x.active) continue;
            for (InstrumentMap::const_iterator it = b->instruments.begin(); it != b->instruments.end(); ++it)
                if (x.in == it->second) { x.active = false; break; }
        }
    }
    W3dAudioBackendUnlock();
}
void W3dSongFree(W3dSong* s) { if (!s) return; ForgetSongBank(s, 0); delete s; }
void W3dBankFree(W3dBank* b) { if (!b) return; ForgetSongBank(0, b); delete b; }

int W3dSynthNote(W3dBank* bank, const char* instrument, float note, float durSeg, float volume, float pan) {
    Engine* e = Live();
    if (!e || !bank || !instrument) return 0;
    const Instrument* in = bank->Find(instrument);
    if (!in) { w3dLogfW("[synth] el banco '%s' no tiene '%s'", bank->name.c_str(), instrument); return 0; }
    W3dAudioBackendLock();
    const int id = e->NoteOn(in, note, volume, pan, 0.0f, -1, -1, durSeg);
    W3dAudioBackendUnlock();
    return id;
}
void W3dSynthRelease(int voice) {
    if (!s_engine) return;
    W3dAudioBackendLock();
    Voice* x = s_engine->FindVoice(voice);
    if (x) s_engine->Release(*x);
    W3dAudioBackendUnlock();
}
void W3dSynthStopAll() {
    if (!s_engine) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_SVOICES; i++) s_engine->v[i].active = false;
    for (int i = 0; i < MAX_PLAYERS; i++) s_engine->p[i].active = false;
    W3dAudioBackendUnlock();
}
int W3dSynthActiveVoices() {
    if (!s_engine) return 0;
    int n = 0;
    for (int i = 0; i < MAX_SVOICES; i++) if (s_engine->v[i].active) n++;
    return n;
}

// ---------------------------------------------------------------------------
//  RENDER A WAV (un motor aparte: no toca lo que suena)
// ---------------------------------------------------------------------------
static void Put32(FILE* f, unsigned v) { unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) }; fwrite(b, 1, 4, f); }
static void Put16(FILE* f, unsigned v) { unsigned char b[2] = { (unsigned char)v, (unsigned char)(v >> 8) }; fwrite(b, 1, 2, f); }

bool W3dSongRenderWav(W3dSong* s, W3dBank* bank, const char* wavPath, float seconds, int rate) {
    if (!s || !wavPath) return false;
    if (rate <= 0) rate = 44100;
    Engine* e = new Engine(rate);
    // una vuelta (mas la cola de la ultima nota), o lo pedido
    const double songSec = (double)s->beats * 60.0 / (double)s->bpm;
    const bool oneLoop = seconds <= 0.0f;
    const double total = oneLoop ? songSec : (double)seconds;
    // una vuelta: se toca DOS veces y se guarda la segunda (las colas del final suenan al empezar: loop sin costura)
    const int warm = oneLoop ? (int)(songSec * (double)rate) : 0;
    const int frames = (int)(total * (double)rate);
    if (frames <= 0) { delete e; return false; }
    e->Play(s, bank, 1.0f, true);
    FILE* f = fopen(wavPath, "wb");
    if (!f) { delete e; w3dLogfE("[synth] no pude escribir '%s'", wavPath); return false; }
    fwrite("RIFF", 1, 4, f); Put32(f, 36 + (unsigned)frames * 4); fwrite("WAVEfmt ", 1, 8, f);
    Put32(f, 16); Put16(f, 1); Put16(f, 2); Put32(f, (unsigned)rate); Put32(f, (unsigned)rate * 4); Put16(f, 4); Put16(f, 16);
    fwrite("data", 1, 4, f); Put32(f, (unsigned)frames * 4);
    const int CH = 1024;
    std::vector<int> acc(CH * 2);
    std::vector<short> out(CH * 2);
    float lim = 1.0f;
    const float recup = 1.0f / (0.3f * (float)rate);
    for (int done = -warm; done < frames; ) {
        int n = CH;
        if (done < 0 && done + n > 0) n = -done;
        if (done >= 0 && done + n > frames) n = frames - done;
        for (int i = 0; i < n * 2; i++) acc[i] = 0;
        e->Render(&acc[0], 0, n, 1.0f);
        if (done >= 0) {
            for (int i = 0; i < n; i++) {   // el mismo limitador que el mixer
                int l = acc[i * 2], r = acc[i * 2 + 1];
                int pk = l < 0 ? -l : l; const int ar = r < 0 ? -r : r; if (ar > pk) pk = ar;
                if (pk > 32767) { const float need = 32767.0f / (float)pk; if (need < lim) lim = need; }
                if (lim < 1.0f) { lim += (1.0f - lim) * recup; l = (int)((float)l * lim); r = (int)((float)r * lim); }
                if (l < -32768) l = -32768; if (l > 32767) l = 32767;
                if (r < -32768) r = -32768; if (r > 32767) r = 32767;
                out[i * 2] = (short)l; out[i * 2 + 1] = (short)r;
            }
            for (int i = 0; i < n * 2; i++) Put16(f, (unsigned)(unsigned short)out[i]);
        }
        done += n;
    }
    fclose(f);
    delete e;
    return true;
}

#else // ---------------- sin el modulo de audio: stubs ----------------

class W3dSong {};
class W3dBank {};
W3dSong* W3dSongLoad(const char*) { return 0; }
W3dBank* W3dBankLoad(const char*) { return 0; }
void W3dSongFree(W3dSong*) {}
void W3dBankFree(W3dBank*) {}
int  W3dSongPlay(W3dSong*, W3dBank*, float, bool) { return 0; }
void W3dSongStop(int, float) {}
void W3dSongSetVolume(int, float) {}
void W3dSongSetSpeed(int, float) {}
bool W3dSongPlaying(int) { return false; }
float W3dSongBeat(int) { return -1.0f; }
int  W3dSynthNote(W3dBank*, const char*, float, float, float, float) { return 0; }
void W3dSynthRelease(int) {}
void W3dSynthStopAll() {}
bool W3dSongRenderWav(W3dSong*, W3dBank*, const char*, float, int) { return false; }
int  W3dSynthActiveVoices() { return 0; }

#endif

} // namespace w3dEngine
