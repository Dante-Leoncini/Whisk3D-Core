#include "ar/W3dCameraTexture.h"
#include "graphics/w3dTexture.h"
#include <string.h>

W3dCameraTexture::W3dCameraTexture() : texture(0), storageWidth(0), storageHeight(0) {}

bool W3dCameraTexture::Update(const std::vector<unsigned char>& rgba, int width, int height) {
    if (width < 1 || height < 1 || rgba.size() != (size_t)width * height * 4) return false;
    const unsigned char* pixels = &rgba[0];
    int w = width, h = height;
#ifdef W3D_SYMBIAN
    // The ES 1.1 backend uses POT storage. The viewport draws at the source aspect.
    w = h = 256;
    storage.resize((size_t)w * h * 4);
    int sourceX[256];
    for (int x = 0; x < w; ++x) sourceX[x] = (x * width / w) * 4;
    for (int y = 0; y < h; ++y) {
        const unsigned char* row = pixels + (size_t)(y * height / h) * width * 4;
        unsigned char* dest = &storage[(size_t)y * w * 4];
        for (int x = 0; x < w; ++x, dest += 4) memcpy(dest, row + sourceX[x], 4);
    }
    pixels = &storage[0];
#endif
    if (texture && storageWidth == w && storageHeight == h)
        return w3dEngine::UpdateRGBA(texture, 0, 0, w, h, pixels, false);

    const unsigned uploaded = w3dEngine::UploadRGBA(pixels, w, h, true, false);
    if (!uploaded) return false;
    if (texture) w3dEngine::DeleteTexture(texture);
    texture = uploaded;
    storageWidth = w;
    storageHeight = h;
    return true;
}

void W3dCameraTexture::Reset() {
    if (texture) w3dEngine::DeleteTexture(texture);
    texture = 0;
    storageWidth = storageHeight = 0;
#ifdef W3D_SYMBIAN
    std::vector<unsigned char>().swap(storage);
#endif
}
