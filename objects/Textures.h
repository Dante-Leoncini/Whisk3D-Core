#ifndef TEXTURES_H
#define TEXTURES_H

#ifdef _WIN32
#ifndef W3D_SYMBIAN
    #include <windows.h>
#endif
#endif

#include <string>
#include <vector>

// Dialecto C++03 compartido (PLAN-UNIFICACION.md). La CLASE Texture es
// comun y el vector global tambien. Los cargadores: SDL/stb en PC/Android,
// ICL sincronico en Symbian (w3dtexload.cpp).
#ifdef W3D_SYMBIAN
    #include <GLES/gl.h>
#else
    #include <iostream>
    #include <GL/gl.h>
    #ifndef __ANDROID__
        #include <GL/glu.h>
    #endif
#endif

class Texture {
    public:
        GLuint iID;
        std::string path;
        // tamano REAL de la imagen (0 = todavia no se sabe). Lo llena el cache al
        // cargar, preguntandole a w3dEngine::TextureSize: es lo unico con lo que se
        // puede CONTAR la memoria de GPU que ocupa el proyecto.
        int  width, height;
        // MEDIDA de la memoria: cuantos materiales/capas la estan usando. Es el
        // refcount del cache por ruta (ver abajo). 0 = nadie la reclamo todavia
        // (las 5 de la UI viven con 0 y ademas estan FIJADAS: no se liberan nunca).
        int  refs;
        bool withMipmaps;   // subida con piramide de mipmaps -> VRAM x ~4/3

        // Copia CPU sólo para texturas usadas por el rasterizador PSX.
        std::vector<unsigned char> psxPixels;
        unsigned psxImageId;
        int psxWidth, psxHeight;
        bool psxHasAlpha;

        Texture(const std::string& p = "")
            : iID(0), path(p), width(0), height(0), refs(0), withMipmaps(false), psxImageId(0), psxWidth(0), psxHeight(0), psxHasAlpha(false) {}
};

// vector global COMPARTIDO (PC lo define en Textures.cpp; Symbian en
// platform/symbian/src/w3dtexload.cpp)
extern std::vector<Texture*> Textures;
// En el editor incluye pintura y modificadores en la copia de pixeles del material PSX.
extern bool (*W3dPSXReadEditedPixels)(Texture*);
// A linked texture can retain its material slot while its source directory is offline.
extern bool (*W3dKeepMissingTexture)(const std::string& path);
// sube cada vez que una textura sale de Textures (quien cachea "esta viva" la compara)
extern unsigned g_w3dTexturesGen;

// ============================================================================
//  CACHE DE TEXTURAS POR RUTA  (TextureCache.cpp, se compila en los 4 OS)
//
//  EL BUG QUE ARREGLA: cada camino que veia un `map_Kd` hacia `new Texture()` +
//  LoadTexture, sin mirar si esa MISMA ruta ya estaba cargada. Con el proyecto
//  medido (28 trozos de escenario con el mismo atlas de 1 MB, 43 cajas con el
//  mismo atlas...) eso son decenas de copias del mismo PNG en la GPU. El
//  proyecto lo esquivaba con el truco del "ancla" (un solo .mtl declara el
//  map_Kd y los otros 27 comparten el MATERIAL por nombre), que es una muleta.
//
//  Ahora hay UN mapa ruta -> Texture* con REFCOUNT:
//    - TextureTake(ruta)   la carga UNA vez; la segunda llamada devuelve la
//                           misma y suma 1 al refcount.
//    - TextureRelease(tex)   resta 1; al llegar a 0 libera de verdad (glDeleteTextures
//                           + delete del objeto + baja del vector global).
//    - TexturesFreeScene() lo que hace RestartScene al cerrar un proyecto:
//                           libera TODAS las del proyecto (menos las FIJADAS de la
//                           UI) y deja en NULL los punteros de los materiales, asi
//                           no queda ni un puntero colgado.
//
//  LAS 5 PRIMERAS SON DE LA UI (font/origen/cursor3d/relationshipLine/lamp) y se
//  indexan por POSICION en medio codigo del editor (Textures[0], Textures[3],
//  "Textures[5 + id - 2]" del desplegable de Properties). TexturesSetBase() se
//  llama justo despues de cargarlas y congela ese prefijo: el cache nunca borra
//  ni reordena por debajo de esa marca.
// ============================================================================

