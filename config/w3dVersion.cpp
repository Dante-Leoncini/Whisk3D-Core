#include "w3dVersion.h"
#include <cstdio>
#include <string>

// El header lo regenera el build (cmake/W3dGenVersion.cmake) en cada compilacion, para que la fecha
// sea la del BUILD y no la de cuando se configuro cmake. Android y Symbian no lo usan: pasan
// W3D_VERSION directo desde su propio build system.
#ifdef W3D_VERSION_GEN
#include "w3dVersionGen.h"
#endif

#ifdef __ANDROID__
static std::string g_packageVersion;
static std::string g_packageBuildVersion;

void W3dSetPackageVersion(const char* name, int code) {
    if (!name || !*name) return;
    char suffix[32];
    snprintf(suffix, sizeof(suffix), " (%d)", code);
    g_packageVersion = name;
    g_packageBuildVersion = g_packageVersion + suffix;
}
#endif

const char* W3dVersion() {
#ifdef __ANDROID__
    if (!g_packageVersion.empty()) return g_packageVersion.c_str();
#endif
#ifdef W3D_VERSION
    return W3D_VERSION;
#else
    static char show[16] = {0};
    if (show[0]) return show;
    // fallback: parsear __DATE__ ("Mmm DD YYYY", ej "Jul 10 2026") -> "YY.MM.DD"
    const char* d = __DATE__;
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int month = 1;
    for (int i = 0; i < 12; i++)
        if (d[0]==months[i*3] && d[1]==months[i*3+1] && d[2]==months[i*3+2]) { month = i+1; break; }
    int day  = (d[4]==' ' ? 0 : (d[4]-'0'))*10 + (d[5]-'0');
    int year = ((d[9]-'0')*10 + (d[10]-'0')); // ultimos 2 digitos del anio
    snprintf(show, sizeof(show), "%02d.%02d.%02d", year, month, day);
    return show;
#endif
}

const char* W3dVersionBuild() {
#ifdef __ANDROID__
    if (!g_packageBuildVersion.empty()) return g_packageBuildVersion.c_str();
#endif
    // __TIME__ es "HH:MM:SS". Mantener el sufijo completo de la versión.
    static const std::string build = std::string(W3dVersion()) + " " + std::string(__TIME__, 5);
    return build.c_str();
}
