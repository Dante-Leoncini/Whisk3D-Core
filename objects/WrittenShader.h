#ifndef WRITTEN_SHADER_H
#define WRITTEN_SHADER_H
// ============================================================================
//  SHADERS ESCRITOS de los materiales (el tilde "Shader personalizado" de la tarjeta Material). El shader es un ARCHIVO
//  DE TEXTO (.glsl): adentro del proyecto ("shaders/vidrio.glsl", se edita con el IDE) o en el disco. Tiene las
//  funciones del usuario y nada mas:
//
//      @vertex                         (opcional: sin esta seccion los vertices quedan como estan)
//      void Vertex(inout vec3 pos, inout vec3 normal) { ... }
//      @fragment                       (sin marcas, el archivo entero es el fragmento)
//      vec4 Fragment() { ... }
//
//  Lo demas (las entradas w3d_*, el main, lo propio de cada backend) lo pone el backend grafico: el mismo archivo anda
//  en GLES 2.0 (Android, web, N8, la PC con -backend es2) y en Vulkan. Ver docs/manual/<idioma>/editor/shaders.md
// ============================================================================
#include <string>
#include <vector>
#include <map>

class Material;
class Texture;
namespace w3dEngine { struct WrittenShaderParams; }

enum W3dShaderInputType { W3dShaderFloat, W3dShaderColor, W3dShaderTexture };
struct W3dShaderInput {
    std::string name;
    W3dShaderInputType type;
    int slot;
    float defaults[4];
};
// Los valores del material sobreviven a la recompilación y al cambio de orden de las declaraciones.
struct W3dShaderValue {
    W3dShaderInputType type;
    bool explicitValue;
    float value[4];
    std::string path;
    Texture* texture;
    W3dShaderValue();
    W3dShaderValue(const W3dShaderValue& other);
    W3dShaderValue& operator=(const W3dShaderValue& other);
    ~W3dShaderValue();
    bool operator==(const W3dShaderValue& other) const;
    const std::string& TexturePath() const;
    Texture* GetTexture();
};
typedef std::map<std::string,W3dShaderValue> W3dShaderValues;
bool W3dShaderValuesEqual(const W3dShaderValues& a, const W3dShaderValues& b);

// el programa del shader del material para dibujar: lo compila la primera vez (y despues de W3dShaderMaterialForget).
// 0 = el material se dibuja como siempre (sin el tilde, sin archivo, no compila o el backend no tiene shaders)
int  W3dShaderMaterial(Material* m);
// COMPILAR AHORA (el boton "Compilar" del material): lee el archivo de nuevo. false = no compilo; el error (con los
// renglones del archivo) queda en m->shaderError
bool W3dShaderMaterialCompile(Material* m);
// suelta el programa (cambio el archivo o se apago el tilde): el proximo dibujo lo vuelve a compilar
void W3dShaderMaterialForget(Material* m);
// LA SECCION @vertex EN LA CPU (objects/ShaderCPU.h), para los backends SIN shaders (GLES 1.1 del N95, el GL fijo):
// el programa para mover los vertices antes de dibujar. NULL = el material no tiene shader, no tiene @vertex, no
// compila, o el backend tiene shaders (ahi lo corre la GPU)
struct W3dVertCPU;
const W3dVertCPU* W3dShaderVertexCPU(Material* m);
// UN ARCHIVO sin material (el paso "Shader" de una Rutina): el programa de la GPU, compilado la primera vez que se pide
// (0 = no compila o el backend no tiene shaders; el error en *error). Olvidar = se cambio el archivo (el IDE lo guardo)
int  W3dShaderFile(const std::string& path, std::string* error = 0);
void W3dShaderFileForget(const std::string& path);
// los parametros de gfx::WrittenShaderUse: el tiempo, los valores de material y la rotacion de la vista al mundo
void W3dShaderParameters(w3dEngine::WrittenShaderParams& params, float ior, float transmission, float roughness,
                         float metallic, Material* material = 0, const std::string& file = std::string());
// todos los materiales (se perdio el contexto grafico, se cerro el proyecto)
void W3dShadersForgetAll();
// parte el texto del archivo en sus dos secciones. Cada una empieza con "#line N" (los errores dicen el renglon del
// ARCHIVO). Sin la marca @vertex, 'vertice' queda vacio
bool W3dShaderSplit(const std::string& text, std::string& vertex, std::string& fragment,
                    std::vector<W3dShaderInput>& inputs, std::string& error, bool gpu = true);
// el texto de un shader NUEVO (el boton "Nuevo" del material)
const char* W3dShaderTemplate();
// w3d_time, en segundos. En el EDITOR es el de la LINEA DE TIEMPO (el cuadro actual / los FPS): con pausa queda
// quieto (no hace falta redibujar), con Play avanza y arrastrando la linea de tiempo se ve cualquier momento. Fuera del
// editor (el juego exportado) es el reloj real desde que arranco el programa
float W3dShaderClock();
extern bool g_shaderTimeTimeLine;   // lo prende el editor al arrancar (W3dInitUI)
// algun material con shader que usa w3d_time con el reloj real: hay que seguir redibujando (HasAnimationActive)
bool W3dShaderHasAnimated();

#endif