// +1 ref. Si la ruta ya estaba cargada devuelve LA MISMA (sin tocar el disco ni
// la GPU); si no, la carga y la registra. NULL si la ruta esta vacia o falla la
// carga (los fallos se recuerdan para no reintentar 300 veces por frame).
Texture* TextureTake(const std::string& path);
// ACTUALIZAR: vuelve a leer la imagen de su ruta y la sube de nuevo en la misma Texture (false = queda la de antes)
bool TextureReread(Texture* t);
// la que ya este cargada con esa ruta, SIN cargar ni contar (NULL si no hay)
Texture* TextureFind(const std::string& path);
// registra una textura YA SUBIDA (creada en memoria) bajo 'path' (vector global + registro, 1 ref)
Texture* TextureRegister(const std::string& path, Texture* t);
// cambia la ruta de una textura registrada (interna <-> externa) sin tocar a quien la usa
void     TextureRename(Texture* t, const std::string& newValue);
// +1 ref sobre un puntero que ya se tiene (copiar un material, por ejemplo)
void     TextureRetain(Texture* t);
// -1 ref. Al llegar a 0 la libera de verdad (GL + objeto + vector global).
void     TextureRelease(Texture* t);
// la de un material que se DUERME (TexturesSleepMaterial: el streaming lo descargo): sin otros usuarios se libera aunque
// el editor guarde huerfanas (la ruta queda anotada en el material dormido y vuelve al despertarlo)
void     TextureReleaseAsleep(Texture* t);
// HUERFANAS: con esto prendido (el EDITOR), una textura que se queda sin usuarios NO se libera: sigue cargada en la
// biblioteca como huerfana hasta que algo la purgue a proposito (Purge Orphans, cerrar el proyecto). Sacarle la
// textura a un material la borraba de la biblioteca y ya no se podia volver a elegir. El juego compilado lo deja
// apagado: ahi lo que nadie usa se libera solo (la memoria del telefono). Las de una LIBRERIA externa ("lib:...") se
// liberan igual: no son de la biblioteca del proyecto y se vuelven a pedir de la libreria
void     TexturesSetKeepOrphans(bool on);
bool     TexturesKeepOrphans();
// EL MATERIAL RETIENE SUS TEXTURAS (refcount real): cada RANURA de un material (la textura base, el normal map, la
// textura de cada capa) es duena de UNA referencia a lo que apunta. Poner otra textura en la ranura retiene la nueva
// y suelta la anterior (que se libera de verdad si nadie mas la tenia). Asi, cuando el streaming descarga lo ultimo
// que dibujaba un material y el material DUERME sus texturas (importers/import_obj.h: TexturesSleepMaterial), la textura
// sale de la GPU si ningun otro material la retiene. Todo lo que cambia la textura de un material pasa por aca (o
// por TextureTake + soltar la anterior, que es lo mismo).
void     TextureSetIn(Texture*& slot, Texture* t);
// PEDIR una textura al almacen por su ruta (+1 ref, la clave normalizada como TextureTake) sin asignarla a nadie:
// 'modo' W3DREC_ASYNC la deja EN_VUELO para la bomba (el streaming la trae antes de despertar el material que la usa).
// Devuelve el descriptor con la referencia sumada (el que llama la suelta con W3dResourceRelease), o NULL si la ruta
// esta vacia o la carga ya fallo (sin referencia).
struct W3dResource;
W3dResource* TextureRequest(const std::string& path, int mode);

// ---- PURGAR EN CALIENTE (el outliner por recursos: borrar una textura HUERFANA que esta cargada) ----
// La textura sale de la GPU, del vector global y del almacen (deja de ocupar memoria y de aparecer
// en los selectores), pero el OBJETO no se libera: queda en un CEMENTERIO hasta el cierre del
// proyecto (TexturesFreeScene). El editor no lleva la cuenta de quien guarda un Texture* (un
// material del cementerio de materiales, un paso de undo que lo vuelve a poner, la pintura), y asi
// NINGUNO queda colgado: a lo sumo ve una textura vacia (iID 0). Si algo la vuelve a usar,
// TextureRevive la recarga de su ruta en el MISMO objeto.
// false = es de la UI (fijada) o no esta en el vector global.
bool TexturePurge(Texture* t);
// vuelve del cementerio: la recarga de t->path (mismo objeto: los punteros siguen valiendo). false =
// no estaba purgada, la ruta ya tiene OTRA textura viva (el que llama repunta a esa) o la imagen ya
// no se puede leer (queda en el cementerio, vacia).
bool TextureRevive(Texture* t);
const std::vector<Texture*>& TexturesPurged();

// congela las texturas YA cargadas como "de la UI": no se liberan ni se reordenan
void TexturesSetBase();
int  TexturesBase();               // cuantas quedaron fijadas
// cierre de proyecto: libera todo lo NO fijado (y el cementerio de las purgadas) y
// limpia los Texture* de los materiales (texture / normalTexture / capas / frames
// animados). Devuelve cuantas libero.
int  TexturesFreeScene();

// ---- A/B DEL CACHE (comando 'texcache off|on' del harness) ----
// Con el cache APAGADO, TextureTake vuelve a hacer lo que hacia el motor antes
// de este arreglo: una copia nueva en la GPU por cada pedido, aunque la ruta sea
// la misma. Existe para poder MEDIR el antes y el despues con el MISMO binario y
// la misma escena, en una sola corrida (ver tools/pruebas/prueba_texcache.w3s).
// Nunca se apaga solo: default = prendido.
void TexturesActiveCache(bool on);
bool TexturesCacheIsActive();

// ---- MEDICION (comando 'texinfo' del harness) ----
int  LiveTextures();          // objetos Texture registrados
long TexturesBytes();         // bytes de GPU estimados de las vivas (con mipmaps si los tienen)
long TexturesBytesSaved();    // los que NO se subieron gracias al cache: sum((refs-1)*bytes)
int  TexturesReuses();        // veces que TextureTake devolvio una ya cargada
int  TexturesLoads();         // veces que TextureTake cargo de disco de verdad
long TexturesUploadedBytes(); // bytes ACUMULADOS subidos a la GPU (el pico que se pago)
void TexturesStatsReset();    // pone reusos/cargas/bytes subidos en 0 (para medir un import puntual)

#ifdef W3D_SYMBIAN
// carga sincronica via ICL (w3dtexload.cpp), misma firma que PC
bool LoadTexture(const char* filename, GLuint &textureID);
#else

// carga una textura desde archivo (delega en w3dEngine::LoadTexture, que usa stb)
bool LoadTexture(const char* filename, GLuint &textureID);
#endif // !W3D_SYMBIAN

#endif
