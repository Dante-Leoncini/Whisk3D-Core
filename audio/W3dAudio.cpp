#include "W3dAudio.h"
#include "W3dClipTiming.h"
#include "W3dAudioBackend.h"   // contrato compartido con los backends (firma verificada al compilar)
#include "base/w3dlog.h"       // el mixer dice si abrio o si el juego va mudo
#include "io/w3dFilesystem.h"   // leer el .wav por el Core (disco / pak / APK)
#include <vector>
#ifdef W3D_ENABLE_AUDIO
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>              // pow: los pasos de la envolvente se calculan al disparar la voz
// MP3: dr_mp3 (thirdparty/dr_libs, dominio publico / MIT-0; ver su LEEME.md). Desde MEMORIA (sin stdio): el archivo
// ya lo leyo ReadFileBytes (disco, pak o APK). No en Symbian: ahi el mp3 lo decodifica el hardware (W3dMusic) y un
// tema entero en PCM no entra en la RAM del N95. W3D_NO_MP3 lo apaga en cualquier otra plataforma.
#if !defined(W3D_SYMBIAN) && !defined(W3D_NO_MP3)
    #define W3D_MP3 1
    #define DR_MP3_IMPLEMENTATION
    #define DR_MP3_NO_STDIO
    #include "../thirdparty/dr_libs/dr_mp3.h"
#endif
#endif

// El mixer + el loader WAV son PORTABLES. El dispatcher (esta unidad) siempre compila:
// con el flag apagado son stubs no-op, asi la app enlaza sin backend ni dependencias.

