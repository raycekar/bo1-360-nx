# bo1zm - ReXGlue Recompiled Project
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(bo1zm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(generated/rexglue.cmake)

# Sources
set(BO1ZM_SOURCES
    src/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/bo1_online.cpp
    src/bo1zm_local_players.cpp
    src/bo1zm_script_patch.cpp
    src/bo1zm_debug.cpp
    src/bo1zm_memory.cpp
    src/bo1zm_jobs.cpp
    src/bo1zm_console.cpp
    src/bo1zm_options.cpp
    src/bo1zm_menus.cpp
    src/bo1zm_framerate.cpp
    src/bo1zm_party_trace.cpp
    src/bo1zm_party_widen.cpp
)

if(WIN32)
    add_executable(bo1zm WIN32 ${BO1ZM_SOURCES})
else()
    add_executable(bo1zm ${BO1ZM_SOURCES})
endif()

rexglue_setup_target(bo1zm GPU_PLUGINS xenos)

# rex_app.cpp (compiled into this target) includes imgui.h, but rexruntime links imgui privately, so the include
# path does not reach us when the SDK is a subdirectory (as in bo2-360-nx).
target_include_directories(bo1zm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
if(TARGET imgui)
    target_include_directories(bo1zm PRIVATE $<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>)
endif()
if(WIN32)
    target_link_options(bo1zm PRIVATE "LINKER:/errorlimit:0")  # every missing symbol in one link
    # Symbol map for crash triage (tools/crash_triage.py): native RVA -> sub_XXXXXXXX. Not shipped.
    target_link_options(bo1zm PRIVATE "LINKER:/map:${CMAKE_BINARY_DIR}/bo1zm.map")
    # PDB with line tables of the generated code (guest instruction of a fault). /debug drops the default
    # /opt:ref,icf, so keep them on. The PDB stays in the build folder.
    target_link_options(bo1zm PRIVATE "LINKER:/debug" "LINKER:/opt:ref" "LINKER:/opt:icf")
endif()
