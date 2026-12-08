add_library(vitabru_armv7 STATIC
    src/armv7/memory.cpp
    src/armv7/cpu.cpp
    src/armv7/arm.cpp
    src/armv7/thumb.cpp
)

add_library(VitaBru::Armv7 ALIAS vitabru_armv7)

target_include_directories(vitabru_armv7
    PUBLIC
        \${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(vitabru_armv7 PUBLIC cxx_std_20)
set_target_properties(vitabru_armv7 PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    target_compile_options(vitabru_armv7 PRIVATE /W4 /permissive-)
else()
    target_compile_options(vitabru_armv7 PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(VITABRU_BUILD_TESTS AND NOT ANDROID)
    enable_testing()
    add_executable(vitabru_armv7_tests tests/armv7_cpu_tests.cpp)
    target_link_libraries(vitabru_armv7_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_armv7_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_armv7_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_armv7_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_armv7_tests COMMAND vitabru_armv7_tests)
endif()
