cmake_minimum_required(VERSION 3.25)
project(RustMotion LANGUAGES CXX)
# Reuse the exact SDK and compiled bindings from GeBot, keeping its build untouched.
set(root "${CMAKE_CURRENT_SOURCE_DIR}/../runs/geode-build")
set(sdk "${root}/sdk")
set(inc "${sdk}/loader/include")
set(b "${root}/build")
set(d "${b}/_deps")
set(linkdir "${inc}/link/win64")
add_library(RustMotion SHARED main.cpp "${sdk}/entry.cpp")
set_target_properties(RustMotion PROPERTIES OUTPUT_NAME "local.rust-motion")
target_compile_options(RustMotion PRIVATE /std:c++latest /bigobj /utf-8 /EHsc /fp:precise)
target_compile_definitions(RustMotion PRIVATE
    GEODE_MOD_ID="local.rust-motion" PROJECT_NAME=RustMotion NOMINMAX
    GEODE_GD_VERSION=2.2091 GEODE_COMP_GD_VERSION=22091 GEODE_GD_VERSION_STRING="2.2091"
    _HAS_ITERATOR_DEBUGGING=0 MAT_JSON_DYNAMIC=1 ARC_FEATURE_TIME=1)
target_include_directories(RustMotion SYSTEM PRIVATE
    "${inc}" "${inc}/Geode/cocos/include" "${inc}/Geode/cocos/extensions" "${inc}/Geode/fmod"
    "${b}/bindings/bindings" "${d}/bindings-src/bindings/include")
foreach(dep fmt tuliphook result json nontype_functional asp2 arc)
    target_include_directories(RustMotion SYSTEM PRIVATE "${d}/${dep}-src/include")
endforeach()
target_link_libraries(RustMotion PRIVATE
    "${CMAKE_BINARY_DIR}/cargo/release/gd_motion.lib"
    "${linkdir}/libcocos2d.lib" "${linkdir}/libExtensions.lib" "${linkdir}/glew32.lib" "${linkdir}/fmod.lib"
    "${b}/bindings/Release/GeodeBindings.lib"
    "${d}/arc-build/Release/arc.lib" "${d}/asp2-build/Release/asp.lib" "${d}/fmt-build/Release/fmt.lib"
    "${sdk}/bin/6.1.0/Geode.lib" opengl32 delayimp ws2_32 userenv bcrypt ntdll synchronization)
