#ifndef W3D_DECIMATE_H
#define W3D_DECIMATE_H

struct PolyMesh;
struct DecimateOptions;
class Mesh;

void DecimatePoly(PolyMesh& mesh, const Mesh& source, const DecimateOptions& options);

#endif
