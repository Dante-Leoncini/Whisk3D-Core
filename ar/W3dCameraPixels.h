#ifndef W3D_CAMERA_PIXELS_H
#define W3D_CAMERA_PIXELS_H

inline unsigned char W3dCameraByte(int v) { return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v); }

inline void W3dCameraYuvToRgba(unsigned char* pixel, int y, int u, int v) {
    const int luminance = 298 * (y > 16 ? y - 16 : 0);
    u -= 128;
    v -= 128;
    pixel[0] = W3dCameraByte((luminance + 409 * v + 128) >> 8);
    pixel[1] = W3dCameraByte((luminance - 100 * u - 208 * v + 128) >> 8);
    pixel[2] = W3dCameraByte((luminance + 516 * u + 128) >> 8);
    pixel[3] = 255;
}
#endif
