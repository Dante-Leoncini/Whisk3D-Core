#ifndef POLYMESH_H
#define POLYMESH_H

#include <vector>
#include <utility>
#include <map>
#include <string>
#include "math/Vector3.h"

class Mesh;
class Material;

// ============================================================================
//  POLYMESH: la malla de POLIGONOS sobre la que corre el stack de modificadores
//  (Subdivision, Screw, Mirror, Boolean). Es la representacion intermedia del
//  EDITOR: caras de N lados con uv y color POR CORNER, sobre un pool de posiciones
//  topologicas (unicas por lugar). Al final del stack se baja a render-verts; al
//  hacer Apply se baja a faces3d MANTENIENDO los poligonos (quads/ngons intactos).
//  Vivia adentro de MeshEdit.cpp; salio a un header para que el Boolean (que es
//  un archivo propio, por tamano) pueda operar sobre ella.
// ============================================================================
struct PolyMesh {
    std::vector<Vector3>                    P;    // posiciones topologicas (unicas por lugar)
    std::vector<std::vector<int> >          F;    // caras: indices a P
    std::vector<int>                        Fmat; // material (mesh part) por cara
    std::vector<int>                        Fsmooth; // shading por cara: -1 hereda (global / del modificador), 0 flat, 1 smooth
    std::vector<std::vector<float> >        Fuv;  // uv POR CORNER (2 por corner)
    std::vector<std::vector<unsigned char> >Fcol; // color POR CORNER (4 por corner)
    // DE QUE CARA DE LA MALLA viene cada cara (el indice de faces3d; -1 = la hizo el modificador, como las del Screw o
    // las de un Boolean): con esto la malla generada sabe que partes del ESPEJO son de una cara seleccionada (el velo y
    // la mascara "solo lo seleccionado" de la pintura). Puede quedar mas corto que F: PolySrcOf da -1 a lo que falta
    std::vector<int>                        Fsrc;
    // Esquina de faces3d de la que proviene cada esquina. Solo se lleva mientras
    // los pasos de Decimate trabajen directamente a partir de la malla original.
    std::vector<std::vector<int> >          Fcorner;
    std::vector<std::pair<int,int> >        E;    // aristas topologicas (perfil) -> las usa el Screw para barrer
    int                                     Emat; // material para las caras que genera el Screw desde las aristas
    // MATERIALES QUE NO SON DE LA MALLA: los de las copias del Scatter (modo unida, edit/ScatterMod.h). Una cara con
    // Fmat = (mesh parts de la malla) + k usa extraMats[k]: la malla generada y el Apply le agregan esas partes
    std::vector<Material*>                  extraMats;
    // Only groups used by displacement in this modifier stack.
    typedef std::map<std::string, std::vector<float> > WeightChannels;
    WeightChannels weights;
    bool hasUV;
    PolyMesh() : Emat(0), hasUV(false) {}
};

// arma la PolyMesh desde faces3d de la malla (dedupe de verts de render por posicion).
// Def en MeshEdit.cpp.
void BuildPolyMesh(Mesh* m, PolyMesh& W, bool trackCorners = false, std::vector<int>* sourceVertices = NULL);
// shading de la cara f (tolera un PolyMesh sin Fsmooth: -1 = hereda)
inline int PolySmoothOf(const PolyMesh& W, size_t f) { return (f < W.Fsmooth.size()) ? W.Fsmooth[f] : -1; }
// la cara de origen de la cara f (-1 = ninguna / desconocida)
inline int PolySrcOf(const PolyMesh& W, size_t f) { return (f < W.Fsrc.size()) ? W.Fsrc[f] : -1; }
// antes de AGREGAR caras a W en el lugar: Fsrc del largo de F (si no, los origenes quedarian corridos)
inline void PolySrcFit(PolyMesh& W) { if (W.Fsrc.size() != W.F.size()) W.Fsrc.resize(W.F.size(), -1); }

#endif // POLYMESH_H
