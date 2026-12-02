#ifndef W3D_CAMERA_TEXTURE_H
#define W3D_CAMERA_TEXTURE_H

#include <vector>

// Dynamic RGB video texture. Call Update and Reset on the render thread.
class W3dCameraTexture {
public:
    W3dCameraTexture();
    bool Update(const std::vector<unsigned char>& rgba, int width, int height);
    void Reset();
    unsigned Id() const { return texture; }

private:
    W3dCameraTexture(const W3dCameraTexture&);
    W3dCameraTexture& operator=(const W3dCameraTexture&);
    unsigned texture;
    int storageWidth, storageHeight;
#ifdef W3D_SYMBIAN
    std::vector<unsigned char> storage;
#endif
};
#endif
