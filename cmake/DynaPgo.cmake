# Clang IR PGO for the game executables. tools/goodluckos_pgo.py drives the whole
# generate -> collect -> merge -> use cycle; the cache variables below also work by hand.
set(DYNA_PGO "OFF" CACHE STRING "Clang IR profile-guided optimization: OFF, GENERATE or USE")
set_property(CACHE DYNA_PGO PROPERTY STRINGS OFF GENERATE USE)
set(DYNA_PGO_PROFILE "" CACHE FILEPATH "Merged .profdata read by DYNA_PGO=USE")
set(DYNA_PGO_RESOURCE_DIR "" CACHE PATH
    "Cross builds: link-only clang resource directory holding the target profile runtime")

if(DYNA_PGO STREQUAL "OFF")
    return()
endif()
if(NOT DYNA_PGO MATCHES "^(GENERATE|USE)$")
    message(FATAL_ERROR "DYNA_PGO must be OFF, GENERATE or USE")
endif()
if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang" OR MSVC)
    message(FATAL_ERROR "DYNA_PGO needs the GNU-style Clang driver")
endif()

# Every executable that links the instrumented libraries needs the runtime.
set(_pgo_programs)
foreach(_target IN ITEMS DynaBrothers1AOT DynaBrothers2AOT DynaBrothers1EN DynaBrothers2JP)
    if(TARGET ${_target})
        list(APPEND _pgo_programs ${_target})
    endif()
endforeach()
set(_pgo_targets ${_pgo_programs})
foreach(_target IN ITEMS retcomm_rbengine rl_achievements)
    if(TARGET ${_target})
        list(APPEND _pgo_targets ${_target})
    endif()
endforeach()

# Name file-local functions by source basename, so that a profile stays usable
# when the checkout moves. Both phases must agree.
set(_pgo_compile "SHELL:-mllvm -static-func-full-module-prefix=false")

if(DYNA_PGO STREQUAL "GENERATE")
    list(APPEND _pgo_compile -fprofile-generate)
    set(_pgo_link -fprofile-generate)
    if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "armv7l")
        if(NOT EXISTS "${DYNA_PGO_RESOURCE_DIR}/lib/arm-unknown-linux-gnueabihf/libclang_rt.profile.a")
            message(FATAL_ERROR "Set DYNA_PGO_RESOURCE_DIR (tools/goodluckos_pgo.py setup creates it)")
        endif()
        list(APPEND _pgo_link "-resource-dir=${DYNA_PGO_RESOURCE_DIR}")
        # The runtime is Android's ARM build; the shim supplies its two bionic symbols.
        add_library(DynaPgoShim OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/platform/goodluckos/pgo_shim.c")
    endif()
else()
    if(NOT EXISTS "${DYNA_PGO_PROFILE}")
        message(FATAL_ERROR "DYNA_PGO=USE needs DYNA_PGO_PROFILE=<merged .profdata>")
    endif()
    get_filename_component(_profile "${DYNA_PGO_PROFILE}" ABSOLUTE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_profile}")
    # The profile hash is on the command line so that new data recompiles every object.
    file(SHA256 "${_profile}" _profile_id)
    string(SUBSTRING "${_profile_id}" 0 16 _profile_id)
    list(APPEND _pgo_compile "-fprofile-use=${_profile}" "-DDYNA_PGO_PROFILE_ID=0x${_profile_id}"
        # Changed and new functions are reported and then optimized as without PGO.
        "SHELL:-mllvm -pgo-warn-missing-function" -Wno-error=backend-plugin)
    set(_pgo_link "-fprofile-use=${_profile}")
endif()

foreach(_target IN LISTS _pgo_targets)
    target_compile_options(${_target} PRIVATE ${_pgo_compile})
endforeach()
foreach(_target IN LISTS _pgo_programs)
    target_link_options(${_target} PRIVATE ${_pgo_link})
    if(TARGET DynaPgoShim)
        target_link_libraries(${_target} PRIVATE DynaPgoShim)
    endif()
endforeach()
message(STATUS "DYNA_PGO=${DYNA_PGO}: ${_pgo_targets}")
