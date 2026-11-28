#ifndef W3D_SYNTH_H
#define W3D_SYNTH_H

#include <string>

// ============================================================================
//  SINTETIZADOR de Whisk3D: los CHIPS de sonido de las consolas, por software. MODULO OPCIONAL (W3D_ENABLE_AUDIO).
//
//  Suena por el mixer del Core (W3dAudio): pasa por el volumen del juego, la reverb y el limitador como todo lo demas.
//  En C++03 y con el camino caliente en ENTEROS (el FM entero; el PSG con poco float): corre en todas las plataformas.
//
//  LOS CHIPS (el "tipo" de cada instrumento):
//   - "pulse"    onda de pulso con ancho variable (12.5 / 25 / 50 %) y modulacion del ancho (PWM): la NES, el C64,
//                el PSG de la Master System y la Genesis (SN76489, al 50 %)
//   - "triangle" el triangulo de 32 escalones de 4 bits de la NES (el bajo de siempre)
//   - "saw"      diente de sierra (el SID del Commodore 64; el VRC6)
//   - "noise"    ruido de un registro de corrimiento (LFSR): el de la NES (largo y corto, el "metalico") y el del
//                SN76489 (blanco y periodico, el "zumbido")
//   - "fm"       FM de 4 OPERADORES como el YM2612 de la Sega Genesis / Mega Drive: los 8 algoritmos, la
//                realimentacion del operador 1, la envolvente de cada operador en las unidades del chip (AR, D1R,
//                D1L, D2R, RR, TL, MUL, DT, KS) y la salida por un DAC de 9 bits (con el "ladder effect")
//   - "sample"   un WAV tocado por nota, como el DAC de la Genesis, el Paula del Amiga o el DPCM de la NES: se
//                puede bajar a N bits y a otra frecuencia de muestreo para el caracter de la consola
//  Todos (menos el FM, que tiene la suya por operador) con envolvente ADSR, volumen en escalones (16 = 4 bits, como
//  los chips), vibrato, barrido de tono (el bombo de la NES: un triangulo que cae) y un filtro con resonancia (SID).
//
//  LA MUSICA: una CANCION (.w3dsong) es una lista de NOTAS por pista; cada pista dice que INSTRUMENTO usa. Los
//  instrumentos estan en la cancion misma y/o en un BANCO (.w3dbank) que los REEMPLAZA por nombre: la MISMA cancion
//  suena "NES" con los suyos y "Sega Genesis" con un banco de FM. Los dos formatos son JSON (ver W3dSynth.cpp).
//
//  Hilo: las funciones se llaman desde el juego; la mezcla corre en el hilo de audio (bajo el lock del backend).
// ============================================================================

namespace w3dEngine {

class W3dSong;   // una cancion cargada (notas + sus instrumentos)
class W3dBank;   // un banco de instrumentos cargado

// carga una cancion / un banco (JSON, por el filesystem del Core: disco, pak o APK). NULL si falla (queda en el log).
W3dSong* W3dSongLoad(const char* path);
W3dBank* W3dBankLoad(const char* path);
void     W3dSongFree(W3dSong* s);   // (si esta sonando, se corta)
void     W3dBankFree(W3dBank* b);   // (si lo usa una cancion que suena, se corta)

// TOCA una cancion con un banco (NULL = sus instrumentos). Devuelve un id (> 0) o 0. Hay lugar para 4 a la vez (una
// musica que entra mientras la otra se va). volume 0..1; loop = vuelve al principio (o a su punto de loop).
int  W3dSongPlay(W3dSong* s, W3dBank* bank, float volume, bool loop);
// la corta: fadeSeg > 0 la baja en ese tiempo; 0 = suelta las notas (cada una con su liberacion)
void W3dSongStop(int song, float fadeSeg);
void W3dSongSetVolume(int song, float volume);
// el TEMPO: 1 = el de la cancion (una pelea que se pone tensa: 1.15)
void W3dSongSetSpeed(int song, float speed);
bool W3dSongPlaying(int song);
// en que pulso va (0.. el largo; para sincronizar algo del juego con la musica). < 0 si no suena
float W3dSongBeat(int song);

// UNA NOTA suelta con un instrumento de un banco (efectos de sonido estilo consola: un salto, una moneda, un laser).
// note = MIDI (60 = C4; con decimales para desafinar). durSeg <= 0 = hasta W3dSynthRelease. Devuelve la voz o 0.
int  W3dSynthNote(W3dBank* bank, const char* instrument, float note, float durSeg, float volume, float pan);
void W3dSynthRelease(int voice);
void W3dSynthStopAll();

// una nota como nombre ("C4", "F#5", "Bb3") o numero ("60") -> numero MIDI (C4 = 60). -1 si no se entiende
float W3dNoteNumber(const char* name);

// RENDER SIN SALIDA: la cancion entera (o 'seconds' segundos; <= 0 = una vuelta, con la cola del loop) a un WAV
// estereo de 16 bits. Para escucharla sin el juego, comparar bancos y las pruebas. No toca el mixer ni lo que suena.
bool W3dSongRenderWav(W3dSong* s, W3dBank* bank, const char* wavPath, float seconds, int rate);

// cuantas voces del sintetizador suenan ahora (pruebas)
int  W3dSynthActiveVoices();

} // namespace w3dEngine

#endif