namespace w3dEngine {

#ifdef W3D_ENABLE_AUDIO

// el contrato con el backend de salida vive en W3dAudioBackend.h (lo incluyen los dos lados)

// ---------------------------------------------------------------------------
//  Sonido = PCM 16-bit en SU rate y con SUS canales (1 o 2): el mixer lo lleva al suyo al mezclar (avanza 'paso'
//  muestras del sonido por muestra de salida). Antes se guardaba ya convertido a estereo al rate del mixer: un wav
//  mono de 22 kHz ocupaba el doble en un telefono a 22 kHz y 4 veces en una PC a 44,1 kHz.
// ---------------------------------------------------------------------------
class W3dSound {
public:
    short* pcm;   // interleaved (L,R,L,R... si canales = 2)
    int    frames;
    int    channels;   // 1 o 2
    int    rate;       // Hz del sonido (la voz avanza rate / rate del mixer muestras por muestra de salida)
    // PUNTOS DE LOOP del WAV (chunk 'smpl', el estandar de los editores de audio y de los streams de consola):
    // con loop, al pasar loopEnd la voz vuelve a loopStart (la INTRO de una musica suena una sola vez). En frames
    // del sonido; loopEnd <= 0 = sin puntos (el loop es el archivo entero, como siempre).
    int    loopStart, loopEnd;
    W3dSound() : pcm(0), frames(0), channels(2), rate(44100), loopStart(0), loopEnd(0) {}
    ~W3dSound() { delete[] pcm; }
};

// ---------------------------------------------------------------------------
//  Estado del mixer.
// ---------------------------------------------------------------------------
struct Voice {
    W3dSound* s;
    W3dClipTiming clip;
    double pos;     // frame actual (fraccional: el paso 'step' da el pitch)
    float step;     // avance por muestra de salida: 1.0 = pitch normal
    float vol;
    // RAMPA de salida (W3dSoundStopFade): ganancia extra 1..0 aplicada POR MUESTRA en el
    // mixer. fadeStep 0 = sin fade; > 0 = la voz baja linealmente y al llegar a 0 se
    // LIBERA sola. Cortar de golpe (active=false) clickea: la onda se corta en cualquier
    // amplitud; la rampa la lleva a cero antes (default ~5 ms, inaudible como fade).
    float fadeGain;
    float fadeStep;
    float gL, gR;   // paneo (W3dSoundPlayPitchPan): ganancia por canal, 1/1 = centro
    bool  loop;
    bool  active;
    int   id;
    // AGENDA en el reloj del mixer (frames mezclados desde que abrio): la voz arranca en la muestra 'inicio' y
    // empieza su rampa de salida en la muestra 'endAbs' (0 = sin agenda). Un secuenciador de musica dispara las notas
    // con anticipacion y suenan en la muestra exacta, sin depender de cuando corre el frame del juego
    unsigned long long start;
    unsigned long long endAbs;
    float fadeEnd;  // paso de la rampa agendada
    // ENVOLVENTE (W3dEnvelope): etapa 0 = sin envolvente (la ganancia es 1 y no cuesta nada); 1 ataque, 2 decaimiento,
    // 3 sostenido, 4 liberacion. El ataque SUMA por muestra; el resto MULTIPLICA (baja lineal en dB, como los chips)
    unsigned char envStage;
    float envLevel;
    float envAttack, envDecays, envSustain, envFall, envFrees;
    unsigned long long envRelease;   // muestra del reloj del mixer en que la nota se suelta sola (0 = no)
    float send;                      // lo que la voz manda a la reverb (0..1)
};

// 64: un secuenciador que imita una placa de sonido (Daytona USA: 2 MultiPCM x 28 slots = 56) suena entero; con 32
// las notas que llegaban con la placa llena se perdían (la voz "Gentlemen, start your engines" de la largada)
static const int MAX_VOICES = 64;
static Voice s_voices[MAX_VOICES];
static int   s_rate      = 44100;
// muestras del sonido que avanza la voz por muestra de salida (su rate llevado al del mixer, por el pitch)
static float StepOf(const W3dSound* s, float pitch) { return pitch * (float)s->rate / (float)s_rate; }
static float s_master    = 1.0f;
static int   s_nextId    = 1;
static bool  s_ready     = false;
// acumulador de mezcla en 32 bits (se reserva una vez; crece si el backend pide mas) y la
// ganancia del limitador de picos (1 = sin reduccion; baja de golpe al saturar y se recupera)
static int*  s_acc       = 0;
static int   s_accFrames = 0;
static float s_limGain   = 1.0f;
static bool  s_pause     = false;   // W3dAudioPause: el mixer saca silencio sin avanzar las voces
static unsigned long long s_clock = 0;   // frames MEZCLADOS (sin contar la pausa): el reloj de las agendas
static W3dAudioSourceFn s_source = 0;    // W3dAudioSource: lo que el juego genera por su cuenta (un stream)
static void* s_sourceUser = 0;
static W3dAudioSynthFn s_synth = 0;      // W3dAudioSynthHook: los chips del sintetizador (W3dSynth.cpp)
static void* s_synthUser = 0;

// ---------------------------------------------------------------------------
//  REVERB: una sala de Schroeder y Moorer (peines en paralelo con un pasa-bajos en la realimentacion -la cola pierde
//  agudos como en una sala de verdad- y despues pasa-todos en serie que la vuelven densa). Los largos son los de
//  Freeverb (Jezar, dominio publico) a 44100 Hz, escalados al rate del mixer; el canal derecho es un poco mas largo
//  (estereo). Todo en ENTEROS (coeficientes Q15): sin denormales y barato en un ARM sin FPU rapida. Entra el ENVIO de
//  cada voz (mono) y lo que sale se suma a la mezcla. nivel 0 = no se procesa
// ---------------------------------------------------------------------------
enum { REV_COMBS = 6, REV_PASATODOS = 2 };
static const int kRevComb[REV_COMBS] = { 1116, 1188, 1277, 1356, 1422, 1491 };
static const int kRevPasses[REV_PASATODOS] = { 556, 441 };
static const int kRevSeparation = 23;
struct RevComb { int* buf; int length, pos, filter; };
struct RevPasses  { int* buf; int length, pos; };
static RevComb s_comb[2][REV_COMBS];
static RevPasses  s_passes[2][REV_PASATODOS];
static bool s_revList = false;      // buffers armados (al rate del mixer)
static int  s_revFeedback = 0;      // realimentacion de los peines (Q15)
static int  s_revAm1 = 0, s_revAm2 = 32768;   // amortiguacion: filtro = salida * am2 + filtro * am1 (Q15)
static int  s_revLevel = 0;         // lo que se suma (Q15, ya con la escala de la salida)
static int  s_revRest = 0;          // muestras seguidas sin envio: pasada la cola, no se procesa
static int* s_send = 0;             // el envio de las voces, mono (por frame del buffer)
static int  s_sendFrames = 0;

// ---------------------------------------------------------------------------
//  WAV: parseo desde memoria -> PCM 16-bit con sus canales (mas de 2: los dos primeros) y su rate.
// ---------------------------------------------------------------------------
static unsigned int rdU32(const unsigned char* p) { return p[0] | (p[1]<<8) | (p[2]<<16) | ((unsigned)p[3]<<24); }
static unsigned int rdU16(const unsigned char* p) { return p[0] | (p[1]<<8); }

// lee la muestra (canal c, frame f) de un PCM crudo como short.
static short srcSample(const unsigned char* data, int frames, int channels, int bits, int f, int c) {
    if (f < 0) f = 0; if (f >= frames) f = frames - 1;
    if (c >= channels) c = channels - 1;
    const unsigned char* p = data + ((size_t)f * channels + c) * (bits / 8);
    if (bits == 8) return (short)(((int)p[0] - 128) << 8);   // 8-bit unsigned -> 16-bit signed
    return (short)(short)rdU16(p);                            // 16-bit signed LE
}

static W3dSound* decodeWav(const unsigned char* b, size_t len) {
    if (len < 44 || memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WAVE", 4) != 0) return 0;
    int channels = 0, srcRate = 0, bits = 0;
    const unsigned char* data = 0; size_t dataLen = 0;
    long smplStart = -1, smplEnd = -1;
    size_t off = 12;
    while (off + 8 <= len) {
        const unsigned char* id = b + off;
        unsigned int csz = rdU32(b + off + 4);
        const unsigned char* body = b + off + 8;
        if (memcmp(id, "fmt ", 4) == 0 && csz >= 16 && off + 8 + 16 <= len) {   // el cuerpo (16 bytes) tiene que ENTRAR en el buffer
            if (rdU16(body) != 1) return 0;           // solo PCM sin comprimir
            channels = (int)rdU16(body + 2);
            srcRate  = (int)rdU32(body + 4);
            bits     = (int)rdU16(body + 14);
        } else if (memcmp(id, "smpl", 4) == 0 && csz >= 60 && off + 8 + 60 <= len && rdU32(body + 28) >= 1) {
            // el primer loop: [36] cue id, [40] tipo, [44] inicio, [48] fin (INCLUSIVE), en muestras del archivo
            smplStart = (long)rdU32(body + 44);
            smplEnd   = (long)rdU32(body + 48);
        } else if (memcmp(id, "data", 4) == 0) {
            data = body; dataLen = csz;
            if (off + 8 + dataLen > len) dataLen = len - (off + 8); // tolerar tamano pasado
        }
        off += 8 + csz + (csz & 1); // los chunks se alinean a 2
    }
    if (!data || channels < 1 || srcRate < 1 || (bits != 8 && bits != 16)) return 0;

    int srcFrames = (int)(dataLen / ((size_t)channels * (bits / 8)));
    if (srcFrames < 1) return 0;
    const int can = channels >= 2 ? 2 : 1;
    short* out = new short[(size_t)srcFrames * can];
    for (int i = 0; i < srcFrames; i++)
        for (int c = 0; c < can; c++) out[(size_t)i * can + c] = srcSample(data, srcFrames, channels, bits, i, c);
    W3dSound* s = new W3dSound();
    s->pcm = out; s->frames = srcFrames; s->channels = can; s->rate = srcRate;
    if (smplStart >= 0 && smplEnd > smplStart && smplEnd < srcFrames) {
        s->loopStart = (int)smplStart;
        s->loopEnd   = (int)(smplEnd + 1);   // exclusivo
        if (s->loopStart >= s->loopEnd) { s->loopStart = 0; s->loopEnd = 0; }
    }
    return s;
}

// MP3 -> el mismo W3dSound que un .wav: PCM de 16 bits (mono o estereo; mas canales se quedan con los dos primeros) a
// su rate de origen (el mixer remuestrea, como con el .wav). Se decodifica ENTERO al cargar: un minuto estereo a
// 44.1 kHz son ~10 MB de PCM (para la musica de una escena en la PC, nada; para el telefono, mejor un .wav corto).
// Lo reconoce por la FIRMA (una etiqueta ID3 o el sync de un frame MPEG), no por la extension: llegan bytes.
static W3dSound* decodeMp3(const unsigned char* b, size_t len) {
#ifdef W3D_MP3
    if (len < 4) return 0;
    const bool id3 = memcmp(b, "ID3", 3) == 0;
    const bool sync = b[0] == 0xFF && (b[1] & 0xE0) == 0xE0;
    if (!id3 && !sync) return 0;
    drmp3_config cfg; cfg.channels = 0; cfg.sampleRate = 0;
    drmp3_uint64 frames = 0;
    drmp3_int16* pcm = drmp3_open_memory_and_read_pcm_frames_s16(b, len, &cfg, &frames, NULL);
    if (!pcm) return 0;
    // (el W3dSound cuenta los frames en un int: mas de ~13 horas a 44.1 kHz no tiene sentido)
    if (frames < 1 || cfg.channels < 1 || cfg.sampleRate < 1 || frames > (drmp3_uint64)0x3FFFFFFF) {
        drmp3_free(pcm, NULL);
        return 0;
    }
    const int can = cfg.channels >= 2 ? 2 : 1;
    const size_t n = (size_t)frames;
    short* out = new short[n * (size_t)can];
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < can; c++) out[i * (size_t)can + (size_t)c] = pcm[i * (size_t)cfg.channels + (size_t)c];
    drmp3_free(pcm, NULL);
    W3dSound* s = new W3dSound();
    s->pcm = out; s->frames = (int)n; s->channels = can; s->rate = (int)cfg.sampleRate;
    return s;
#else
    (void)b; (void)len;
    return 0;
#endif
}

// ---------------------------------------------------------------------------
//  API publica
// ---------------------------------------------------------------------------
bool W3dAudioInit(int sampleRate) {
    if (s_ready) return true;
    s_rate = sampleRate > 0 ? sampleRate : 44100;
    for (int i = 0; i < MAX_VOICES; i++) s_voices[i].active = false;
    if (!s_acc) { s_accFrames = 8192; s_acc = new int[(size_t)s_accFrames * 2]; }
    s_limGain = 1.0f;
    s_ready = W3dAudioBackendInit(s_rate);
    // QUE QUEDE DICHO: sin mixer abierto, sound() ni siquiera intenta leer el .wav
    // (W3dSoundLoad corta en s_ready). Un juego mudo por esto no dejaba NINGUNA
    // pista en el log y parecia "faltan los sonidos en el paquete".
    if (s_ready) w3dLogf("[audio] mixer abierto a %d Hz", s_rate);
    else         w3dLogfE("[audio] no pude abrir el dispositivo: el juego va MUDO "
                          "(sonido() no va a cargar ningun .wav)");
    return s_ready;
}

void W3dAudioShutdown() {
    if (!s_ready) return;
    W3dAudioBackendShutdown();
    s_ready = false;
}

W3dSound* W3dSoundLoadMemory(const void* bytes, size_t len) {
    if (!s_ready) return 0;
    W3dSound* s = decodeWav((const unsigned char*)bytes, len);
    if (!s) s = decodeMp3((const unsigned char*)bytes, len);   // (.wav o .mp3: lo dice la firma, no la extension)
    return s;
}

// Genera un tono de onda CUADRADA (beep estilo WhiskPaddle) como W3dSound, al rate del mixer. freq en Hz,
// dur en ms, vol 0..1. COPYRIGHT-FREE por construccion (matematica pura, sin samples de nadie). Con un
// fade de ~5ms al entrar/salir para que no "clickee". El caller lo cachea (no regenerar cada frame).
W3dSound* W3dSoundBeep(float freq, int ms, float vol) {
    if (!s_ready) return 0;
    if (freq < 1.0f) freq = 1.0f;
    if (ms < 1) ms = 1;
    if (vol < 0.0f) vol = 0.0f; if (vol > 1.0f) vol = 1.0f;
    int frames = (int)((long)ms * s_rate / 1000);
    if (frames < 1) frames = 1;
    W3dSound* s = new W3dSound();
    s->pcm = new short[frames];
    s->frames = frames; s->channels = 1; s->rate = s_rate;
    float period = (float)s_rate / freq;      // muestras por ciclo
    int fade = s_rate / 200; if (fade < 1) fade = 1;   // ~5 ms
    for (int i = 0; i < frames; i++) {
        float phase = (float)i / period;
        float sq = ((phase - (float)(int)phase) < 0.5f) ? 1.0f : -1.0f;   // onda cuadrada
        float g = vol;
        if (i < fade) g *= (float)i / (float)fade;                       // fade in
        if (i > frames - fade) g *= (float)(frames - i) / (float)fade;   // fade out
        short v = (short)(sq * g * 9000.0f);   // ~0.27 de escala: fuerte pero no satura al mezclar voces
        s->pcm[i] = v;
    }
    return s;
}

W3dSound* W3dSoundLoad(const char* path) {
    if (!s_ready) return 0;   // igual que LoadMemory: sin mixer abierto el resample usaria un rate falso
    if (!path || !*path) return 0;
    // POR LA ABSTRACCION DEL CORE (ReadFileBytes) y no con fopen: un .wav puede
    // venir de un archivo suelto, del PAK embebido (assets empaquetados) o de
    // ADENTRO DEL APK, donde NO existe como archivo y el fopen falla siempre.
    // Era el motivo de que el juego de Android estuviera mudo con los .wav
    // perfectamente empaquetados adentro del APK.
    std::vector<unsigned char> data;
    if (!w3dFileSystem::ReadFileBytes(std::string(path), data) || data.empty()) {
        w3dLogfW("[audio] no pude leer '%s' (no esta ni en el disco, ni en el pak, ni en los assets)", path);
        return 0;
    }
    return decodeWav(&data[0], data.size());
}

void W3dSoundFree(W3dSound* s) {
    if (!s) return;
    if (s_ready) {
        W3dAudioBackendLock();
        for (int i = 0; i < MAX_VOICES; i++)
            if (s_voices[i].active && s_voices[i].s == s) s_voices[i].active = false;
        W3dAudioBackendUnlock();
    }
    delete s;
}

int W3dSoundPlay(W3dSound* s, float volume, bool loop) {
    return W3dSoundPlayPitch(s, volume, loop, 1.0f);
}

int W3dSoundPlayPitch(W3dSound* s, float volume, bool loop, float pitch) {
    return W3dSoundPlayPitchPan(s, volume, loop, pitch, 0.0f);
}

int W3dSoundPlayPitchPan(W3dSound* s, float volume, bool loop, float pitch, float pan) {
    return W3dSoundPlayAt(s, volume, loop, pitch, pan, -1.0);
}

double W3dAudioClock() {
    if (!s_ready) return 0.0;
    W3dAudioBackendLock();
    const double t = (double)s_clock / (double)s_rate;
    W3dAudioBackendUnlock();
    return t;
}

double W3dAudioPlaybackClock(double* mixedClock) {
    if (!s_ready) {
        if (mixedClock) *mixedClock = 0.0;
        return 0.0;
    }
    W3dAudioBackendLock();
    const double mixed = (double)s_clock / (double)s_rate;
    double played = mixed;
#ifdef W3D_SYMBIAN
    static double last = 0.0;
    played = mixed - W3dAudioBackendQueuedSeconds();
    // Hardware feedback can have buffer-sized granularity.
    if (played < last) played = last;
    if (played > mixed) played = mixed;
    last = played;
#endif
    if (mixedClock) *mixedClock = mixed;
    W3dAudioBackendUnlock();
    return played;
}

int W3dSoundPlayAt(W3dSound* s, float volume, bool loop, float pitch, float pan, double inSeg) {
    return W3dSoundPlayEnv(s, volume, loop, pitch, pan, inSeg, 0, 0.0f);
}

// los pasos por muestra de una envolvente (los pow se hacen aca, al disparar; el mixer solo suma y multiplica)
static void BuildEnvelope(Voice& v, const W3dEnvelope* e) {
    v.envStage = 0; v.envLevel = 1.0f; v.envRelease = 0;
    v.envAttack = 0.0f; v.envDecays = 0.0f; v.envSustain = 1.0f; v.envFall = 1.0f; v.envFrees = 0.0f;
    if (!e) return;
    const double r = (double)s_rate;
    float sustain = e->held; if (sustain < 0.0f) sustain = 0.0f; if (sustain > 1.0f) sustain = 1.0f;
    v.envSustain = sustain;
    if (e->attack > 0.0f) v.envAttack = (float)(1.0 / ((double)e->attack * r));
    if (e->decay > 0.0f && sustain < 1.0f)
        v.envDecays = (float)pow(sustain > 0.001f ? (double)sustain : 0.001, 1.0 / ((double)e->decay * r));
    if (e->fall > 0.0f) v.envFall = (float)pow(0.001, 1.0 / ((double)e->fall * r));
    v.envFrees = (float)pow(0.001, 1.0 / ((double)(e->release > 0.0f ? e->release : 0.005f) * r));
    if (e->duration > 0.0f) {
        const unsigned long long from = v.start > s_clock ? v.start : s_clock;
        v.envRelease = from + (unsigned long long)((double)e->duration * r + 0.5);
        if (v.envRelease < 1) v.envRelease = 1;
    }
    if (v.envAttack > 0.0f)     { v.envStage = 1; v.envLevel = 0.0f; }
    else if (v.envDecays > 0.0f) { v.envStage = 2; v.envLevel = 1.0f; }
    else                        { v.envStage = 3; v.envLevel = sustain; }
}

int W3dSoundPlayEnv(W3dSound* s, float volume, bool loop, float pitch, float pan, double inSeg,
                    const W3dEnvelope* env, float sendReverb, float sourceSeconds) {
    if (!s_ready || !s) return 0;
    if (pitch < 0.05f) pitch = 0.05f; if (pitch > 8.0f) pitch = 8.0f;   // limites sanos
    if (pan < -1.0f) pan = -1.0f; if (pan > 1.0f) pan = 1.0f;
    int id = 0;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++) {
        if (!s_voices[i].active) {
            Voice& v = s_voices[i];
            v.clip = W3dClipTiming();
            v.s = s; v.pos = sourceSeconds > 0.0f ? (double)sourceSeconds * s->rate : 0.0f; v.step = StepOf(s, pitch); v.vol = volume; v.loop = loop; v.active = true;
            v.fadeGain = 1.0f; v.fadeStep = 0.0f;   // sin rampa: la voz suena a su volumen
            v.gL = pan > 0.0f ? 1.0f - pan : 1.0f;  // el lado fuerte a 1, el otro atenuado
            v.gR = pan < 0.0f ? 1.0f + pan : 1.0f;
            v.id = id = s_nextId++;
            if (s_nextId <= 0) s_nextId = 1;
            v.start  = (inSeg > 0.0) ? (unsigned long long)(inSeg * (double)s_rate + 0.5) : 0;
            v.endAbs = 0; v.fadeEnd = 0.0f;
            BuildEnvelope(v, env);
            v.send = sendReverb < 0.0f ? 0.0f : (sendReverb > 1.0f ? 1.0f : sendReverb);
            break;
        }
    }
    W3dAudioBackendUnlock();
    return id;
}

