cmake_minimum_required(VERSION 3.22)
project(VitaBru VERSION 0.1.0 LANGUAGES CXX)

include(CTest)

option(VITABRU_BUILD_TESTS "Build the native ARMv7 interpreter tests" ON)
add_subdirectory(native)
