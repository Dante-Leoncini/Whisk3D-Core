# Whisk3D AR

`whisk3d_ar` tracks a single white L on a black square and returns a `CameraBase` pose. The square occupies two metres on the XZ floor plane with positive Y pointing away from the printed surface. The detector uses the L to orient the square and accepts the optional ID strip from S60 AR Model Viewer. Standard QR remains supported as a fallback.

The printable cube uses two of four blocks above each L to identify its face. The cube is two units across and the returned pose places the scene origin at the center of its top face. A single face yields a full pose, and up to three compatible visible faces contribute to an area-weighted pose.

Build the static library independently with `cmake -S ar -B build/ar` from the Core directory and `cmake --build build/ar`. The standalone build includes the Core camera math. Consumers that already link that math can add `ar` as a CMake subdirectory.

An application supplies the camera frames as top-down RGBA pixels. In a rendered viewport it can also use `W3dCameraTexture` to update the background texture on the render thread. Camera permissions and capture belong to the platform adapter.
