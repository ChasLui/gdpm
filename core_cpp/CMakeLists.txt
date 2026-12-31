cmake_minimum_required(VERSION 3.20)
project(gdpm_core VERSION 0.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GDPM_BUILD_GDEXTENSION "Build GDExtension bridge target when godot-cpp is present" OFF)

find_package(ZLIB REQUIRED)
if(NOT EMSCRIPTEN)
    find_package(CURL REQUIRED)
endif()

set(GDPM_CORE_SOURCES
    src/engine.cpp
    src/engine_util.cpp
    src/schema_codegen.cpp
    src/cmd_manifest.cpp
    src/cmd_store.cpp
    src/cmd_workspace.cpp
    src/cmd_install.cpp
    src/cmd_exec.cpp
    src/c_api.cpp
    targets/libgodot_host/libgodot_host.cpp
)

add_library(gdpm_core_obj OBJECT ${GDPM_CORE_SOURCES})
set_target_properties(gdpm_core_obj PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
target_include_directories(gdpm_core_obj PRIVATE include src targets/libgodot_host)
target_compile_definitions(gdpm_core_obj PRIVATE GDPM_BUILDING_DLL)
target_link_libraries(gdpm_core_obj PRIVATE ZLIB::ZLIB)
if(NOT EMSCRIPTEN)
    target_link_libraries(gdpm_core_obj PRIVATE CURL::libcurl)
endif()

add_library(gdpm_core_static STATIC $<TARGET_OBJECTS:gdpm_core_obj>)
target_include_directories(gdpm_core_static PUBLIC include src)
target_link_libraries(gdpm_core_static PUBLIC ZLIB::ZLIB ${CMAKE_DL_LIBS})
if(NOT EMSCRIPTEN)
    target_link_libraries(gdpm_core_static PUBLIC CURL::libcurl)
endif()

add_library(gdpm_core SHARED $<TARGET_OBJECTS:gdpm_core_obj>)
target_include_directories(gdpm_core PUBLIC include PRIVATE src)
target_link_libraries(gdpm_core PRIVATE ZLIB::ZLIB ${CMAKE_DL_LIBS})
if(NOT EMSCRIPTEN)
    target_link_libraries(gdpm_core PRIVATE CURL::libcurl)
endif()
set_target_properties(gdpm_core PROPERTIES
    OUTPUT_NAME "gdpm_core"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

add_library(gdpm_wasm_obj OBJECT targets/wasm/wasm_entry.cpp)
target_include_directories(gdpm_wasm_obj PRIVATE include src)

add_executable(gdpm targets/cli_native/main.cpp)
target_include_directories(gdpm PRIVATE include src)
target_link_libraries(gdpm PRIVATE gdpm_core_static)

add_executable(gdx targets/cli_native/gdx_main.cpp)
target_include_directories(gdx PRIVATE include src)
target_link_libraries(gdx PRIVATE gdpm_core_static)

set(GDPM_WARNING_TARGETS gdpm_core_obj gdpm_wasm_obj gdpm gdx)
if(GDPM_BUILD_GDEXTENSION)
    add_library(gdpm_gdextension SHARED targets/gdextension/gdpm_gdextension.cpp)
    target_include_directories(gdpm_gdextension PRIVATE include src)
    target_compile_definitions(gdpm_gdextension PRIVATE GDPM_HAS_GODOT_CPP)
    target_link_libraries(gdpm_gdextension PRIVATE gdpm_core_static)
    list(APPEND GDPM_WARNING_TARGETS gdpm_gdextension)
endif()

foreach(_target IN ITEMS ${GDPM_WARNING_TARGETS})
    if(MSVC)
        target_compile_options(${_target} PRIVATE /W4 /WX /utf-8)
        target_compile_definitions(${_target} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    else()
        target_compile_options(${_target} PRIVATE -Wall -Wextra -Werror)
        if(WIN32)
            target_compile_definitions(${_target} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${_target} PRIVATE -Wno-maybe-uninitialized)
        endif()
    endif()
endforeach()
