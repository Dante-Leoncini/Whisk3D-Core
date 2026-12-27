#ifndef W3D_SPRING_SOLVER_H
#define W3D_SPRING_SOLVER_H
// SPRING BONES: el SOLVER puro (sin Armature ni editor: solo matematica, asi se prueba solo).
// Modelo = el de VRM (UniVRM): cada hueso-resorte simula su PUNTA (verlet) con inercia (drag), vuelta a la
// pose (stiffness), gravedad y esferas/capsulas colisionadoras; el largo del hueso es constante.
// El juego avanza a 60 Hz. La animacion subdivide cada fotograma en intervalos iguales de hasta 1/60 s.
// Todo en el espacio del armature; el estado vive en ese
// espacio y se re-expresa si el objeto armature se mueve (por eso el pelo se atrasa al mover el personaje).
#include "math/Matrix4.h"
#include <vector>

#define W3D_SPRING_DT (1.0f / 60.0f)
#define W3D_SPRING_MAX_STEPS 4      // tope de pasos por evaluacion (si el editor se cuelga no hay "rafaga")

struct W3dSpringBoneIn {
    int      parent;
    bool     preview;
    bool     spring;                // este hueso se simula
    float    weight, stiffness, drag, gravityPower, hitRadius;
    Vector3  gravityDir;            // en MUNDO (se pasa al espacio del armature adentro)
    Vector3  axis;                  // del origen del hueso a su punta simulada, en el espacio LOCAL del hueso
    unsigned colMask;               // grupos de colliders con los que choca (bit g)
    W3dSpringBoneIn() : parent(-1), preview(true), spring(false), weight(1.f), stiffness(1.0f), drag(0.4f), gravityPower(0.0f), hitRadius(0.0f),
                        gravityDir(0, -1, 0), axis(0, 1, 0), colMask(0xFFFFFFFFu) {}
};
struct W3dSpringCollider {          // esfera (a, r) o capsula (a-b, r), en el espacio del armature
    Vector3 a, b; float r; bool capsule; unsigned mask;
    W3dSpringCollider() : r(0), capsule(false), mask(0xFFFFFFFFu) {}
};
struct W3dSpringState {
    std::vector<Vector3> cur, prev; // punta actual y anterior por hueso
    std::vector<Vector3> anchor;    // cabeza conducida por FK y resortes padres en la muestra anterior
    std::vector<char>    init;
    Matrix4 lastWa; bool haveWa;
    W3dSpringState() : haveWa(false) { lastWa.Identity(); }
    void Reset() { cur.clear(); prev.clear(); anchor.clear(); init.clear(); haveWa = false; }
};

// base[] = mundo FK de cada hueso SIN resortes (espacio armature). ord = huesos afectados (resortes y sus
// descendientes), PADRES PRIMERO. Escribe world[i] solo de los de ord. steps = pasos fijos a avanzar (0 = solo
// re-aplicar el estado). Wa = matriz mundo del objeto armature. calm = true si nada se mueve (se puede dormir).
void W3dSpringSolve(const std::vector<W3dSpringBoneIn>& in, const std::vector<int>& ord,
                    const std::vector<Matrix4>& base, std::vector<Matrix4>& world, W3dSpringState& st,
                    const std::vector<W3dSpringCollider>& cols, int steps, const Matrix4& Wa, bool& calm,
                    float stepRatio = 1.f, const std::vector<Matrix4>* timelinePose = NULL); // duracion de cada paso en unidades de 1/60 s
#endif