void W3dSoundStop(int voice) {
    if (!s_ready || voice <= 0) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) s_voices[i].active = false;
    W3dAudioBackendUnlock();
}

// corta la voz con una RAMPA lineal de 'fadeSeg' segundos (<= 0 -> ~5 ms, el minimo
// anti-click). La rampa corre en el MIXER, por muestra, desde la ganancia ACTUAL de la
// voz (llamarlo dos veces no la "sube" de vuelta); al llegar a 0 la voz se libera sola.
// Pensado para notas SOSTENIDAS (samples en loop) del secuenciador de musica en lua.
void W3dSoundStopFade(int voice, float fadeSeg) {
    W3dSoundStopFadeAt(voice, fadeSeg, -1.0);
}

// la rampa de salida AGENDADA en el reloj del mixer (inSeg <= 0: ya). Una voz agendada que todavia no arranco y se
// corta ya, no suena nunca.
void W3dSoundStopFadeAt(int voice, float fadeSeg, double inSeg) {
    if (!s_ready || voice <= 0) return;
    if (fadeSeg <= 0.0f) fadeSeg = 0.005f;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) {
            Voice& v = s_voices[i];
            if (inSeg > 0.0) {
                float frames = fadeSeg * (float)s_rate;
                if (frames < 1.0f) frames = 1.0f;
                v.endAbs = (unsigned long long)(inSeg * (double)s_rate + 0.5);
                if (v.endAbs < 1) v.endAbs = 1;
                v.fadeEnd = 1.0f / frames;
                continue;
            }
            if (v.start > s_clock) { v.active = false; continue; }
            float frames = fadeSeg * (float)s_rate;
            if (frames < 1.0f) frames = 1.0f;
            float step = v.fadeGain / frames;   // llega a 0 en fadeSeg desde el gain actual
            if (step > v.fadeStep) v.fadeStep = step;   // un fade MAS corto que el que ya corre, manda
            if (v.fadeStep <= 0.0f) v.fadeStep = step;
        }
    W3dAudioBackendUnlock();
}

