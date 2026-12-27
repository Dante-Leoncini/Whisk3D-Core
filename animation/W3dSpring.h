#ifndef W3D_SPRING_H
#define W3D_SPRING_H
// SPRING BONES (pelo/ropa) del armature. Los datos viven en una TABLA APARTE por nombre de hueso (no en
// Armature.h, que arrastra a ~50 archivos al recompilar). Los campos son los de VRM (0.x y 1.0), asi el import
// y el export de VRM mapean directo. Solver: animation/W3dSpringSolver.h. Solo rigs glTF/autorados (skinGltf).
#include "math/Vector3.h"
#include "math/Matrix4.h"
#include <string>
#include <vector>
#include <utility>

class Armature;

struct W3dSpringParams {
    bool enabled, animated, preview;
    float influence;
    float stiffness, drag, gravityPower;
    Vector3 gravityDir;               // en MUNDO (default 0,-1,0)
    float hitRadius;
    float colRadius, colAt;           // collider esfera propio del hueso (radio, posicion 0..1 de cabeza a punta)
    bool  hasAxis; Vector3 axis;      // punta simulada en el espacio local del hueso (VRM: el hijo). Sin eso: la punta del hueso
    unsigned colMask;                 // grupos de colliders con los que choca (bit g; todos por defecto)
    W3dSpringParams() : enabled(false), animated(false), preview(true), influence(1.f), stiffness(1.0f), drag(0.4f), gravityPower(0.0f), gravityDir(0, -1, 0), hitRadius(0.02f),
                        colRadius(0.0f), colAt(0.0f), hasAxis(false), axis(0, 0, 0), colMask(0xFFFFFFFFu) {}
};
typedef std::vector< std::pair<std::string, W3dSpringParams> > W3dSpringList;

// collider importado (VRM): esfera o capsula pegada a un hueso, con offset en el espacio local del hueso
struct W3dSpringCol {
    std::string bone; Vector3 offset, tail; float radius; bool capsule; unsigned groups;   // groups = bits de los colliderGroups
    W3dSpringCol() : radius(0.0f), capsule(false), groups(0xFFFFFFFFu) {}
};
typedef std::vector<W3dSpringCol> W3dSpringColList;
struct W3dSpringData { W3dSpringList list; W3dSpringColList cols; };

// ---- edicion / panel / guardado ----
const W3dSpringList*    W3dSpringListOf(const Armature* a);       // NULL = sin resortes
const W3dSpringColList* W3dSpringColsOf(const Armature* a);       // NULL = sin colliders importados
const W3dSpringParams*  W3dSpringFind(const Armature* a, const std::string& bone);
W3dSpringParams*        W3dSpringGet(Armature* a, const std::string& bone, bool create);
class W3dConstraint;
W3dConstraint* W3dBoneSpring(Armature* arm, const std::string& bone);
bool W3dSetSpringAnimated(Armature* arm, const std::string& bone, bool animated);
void W3dSpringRemove(Armature* a, const std::string& bone);
void W3dSpringRename(Armature* a, const std::string& oldName, const std::string& newName);
int  W3dSpringBoneIdx(const Armature* a, size_t listIndex);       // indice de hueso del resorte k (cacheado), -1 si no existe
int  W3dSpringColBoneIdx(const Armature* a, size_t colIndex);
int  W3dSpringApplyToChildren(Armature* a, int bone);             // copia los parametros del hueso a todos sus descendientes
void W3dSpringAddCol(Armature* a, const W3dSpringCol& c);
void W3dSpringWake(Armature* a);                                  // cambio de parametros: invalida cache y despierta
void W3dSpringReset(Armature* a);                                 // pelo/ropa vuelven a su pose de reposo
// ---- el paquete entero: deshacer, duplicar, cargar ----
void W3dSpringSwapColliders(Armature* a,W3dSpringColList& saved);
void W3dSpringTake(const Armature* a, W3dSpringData& out);
void W3dSpringPut(Armature* a, const W3dSpringData& d);
bool W3dSpringSame(const Armature* a, const W3dSpringData& d);
void W3dSpringCopy(Armature* dst, const Armature* src);
void W3dSpringForget(const Armature* a);                          // el armature se destruye
// ---- evaluacion (EvaluatePoseSkeleton y el bucle principal) ----
bool W3dSpringActive(const Armature* a);                          // hay algun resorte prendido
int W3dSpringReplayStart(Armature* a,int frame);
bool W3dSpringDue(Armature* a,const Matrix4& world,int frame,int clip,int fps);                // hay pasos pendientes o el objeto se movio
void W3dSpringTouch(Armature* a);                                 // la pose base cambio (animacion/posar): despertar
void W3dSpringEval(Armature* a, const Matrix4& Wa, std::vector<Matrix4>& world);   // world = FK en espacio armature, se modifica
bool W3dSpringsAdvance(float dt);
bool W3dSpringsTick();  // reloj de juego para hosts que no pasan dt
#ifndef W3D_NO_EDITOR
// Solo el dibujo interactivo puede mostrar el estado transitorio; bake y render leen la pose del fotograma.
class W3dSpringPreviewScope {
    bool previous;
public:
    explicit W3dSpringPreviewScope(bool viewport);
    ~W3dSpringPreviewScope();
};
bool W3dSpringPreviewTick(float dt);
#endif
#endif
