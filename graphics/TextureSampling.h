#ifndef W3D_TEXTURE_SAMPLING_H
#define W3D_TEXTURE_SAMPLING_H

// glTF uses the OpenGL sampler enums on disk. Keep independent min/mag and S/T
// values in one byte per material slot. Zero inherits the material settings.
struct W3dSampling {
    static int WrapIndex(int v) { return v==33071 ? 1 : v==33648 ? 2 : 0; }
    static int WrapValue(int v) { return v==1 ? 33071 : v==2 ? 33648 : 10497; }
    static int MinIndex(int v) { return v>=9984 && v<=9987 ? 2+v-9984 : v==9728 ? 0 : 1; }
    static int Pack(int mag,int min,int s,int t) {
        return 1+(mag==9728?0:1)+2*MinIndex(min)+12*(WrapIndex(s)+3*WrapIndex(t));
    }
    static int Mag(int code) { return ((code-1)%2) ? 9729 : 9728; }
    static int Min(int code,bool mips=true) {
        int f=((code-1)/2)%6;
        return f<2 || !mips ? 9728+(f%2) : 9984+f-2;
    }
    static int S(int code) { return WrapValue(((code-1)/12)%3); }
    static int T(int code) { return WrapValue((code-1)/36); }
};
extern int g_w3dTextureSampling;
#endif