// soltar la nota: la envolvente pasa a su liberacion. Sin envolvente, la rampa corta de siempre
void W3dSoundRelease(int voice) {
    if (!s_ready || voice <= 0) return;
    bool noEnvelope = false;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) {
            if (s_voices[i].envStage) { s_voices[i].envStage = 4; s_voices[i].envRelease = 0; }
            else noEnvelope = true;
        }
    W3dAudioBackendUnlock();
    if (noEnvelope) W3dSoundStopFade(voice, 0.005f);
}

void W3dSoundSetSend(int voice, float send) {
    if (!s_ready || voice <= 0) return;
    if (send < 0.0f) send = 0.0f; if (send > 1.0f) send = 1.0f;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) s_voices[i].send = send;
    W3dAudioBackendUnlock();
}

// arma los buffers de la reverb (una vez, al rate del mixer) y fija la sala. Los buffers se piden aca (hilo del juego)
// y se cuelgan bajo el lock: el hilo de audio nunca reserva memoria
void W3dAudioReverb(float room, float damping, float level) {
    if (!s_ready) return;
    if (room < 0.0f) room = 0.0f; if (room > 1.0f) room = 1.0f;
    if (damping < 0.0f) damping = 0.0f; if (damping > 1.0f) damping = 1.0f;
    if (level < 0.0f) level = 0.0f; if (level > 1.0f) level = 1.0f;
    if (!s_revList && level > 0.0f) {
        RevComb pe[2][REV_COMBS];
        RevPasses pa[2][REV_PASATODOS];
        for (int c = 0; c < 2; c++) {
            for (int k = 0; k < REV_COMBS; k++) {
                int n = (int)((long)(kRevComb[k] + c * kRevSeparation) * s_rate / 44100); if (n < 8) n = 8;
                pe[c][k].buf = new int[n]; memset(pe[c][k].buf, 0, sizeof(int) * (size_t)n);
                pe[c][k].length = n; pe[c][k].pos = 0; pe[c][k].filter = 0;
            }
            for (int k = 0; k < REV_PASATODOS; k++) {
                int n = (int)((long)(kRevPasses[k] + c * kRevSeparation) * s_rate / 44100); if (n < 4) n = 4;
                pa[c][k].buf = new int[n]; memset(pa[c][k].buf, 0, sizeof(int) * (size_t)n);
                pa[c][k].length = n; pa[c][k].pos = 0;
            }
        }
        W3dAudioBackendLock();
        memcpy(s_comb, pe, sizeof(pe));
        memcpy(s_passes, pa, sizeof(pa));
        s_revList = true;
        W3dAudioBackendUnlock();
    }
    // los valores de Freeverb: realimentacion 0.7..0.98, amortiguacion hasta 0.4; la entrada entra a 0.02 (6 peines).
    // La salida va por 9: con nivel 1 la cola de un sonido de banda ancha suena tan fuerte como lo que se le mando
    // (medido con ruido: con 3, la de Freeverb, quedaba 10 dB abajo). Asi un envio de -15 dB (el de un anillo en la
    // Dreamcast) se oye a -15 dB, como con el DSP del chip
    const float feedback = 0.7f + 0.28f * room;
    const float am = 0.4f * damping;
    W3dAudioBackendLock();
    s_revFeedback = (int)(feedback * 32768.0f);
    s_revAm1 = (int)(am * 32768.0f);
    s_revAm2 = 32768 - s_revAm1;
    s_revLevel = (int)(level * 9.0f * 32768.0f);
    W3dAudioBackendUnlock();
}

