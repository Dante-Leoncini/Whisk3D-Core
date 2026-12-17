#ifndef W3D_VIEWPORT_GEOMETRY_H
#define W3D_VIEWPORT_GEOMETRY_H

class Object;
class Mesh;
// Solo para el dibujo de la malla en edicion. Si el editor presta buffers
// temporales al entrar, se le devuelven antes de salir de RenderObject.
extern bool (*g_w3dMeshPreview)(Mesh*, bool entering);
extern void (*g_w3dViewportGeometry)(Object*);

#endif
