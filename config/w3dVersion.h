#ifndef W3D_VERSION_H
#define W3D_VERSION_H

// Version de Whisk3D en formato "YY.MM.DD" = fecha de compilacion (mismo criterio que el APK / .deb / .exe). La
// toma del paquete en Android, o del build system (W3D_VERSION) con __DATE__ como respaldo.
// Se usa en la pantalla de inicio, el titulo de ventana y el header del .obj exportado.
const char* W3dVersion();
// La version y el build mostrado en Ajustes: codigo del APK en Android, hora de compilacion en las demas plataformas.
const char* W3dVersionBuild();
#ifdef __ANDROID__
// Se llama al arrancar, con los datos del PackageInfo del APK instalado.
void W3dSetPackageVersion(const char* name, int code);
#endif

#endif // W3D_VERSION_H