int W3dAudioRate() { return s_ready ? s_rate : 0; }

void W3dSoundStopAll() {
    if (!s_ready) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++) s_voices[i].active = false;
    W3dAudioBackendUnlock();
}

void W3dAudioPause(bool pause) {
    if (!s_ready) return;
    W3dAudioBackendLock();
    s_pause = pause;
    W3dAudioBackendUnlock();
}
bool W3dAudioPaused() { return s_pause; }

void W3dSoundClipVolume(int voice, float volume, const W3dClipTiming& timing) {
    if (!s_ready || voice <= 0) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; ++i) {
        Voice& v = s_voices[i];
        if (!v.active || v.id != voice) continue;
        v.vol = volume;
        v.clip = timing;
        break;
    }
    W3dAudioBackendUnlock();
}

void W3dSoundSetVolume(int voice, float volume) {
    if (!s_ready || voice <= 0) return;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) s_voices[i].vol = volume;
    W3dAudioBackendUnlock();
}

void W3dSoundSetPitch(int voice, float pitch) {
    if (!s_ready || voice <= 0) return;
    if (pitch < 0.05f) pitch = 0.05f; if (pitch > 8.0f) pitch = 8.0f;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) s_voices[i].step = StepOf(s_voices[i].s, pitch);
    W3dAudioBackendUnlock();
}

// la posicion de la voz en segundos del sonido (ver W3dAudio.h): el reloj maestro para
// sincronizar animacion con audio. pos esta en frames DEL SONIDO, asi que pos / su rate = segundos del wav.
float W3dSoundPos(int voice) {
    if (!s_ready || voice <= 0) return -1.0f;
    float seg = -1.0f;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) { seg = s_voices[i].pos / (float)s_voices[i].s->rate; break; }
    W3dAudioBackendUnlock();
    return seg;
}

void W3dSoundSetPan(int voice, float pan) {
    if (pan < -1.0f) pan = -1.0f; if (pan > 1.0f) pan = 1.0f;
    W3dSoundSetGains(voice, pan > 0.0f ? 1.0f - pan : 1.0f, pan < 0.0f ? 1.0f + pan : 1.0f);
}
void W3dSoundSetGains(int voice, float gL, float gR) {
    if (!s_ready || voice <= 0) return;
    if (gL < 0.0f) gL = 0.0f; if (gL > 1.0f) gL = 1.0f; if (gR < 0.0f) gR = 0.0f; if (gR > 1.0f) gR = 1.0f;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) { s_voices[i].gL = gL; s_voices[i].gR = gR; }
    W3dAudioBackendUnlock();
}
float W3dSoundDuration(const W3dSound* s) {
    return (s && s->rate > 0) ? (float)s->frames / (float)s->rate : 0.0f;
}
W3dSound* W3dSoundCrop(const W3dSound* s, float from, float until) {
    if (!s || !s->pcm || s->frames <= 0 || s->rate <= 0) return 0;
    int a = (int)(from * (float)s->rate), b = (until > 0.0f) ? (int)(until * (float)s->rate) : s->frames;
    if (a < 0) a = 0; if (b > s->frames) b = s->frames;
    if (b - a < 1) return 0;
    W3dSound* r = new W3dSound();
    r->frames = b - a; r->channels = s->channels; r->rate = s->rate;
    r->pcm = new short[(size_t)r->frames * r->channels];
    memcpy(r->pcm, s->pcm + (size_t)a * s->channels, (size_t)r->frames * r->channels * sizeof(short));
    return r;
}
void W3dSoundPeaks(const W3dSound* s, int n, float* peaks) {
    if (!peaks || n <= 0) return;
    for (int i = 0; i < n; i++) peaks[i] = 0.0f;
    if (!s || !s->pcm || s->frames <= 0) return;
    for (int i = 0; i < n; i++) {
        const long a = (long)((double)i * s->frames / n), b = (long)((double)(i + 1) * s->frames / n);
        int m = 0;
        for (long f = a; f < b && f < s->frames; f++)
            for (int c = 0; c < s->channels; c++) { int v = s->pcm[(size_t)f * s->channels + c]; if (v < 0) v = -v; if (v > m) m = v; }
        peaks[i] = (float)m / 32767.0f;
    }
}
void W3dSoundSetPos(int voice, float seg) {
    if (!s_ready || voice <= 0) return;
    if (seg < 0.0f) seg = 0.0f;
    W3dAudioBackendLock();
    for (int i = 0; i < MAX_VOICES; i++)
        if (s_voices[i].active && s_voices[i].id == voice) s_voices[i].pos = seg * (float)s_voices[i].s->rate;
    W3dAudioBackendUnlock();
}

