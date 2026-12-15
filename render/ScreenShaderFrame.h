#pragma once

// The part of the full image available in the framebuffer, normalized with
// the origin at the bottom left. Outside a tiled render it is the viewport.
struct W3dScreenShaderFrame {
    float region[4];
    float samples;
};

extern W3dScreenShaderFrame g_w3dScreenShaderFrame;
