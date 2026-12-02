# Standalone CPU tracker. The editor supplies pixels and uses the pose to draw.
cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(Whisk3DAR LANGUAGES C CXX)
    set(WHISK3D_AR_STANDALONE ON)
endif()

get_filename_component(core "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
add_library(whisk3d_ar STATIC
    W3dQrTracking.cpp
    W3dPatternMarker.cpp
    "${core}/thirdparty/quirc/quirc.c"
    "${core}/thirdparty/quirc/identify.c"
    "${core}/thirdparty/quirc/version_db.c"
)
target_include_directories(whisk3d_ar PUBLIC "${core}" "${core}/base"
    PRIVATE "${core}/thirdparty/quirc")
if(WHISK3D_AR_STANDALONE)
    target_sources(whisk3d_ar PRIVATE
        "${core}/math/Matrix4.cpp" "${core}/math/Quaternion.cpp"
        "${core}/math/Vector3.cpp" "${core}/objects/CameraBase.cpp")
endif()