void W3dAudioMasterVolume(float v) { s_master = v < 0 ? 0 : (v > 1 ? 1 : v); }

// volumen del JUEGO (0..1): un SEGUNDO escalar, independiente del master de usuario, para que el apply() del
// volumen de usuario no lo pise. Lo setea la tarjeta Juego (0..100 -> /100) y se aplica al abrir el .w3d.
static float s_game = 1.0f;
void W3dAudioGameVolume(float v) { s_game = v < 0 ? 0 : (v > 1 ? 1 : v); }

// un producto Q15 REDONDEADO al mas cercano: con '>> 15' solo (hacia abajo) la realimentacion de los peines junta un
// sesgo negativo y la cola termina en una continua que no se apaga nunca
static inline int Q15(long long x) { return (int)((x + 16384) >> 15); }
// la senal de la reverb va con 8 bits de FRACCION (x256): con enteros justos, el redondeo deja una banda muerta donde
// la realimentacion ya no achica la senal y los peines quedan oscilando para siempre (un "ciclo limite": a -50 dB, a
// la frecuencia de lo ultimo que sono). Con la fraccion, esa banda queda debajo del bit menos significativo de la salida
enum { REV_FRAC = 8 };

// la REVERB sobre el envio de este buffer, sumada a la mezcla (ver arriba). Pasada la cola sin envio no se procesa
static void ReverbMix(int* acc, const int* send, int frames) {
    bool hasSend = false;
    for (int i = 0; i < frames && !hasSend; i++) hasSend = send[i] != 0;
    if (hasSend) s_revRest = 0;
    else {
        if (s_revRest > s_rate * 8) return;   // la cola ya se apago (8 s alcanzan para la sala mas larga)
        s_revRest += frames;
    }
    for (int i = 0; i < frames; i++) {
        const int ent = Q15((long long)send[i] * (655 << REV_FRAC));   // 0.02, con la fraccion
        for (int c = 0; c < 2; c++) {
            int sal = 0;
            for (int k = 0; k < REV_COMBS; k++) {
                RevComb& p  = s_comb[c][k];
                const int o = p.buf[p.pos];
                p.filter = Q15((long long)o * s_revAm2 + (long long)p.filter * s_revAm1);
                p.buf[p.pos] = ent + Q15((long long)p.filter * s_revFeedback);
                if (++p.pos >= p.length) p.pos = 0;
                sal += o;
            }
            for (int k = 0; k < REV_PASATODOS; k++) {
                RevPasses& a = s_passes[c][k];
                const int bo = a.buf[a.pos];
                a.buf[a.pos] = sal + bo / 2;   // (division: simetrica, sin sesgo)
                sal = bo - sal;
                if (++a.pos >= a.length) a.pos = 0;
            }
            acc[i * 2 + c] += (int)(((long long)sal * s_revLevel + (1LL << (14 + REV_FRAC))) >> (15 + REV_FRAC));
        }
    }
}

#ifndef W3D_MIX_FLOAT
// LA VOZ COMUN (sin envolvente ni envio a la reverb: los efectos y las notas de un juego), en ENTEROS: la posicion en
// 16.16, la interpolacion lineal en Q15 y la ganancia en Q14, por tramos de hasta 32 muestras (la rampa de salida se
// interpola dentro del tramo). Lo que en el camino general se mira en cada muestra (el fin de la vuelta, la rampa
// agendada, el fin de la rampa) aca se mira una vez por tramo: el tramo termina justo antes. Suena igual que el camino
// general (que sigue para las voces con envolvente o reverb); en el N95 el VFP convertia float <-> int varias veces por
// muestra y voz, y el hilo del sonido se comia un cuarto de la CPU. (-DW3D_MEZCLA_FLOAT: todo por el camino general)
static void MixWholeVoice(Voice& v, int* acc, int i0, int frames, float g) {
    const short* p = v.s->pcm;
    const bool mono = v.s->channels == 1;
    const int fr = v.s->frames;
    const bool withPoints = v.loop && v.s->loopEnd > 0;
    const int endTurn   = withPoints ? v.s->loopEnd : fr;
    const int startTurn = withPoints ? v.s->loopStart : 0;
    const bool loop = v.loop && fr > 0;
    int pos = (int)v.pos;
    unsigned frac = (unsigned)((v.pos - pos) * 65536.0f) & 0xFFFFu;
    const unsigned step = (unsigned)(v.step * 65536.0f + 0.5f);
    // (la ganancia en Q14: 4 = el tope sin desbordar 32 bits con una muestra de 16)
    float gl = g * v.gL, gr = g * v.gR;
    if (gl > 3.99f) gl = 3.99f;
    if (gr > 3.99f) gr = 3.99f;
    int i = i0;
    while (i < frames) {
        int n = frames - i;
        if (n > 32) n = 32;
        // la rampa agendada: empieza en su muestra
        if (v.endAbs) {
            const unsigned long long now = s_clock + (unsigned long long)i;
            if (now >= v.endAbs) {
                if (v.fadeStep <= 0.0f || v.fadeEnd > v.fadeStep) v.fadeStep = v.fadeEnd * v.fadeGain;
                v.endAbs = 0;
            } else if (v.endAbs - now < (unsigned long long)n) n = (int)(v.endAbs - now);
        }
        // el fin de la vuelta (o del sonido)
        if (pos >= endTurn) {
            if (loop) {
                pos -= endTurn - startTurn;
                if (pos < 0 || pos >= fr) { pos = startTurn; frac = 0; }
            } else { v.active = false; break; }
        }
        // las muestras en que la siguiente (la de interpolar) todavia es pos + 1; la del borde va sola
        bool border = false;
        if (pos + 1 >= endTurn) { n = 1; border = true; }
        else if (step > 0) {
            const long long missing = ((long long)(endTurn - 1 - pos) << 16) - (long long)frac;
            const long long k = (missing + step - 1) / step;
            if (k < n) n = (int)k;
        }
        // la rampa de salida: termina la voz en este tramo?
        const float fg0 = v.fadeGain;
        bool finishes = false;
        if (v.fadeStep > 0.0f && fg0 - v.fadeStep * (float)n <= 0.0f) {
            int m = (int)(fg0 / v.fadeStep);
            if (fg0 - v.fadeStep * (float)m > 0.0f) m++;
            if (m < 1) m = 1;
            if (m < n) n = m;
            finishes = true;
        }
        int gL0 = (int)(gl * fg0 * 16384.0f), gR0 = (int)(gr * fg0 * 16384.0f);
        const int dL = v.fadeStep > 0.0f ? (int)(gl * v.fadeStep * 16384.0f) : 0;
        const int dR = v.fadeStep > 0.0f ? (int)(gr * v.fadeStep * 16384.0f) : 0;
        int* a = acc + i * 2;
        if (mono) {
            for (int j = 0; j < n; j++) {
                const int s0 = p[pos];
                const int s1 = border ? p[loop ? startTurn : pos] : p[pos + 1];
                const int s = s0 + (((s1 - s0) * (int)(frac >> 1)) >> 15);
                a[0] += (s * gL0) >> 14;
                a[1] += (s * gR0) >> 14;
                a += 2;
                gL0 -= dL; gR0 -= dR;
                frac += step; pos += (int)(frac >> 16); frac &= 0xFFFFu;
            }
        } else {
            for (int j = 0; j < n; j++) {
                const int q1 = border ? (loop ? startTurn : pos) : pos + 1;
                const int l0 = p[pos * 2], l1 = p[q1 * 2], r0 = p[pos * 2 + 1], r1 = p[q1 * 2 + 1];
                const int f = (int)(frac >> 1);
                a[0] += ((l0 + (((l1 - l0) * f) >> 15)) * gL0) >> 14;
                a[1] += ((r0 + (((r1 - r0) * f) >> 15)) * gR0) >> 14;
                a += 2;
                gL0 -= dL; gR0 -= dR;
                frac += step; pos += (int)(frac >> 16); frac &= 0xFFFFu;
            }
        }
        if (v.fadeStep > 0.0f) v.fadeGain = fg0 - v.fadeStep * (float)n;
        i += n;
        if (finishes) { v.active = false; break; }
    }
    v.pos = (double)pos + (double)frac / 65536.0;
}
#endif

