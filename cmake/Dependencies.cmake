# Third-party dependencies. All are permissive (MIT / BSD / Apache-2.0 / public domain)
# except open62541 (MPL-2.0, file-level copyleft: unmodified use is fine for a closed product).
# See THIRD_PARTY.md.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# The vision core (skv_core) has no third-party dependency except the bundled stb headers.

if(SKV_BUILD_RUNTIME OR SKV_BUILD_TESTS)
  # nlohmann/json (MIT)
  find_package(nlohmann_json 3.11 QUIET)
  if(NOT nlohmann_json_FOUND)
    FetchContent_Declare(nlohmann_json
      URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
      DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(nlohmann_json)
  endif()
endif()

if(SKV_BUILD_RUNTIME)
  # cpp-httplib (MIT), header only
  FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.70.0
    GIT_SHALLOW ON)
  FetchContent_GetProperties(httplib)
  if(NOT httplib_POPULATED)
    FetchContent_Populate(httplib)
  endif()
  add_library(skv_httplib INTERFACE)
  target_include_directories(skv_httplib SYSTEM INTERFACE ${httplib_SOURCE_DIR})
  find_package(Threads REQUIRED)
  target_link_libraries(skv_httplib INTERFACE Threads::Threads)
  if(WIN32)
    target_link_libraries(skv_httplib INTERFACE ws2_32 crypt32)
  endif()

  if(SKV_WITH_OPCUA)
    # open62541 (MPL-2.0)
    set(UA_ENABLE_AMALGAMATION OFF CACHE BOOL "" FORCE)
    set(UA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(UA_BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(UA_ENABLE_ENCRYPTION OFF CACHE STRING "" FORCE)
    set(UA_LOGLEVEL 400 CACHE STRING "" FORCE)
    set(UA_FORCE_WERROR OFF CACHE BOOL "" FORCE)
    # open62541 turns on LTO when this is undefined; LTO archives break linking with
    # mixed toolchains (e.g. clang + GNU ld), so keep it off.
    if(NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION)
      set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
    endif()
    FetchContent_Declare(open62541
      GIT_REPOSITORY https://github.com/open62541/open62541.git
      GIT_TAG v1.4.14
      GIT_SHALLOW ON)
    FetchContent_MakeAvailable(open62541)
  endif()
endif()

if(SKV_BUILD_TESTS)
  find_package(GTest 1.12 QUIET)
  if(NOT GTest_FOUND)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
      DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(googletest)
  endif()
endif()
