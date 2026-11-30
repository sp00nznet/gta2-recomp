# =============================================================================
# GTA2 (1999) - static recompilation host (32-bit, MSVC x86)
#
#   py -3 tools/lift.py original/GTA2   # -> src/recomp/gen/ (from your copy)
#   build.cmd                            # -> build/gta2recomp.exe
#   py -3 tools/run.py --secs 60 -- --run --watchdog 55
# =============================================================================
cmake_minimum_required(VERSION 3.20)
# The C runtime linked in: a test VM has no 32-bit VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(gta2 C)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "the host must be 32-bit: use build.cmd (vcvarsall amd64_x86)")
endif()
if(NOT MSVC)
  message(FATAL_ERROR "runtime/native32 is MSVC x86 inline assembly")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# pcrecomp main (the TAC unwrap, runtime/gpu3d, runtime/present).
set(PCRECOMP "$ENV{PCRECOMP}" CACHE PATH "pcrecomp checkout")
if(NOT PCRECOMP)
  foreach(cand ../pcrecomp)
    if(EXISTS "${CMAKE_SOURCE_DIR}/${cand}/runtime/native32/native32.h")
      get_filename_component(PCRECOMP "${CMAKE_SOURCE_DIR}/${cand}" ABSOLUTE)
      break()
    endif()
  endforeach()
endif()
include(${PCRECOMP}/cmake/pcrecomp_gen.cmake)
include(${PCRECOMP}/cmake/pcrecomp_gpu3d.cmake)
include(${PCRECOMP}/cmake/pcrecomp_present.cmake)

set(HOST_SOURCES
  src/host/host.c
  src/video/dd.c src/video/d3d.c src/video/raster.c src/video/present.c
  src/sound/mss.c src/sound/miles_shim.c src/sound/mixer.c)
add_executable(gta2
  ${HOST_SOURCES}
  ${PCRECOMP}/runtime/native32/native32.c
  ${PCRECOMP}/runtime/native32/modules32.c
  ${PCRECOMP}/runtime/recomp32/image_loader.c
  ${PCRECOMP}/runtime/recomp32/recomp_trace.c
)
# The generated C at /Od: 50,000 functions build in minutes (-DPCRECOMP_GEN_OPT=ON for /O2).
pcrecomp_gen_sources(gta2)
pcrecomp_gpu3d(gta2)     # the remaster's 3D: Direct3D 11 at the window's size
pcrecomp_present(gta2)   # its window: F10, F11, the ini, the pad
target_include_directories(gta2 PRIVATE
  src/host src/recomp/gen ${PCRECOMP}/runtime/native32 ${PCRECOMP}/runtime/recomp32)
target_compile_definitions(gta2 PRIVATE RECOMP_RETADDR=0u _CRT_SECURE_NO_WARNINGS
                                        RECOMP_FLAT_MEMORY RECOMP_LOCAL_REGS HAS_SDL2=0)
# Linked high and not relocatable, so 0x00400000..0x01013000 is free for the
# three modules. /NXCOMPAT is load-bearing: a native call into guest code
# faults, and that fault is the callback trampoline.
target_link_options(gta2 PRIVATE /BASE:0x60000000 /FIXED:NO /DYNAMICBASE:NO
                                 /NXCOMPAT /LARGEADDRESSAWARE /STACK:0x40000
                                 /MANIFESTUAC:NO /MAP)
set_source_files_properties(${HOST_SOURCES} PROPERTIES COMPILE_OPTIONS "/W3")
target_link_libraries(gta2 PRIVATE user32 gdi32 kernel32 winmm advapi32 ole32 uuid dxguid)

option(GTA2_TRACE "record a ring buffer of lifted function entries" OFF)
if(GTA2_TRACE)
  target_compile_definitions(gta2 PRIVATE RECOMP_TRACE=1)
endif()

# The output name keeps Windows' compatibility database off the host.
set_target_properties(gta2 PROPERTIES OUTPUT_NAME gta2recomp)
