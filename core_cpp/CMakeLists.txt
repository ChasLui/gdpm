cmake_minimum_required(VERSION 3.20)
project(gdpm_core VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ZLIB REQUIRED)
find_package(CURL REQUIRED)

set(GDPM_CORE_SOURCES
    src/engine.cpp
    src/c_api.cpp
    targets/libgodot_host/libgodot_host.cpp
)

add_library(gdpm_core_static STATIC ${GDPM_CORE_SOURCES})
target_include_directories(gdpm_core_static PUBLIC include src)
target_link_libraries(gdpm_core_static PUBLIC ZLIB::ZLIB CURL::libcurl ${CMAKE_DL_LIBS})

add_library(gdpm_core SHARED ${GDPM_CORE_SOURCES})
target_include_directories(gdpm_core PUBLIC include src)
target_link_libraries(gdpm_core PUBLIC ZLIB::ZLIB CURL::libcurl ${CMAKE_DL_LIBS})
target_compile_definitions(gdpm_core PRIVATE GDPM_BUILDING_DLL)
set_target_properties(gdpm_core PROPERTIES OUTPUT_NAME "gdpm_core")

add_library(gdpm_wasm_obj OBJECT targets/wasm/wasm_entry.cpp)
target_include_directories(gdpm_wasm_obj PRIVATE include src)

add_executable(gdpm targets/cli_native/main.cpp)
target_link_libraries(gdpm PRIVATE gdpm_core_static)

add_executable(gdx targets/cli_native/gdx_main.cpp)
target_link_libraries(gdx PRIVATE gdpm_core_static)

foreach(_target IN ITEMS gdpm_core_static gdpm_core gdpm_wasm_obj gdpm gdx)
    if(MSVC)
        target_compile_options(${_target} PRIVATE /W4 /WX)
    else()
        target_compile_options(${_target} PRIVATE -Wall -Wextra -Werror)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${_target} PRIVATE -Wno-maybe-uninitialized)
        endif()
    endif()
endforeach()
