#ifndef W3D_MESH_PARTS_H
#define W3D_MESH_PARTS_H

#include <vector>

class Mesh;

// Cuenta poligonos por parte. -1 indica que hay indices dibujables sin topologia disponible.
void W3dMeshPartFaceCounts(const Mesh* mesh, std::vector<int>& counts,
                          std::vector<char>* occupied = 0);
// El indice activo sigue a su parte si se conserva o se une a otra.
int W3dPurgeEmptyMeshParts(Mesh* mesh, int& active);
int W3dMergeMatchingMeshParts(Mesh* mesh, int& active);

#endif