// La MEZCLA (corre en el hilo de audio, bajo la exclusion del backend; W3dAudioRecord la llama igual):
// 1) cada voz se suma a un acumulador de 32 bits (sin recortar por voz) leyendo el PCM con interpolacion LINEAL entre
//    la muestra actual y la siguiente (pitch fraccional limpio), por su volumen, su rampa de salida, su ENVOLVENTE y
//    su paneo; lo que manda a la reverb (su ENVIO) va a otro acumulador, mono;
// 2) la REVERB procesa ese envio y lo suma;
// 3) la suma pasa por un LIMITADOR de picos: si un frame supera el rango de 16 bits, la ganancia baja en el acto a lo
//    justo y despues se recupera en ~0.3 s. Muchas voces a la vez (musica secuenciada) no saturan ni distorsionan.
static void Mix(short* out, int frames) {
    if (frames > s_accFrames || !s_acc) {
        delete[] s_acc; s_accFrames = frames; s_acc = new int[(size_t)frames * 2];
    }
    if (frames > s_sendFrames || !s_send) {
        delete[] s_send; s_sendFrames = frames; s_send = new int[(size_t)frames];
    }
    int* acc = s_acc;
    int* send = s_send;
    for (int i = 0; i < frames * 2; i++) acc[i] = 0;
    for (int i = 0; i < frames; i++) send[i] = 0;
    const bool withReverb = s_revList && s_revLevel > 0;
    for (int vi = 0; vi < MAX_VOICES; vi++) {
        Voice& v = s_voices[vi];
        if (!v.active) continue;
        float g = v.vol * s_master * s_game;
        const short* p = v.s->pcm;
        const bool mono = v.s->channels == 1;
        int fr = v.s->frames;
        // con puntos de loop (smpl): la voz en loop termina su vuelta en loopEnd y vuelve a loopStart
        const bool withPoints = v.loop && v.s->loopEnd > 0;
        const int endTurn   = withPoints ? v.s->loopEnd : fr;
        const int startTurn = withPoints ? v.s->loopStart : 0;
        const bool rules = withReverb && v.send > 0.0f;
        double fpos = v.pos;
        int i0 = 0;
        if (v.start > s_clock) {
            const unsigned long long missing = v.start - s_clock;
            if (missing >= (unsigned long long)frames) continue;      // arranca en otro buffer
            i0 = (int)missing;
        }
        // The editor can miss a whole transition. Apply both sides in the
        // mixer and stop at the exact cut, even with no UI ticks in between.
        int until = frames;
        if (v.clip.end && v.clip.end <= (long long)s_clock + frames) {
            until = (int)(v.clip.end - (long long)s_clock);
            v.active = false;
            if (until <= i0) continue;
        }
        const bool fading = v.clip.Fading((long long)s_clock + i0, (long long)s_clock + until);
#ifndef W3D_MIX_FLOAT
        if (!v.envStage && !rules && !fading) { MixWholeVoice(v, acc, i0, until, g); continue; }
#endif
        for (int i = i0; i < until; i++) {
            if (v.endAbs && s_clock + (unsigned long long)i >= v.endAbs) {   // la rampa agendada empieza en esta muestra
                if (v.fadeStep <= 0.0f || v.fadeEnd > v.fadeStep) v.fadeStep = v.fadeEnd * v.fadeGain;
                v.endAbs = 0;
            }
            int pos = (int)fpos;
            if (pos >= endTurn) {
                if (v.loop && fr > 0) {
                    fpos -= endTurn - startTurn; pos = (int)fpos;
                    if (pos < 0 || pos >= fr) { fpos = (float)startTurn; pos = startTurn; }
                }
                else                  { v.active = false; break; }
            }
            // la muestra siguiente para interpolar: en loop, pasado el final de la vuelta sigue el inicio
            int pos1 = pos + 1;
            if (pos1 >= endTurn) pos1 = v.loop ? startTurn : pos;
            const float fr1 = (float)(fpos - pos);
            // ganancia = volumen * master * la RAMPA de salida (W3dSoundStopFade) * la ENVOLVENTE * el paneo. La rampa
            // y la envolvente avanzan POR MUESTRA: sin click aunque el buffer del backend sea grande. Sin rampa ni
            // envolvente pedidas, valen 1
            float gg = g * v.fadeGain;
            if (fading) {
                const long long sample = (long long)s_clock + i;
                if (sample < v.clip.in.end) gg *= v.clip.in.Gain(sample);
                if (v.clip.out.end && sample >= v.clip.out.start) gg *= 1.0f - v.clip.out.Gain(sample);
            }
            if (v.envStage) {
                if (v.envRelease && s_clock + (unsigned long long)i >= v.envRelease) { v.envStage = 4; v.envRelease = 0; }
                switch (v.envStage) {
                case 1:
                    v.envLevel += v.envAttack;
                    if (v.envLevel >= 1.0f) {
                        v.envLevel = 1.0f;
                        if (v.envDecays > 0.0f) v.envStage = 2;
                        else { v.envStage = 3; v.envLevel = v.envSustain; }
                    }
                    break;
                case 2:
                    v.envLevel *= v.envDecays;
                    if (v.envLevel <= v.envSustain || v.envLevel < 0.001f) {
                        if (v.envLevel < v.envSustain) v.envLevel = v.envSustain;
                        v.envStage = 3;
                    }
                    break;
                case 3: v.envLevel *= v.envFall; break;
                default: v.envLevel *= v.envFrees; break;
                }
                if (v.envStage >= 3 && v.envLevel < 0.001f) { v.active = false; break; }   // bajo -60 dB: voz libre
                gg *= v.envLevel;
            }
            float l0, l1, r0, r1;
            if (mono) { l0 = r0 = (float)p[pos]; l1 = r1 = (float)p[pos1]; }
            else {
                l0 = (float)p[pos * 2];     l1 = (float)p[pos1 * 2];
                r0 = (float)p[pos * 2 + 1]; r1 = (float)p[pos1 * 2 + 1];
            }
            const float l = (l0 + (l1 - l0) * fr1) * gg * v.gL;
            const float r = (r0 + (r1 - r0) * fr1) * gg * v.gR;
            acc[i * 2]     += (int)l;
            acc[i * 2 + 1] += (int)r;
            if (rules) send[i] += (int)((l + r) * 0.5f * v.send);
            fpos += v.step;   // paso fraccional = pitch (1.0 en W3dSoundPlay clasico)
            if (v.fadeStep > 0.0f) {
                v.fadeGain -= v.fadeStep;
                if (v.fadeGain <= 0.0f) { v.active = false; break; }   // rampa terminada: voz libre
            }
        }
        v.pos = fpos;
    }
    if (s_synth) s_synth(acc, send, frames, s_rate, s_master * s_game, s_synthUser);
    if (s_source) s_source(acc, frames, s_sourceUser);
    s_clock += (unsigned long long)frames;
    if (withReverb) ReverbMix(acc, send, frames);
    // el limitador: ataque instantaneo (nunca recorta en escalon), recuperacion exponencial ~0.3 s
    const float recup = 1.0f / (0.3f * (float)s_rate);
    for (int i = 0; i < frames; i++) {
        int l = acc[i * 2], r = acc[i * 2 + 1];
        int peak = l < 0 ? -l : l;
        const int ar = r < 0 ? -r : r;
        if (ar > peak) peak = ar;
        if (peak > 32767) {
            const float nec = 32767.0f / (float)peak;
            if (nec < s_limGain) s_limGain = nec;
        }
        if (s_limGain < 1.0f) {
            s_limGain += (1.0f - s_limGain) * recup;
            l = (int)((float)l * s_limGain);
            r = (int)((float)r * s_limGain);
        }
        if (l < -32768) l = -32768; else if (l > 32767) l = 32767;
        if (r < -32768) r = -32768; else if (r > 32767) r = 32767;
        out[i * 2]     = (short)l;
        out[i * 2 + 1] = (short)r;
    }
}

