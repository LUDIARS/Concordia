# Celeritas needs a different Lorica revision from the ANA host. Keep the
# synthetic peer executable and its build completely separate from Lapilli.
cmake_minimum_required(VERSION 3.25)
project(ConcordiaIsolatedLink LANGUAGES CXX)
set(CELERITAS_BUILD_TESTS OFF CACHE BOOL "")
add_subdirectory("${CELERITAS_DIR}" celeritas EXCLUDE_FROM_ALL)
add_executable(concordia_isolated_link link.cpp)
target_link_libraries(concordia_isolated_link PRIVATE Celeritas::celeritas)
target_compile_features(concordia_isolated_link PRIVATE cxx_std_23)
lorica_harden_target(concordia_isolated_link)