void W3dAudioSource(W3dAudioSourceFn fn, void* user) {
    W3dAudioBackendLock();
    s_source = fn;
    s_sourceUser = user;
    W3dAudioBackendUnlock();
}

void W3dAudioSynthHook(W3dAudioSynthFn fn, void* user) {
    if (s_ready) W3dAudioBackendLock();
    s_synth = fn;
    s_synthUser = user;
    if (s_ready) W3dAudioBackendUnlock();
}

const short* W3dSoundPCM(const W3dSound* s, int* frames, int* channels, int* rate, int* loopStart, int* loopEnd) {
    if (!s) return 0;
    if (frames) *frames = s->frames;
    if (channels) *channels = s->channels;
    if (rate) *rate = s->rate;
    if (loopStart) *loopStart = s->loopStart;
    if (loopEnd) *loopEnd = s->loopEnd;
    return s->pcm;
}

void W3dAudioMix(short* out, int frames) {
    if (frames <= 0) return;
    if (s_pause) { for (int i = 0; i < frames * 2; i++) out[i] = 0; return; }   // pausa: silencio, nada avanza
    Mix(out, frames);
}

bool W3dAudioRecord(short* out, int frames) {
    if (!s_ready || frames <= 0) return false;
    W3dAudioBackendLock();
    Mix(out, frames);
    W3dAudioBackendUnlock();
    return true;
}

#else // ---------------- modulo apagado: stubs ----------------

bool W3dAudioInit(int) { return false; }
void W3dAudioShutdown() {}
void W3dSoundClipVolume(int, float, const W3dClipTiming&) {}
W3dSound* W3dSoundLoad(const char*) { return 0; }
W3dSound* W3dSoundLoadMemory(const void*, size_t) { return 0; }
W3dSound* W3dSoundBeep(float, int, float) { return 0; }
void W3dSoundFree(W3dSound*) {}
int  W3dSoundPlay(W3dSound*, float, bool) { return 0; }
int  W3dSoundPlayPitch(W3dSound*, float, bool, float) { return 0; }
int  W3dSoundPlayPitchPan(W3dSound*, float, bool, float, float) { return 0; }
void W3dSoundStop(int) {}
void W3dSoundStopFade(int, float) {}
void W3dSoundStopFadeAt(int, float, double) {}
int  W3dSoundPlayAt(W3dSound*, float, bool, float, float, double) { return 0; }
double W3dAudioClock() { return 0.0; }
double W3dAudioPlaybackClock(double* mixedClock) { if (mixedClock) *mixedClock = 0.0; return 0.0; }
void W3dSoundStopAll() {}
int  W3dSoundPlayEnv(W3dSound*, float, bool, float, float, double, const W3dEnvelope*, float, float) { return 0; }
void W3dSoundRelease(int) {}
void W3dSoundSetSend(int, float) {}
void W3dAudioReverb(float, float, float) {}
int  W3dAudioRate() { return 0; }
bool W3dAudioRecord(short*, int) { return false; }
void W3dAudioPause(bool) {}
bool W3dAudioPaused() { return false; }
void W3dSoundSetVolume(int, float) {}
void W3dSoundSetPitch(int, float) {}
float W3dSoundPos(int) { return -1.0f; }
void W3dSoundSetPos(int, float) {}
void W3dSoundSetPan(int, float) {}
void W3dSoundSetGains(int, float, float) {}
float W3dSoundDuration(const W3dSound*) { return 0.0f; }
W3dSound* W3dSoundCrop(const W3dSound*, float, float) { return 0; }
void W3dSoundPeaks(const W3dSound*, int n, float* peaks) { for (int i = 0; i < n; i++) peaks[i] = 0.0f; }
void W3dAudioMasterVolume(float) {}
void W3dAudioGameVolume(float) {}
void W3dAudioMix(short*, int) {}
void W3dAudioSource(W3dAudioSourceFn, void*) {}
void W3dAudioSynthHook(W3dAudioSynthFn, void*) {}
const short* W3dSoundPCM(const W3dSound*, int*, int*, int*, int*, int*) { return 0; }

#endif

} // namespace w3dEngine
