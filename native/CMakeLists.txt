add_library(vitabru_armv7 STATIC
    src/firmware/pup.cpp
    src/firmware/sce_metadata.cpp
    src/armv7/memory.cpp
    src/armv7/virtual_memory.cpp
    src/armv7/elf_loader.cpp
    src/armv7/module_linker.cpp
    src/armv7/import_patcher.cpp
    src/armv7/hle_registry.cpp
    src/armv7/system_module_provider.cpp
    src/armv7/application.cpp
    src/armv7/game_boot.cpp
    src/armv7/kernel_runtime.cpp
    src/armv7/cpu.cpp
    src/armv7/arm.cpp
    src/armv7/armv7_extended.cpp
    src/armv7/thumb2.cpp
    src/armv7/vfp.cpp
    src/armv7/neon.cpp
    src/armv7/thumb.cpp
    src/gxm/runtime.cpp
)

# The VFP interpreter temporarily changes the host rounding mode to honor FPSCR.RMode.
if(MSVC)
    set_source_files_properties(src/armv7/vfp.cpp PROPERTIES COMPILE_OPTIONS "/fp:strict")
else()
    set_source_files_properties(src/armv7/vfp.cpp PROPERTIES COMPILE_OPTIONS "-frounding-math")
endif()

add_library(VitaBru::Armv7 ALIAS vitabru_armv7)

find_package(ZLIB REQUIRED)
target_link_libraries(vitabru_armv7 PUBLIC ZLIB::ZLIB)

# OpenSSL is optional for non-Android builds and is supplied by the Android
# application/toolchain when retail SCE metadata decryption is enabled.
find_package(OpenSSL QUIET COMPONENTS Crypto)
if(OpenSSL_FOUND)
    target_sources(vitabru_armv7 PRIVATE src/firmware/sce_crypto_openssl.cpp)
    target_link_libraries(vitabru_armv7 PUBLIC OpenSSL::Crypto)
    target_compile_definitions(vitabru_armv7 PUBLIC VITABRU_HAS_OPENSSL=1)
else()
    target_compile_definitions(vitabru_armv7 PUBLIC VITABRU_HAS_OPENSSL=0)
endif()

target_include_directories(vitabru_armv7
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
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

    add_executable(vitabru_armv7_extended_tests tests/armv7_extended_tests.cpp)
    target_link_libraries(vitabru_armv7_extended_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_armv7_extended_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_armv7_extended_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_armv7_extended_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_armv7_extended_tests COMMAND vitabru_armv7_extended_tests)

    add_executable(vitabru_neon_tests tests/neon_tests.cpp)
    target_link_libraries(vitabru_neon_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_neon_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_neon_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_neon_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_neon_tests COMMAND vitabru_neon_tests)

    add_executable(vitabru_memory_tests tests/virtual_memory_tests.cpp)
    target_link_libraries(vitabru_memory_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_memory_tests PRIVATE cxx_std_20)
    add_test(NAME vitabru_memory_tests COMMAND vitabru_memory_tests)

    add_executable(vitabru_memory_cpu_tests tests/memory_cpu_integration_tests.cpp)
    target_link_libraries(vitabru_memory_cpu_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_memory_cpu_tests PRIVATE cxx_std_20)
    add_test(NAME vitabru_memory_cpu_tests COMMAND vitabru_memory_cpu_tests)

    add_executable(vitabru_elf_loader_tests tests/elf_loader_tests.cpp)
    target_link_libraries(vitabru_elf_loader_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_elf_loader_tests PRIVATE cxx_std_20)
    add_test(NAME vitabru_elf_loader_tests COMMAND vitabru_elf_loader_tests)

    add_executable(vitabru_module_linker_tests tests/module_linker_tests.cpp)
    target_link_libraries(vitabru_module_linker_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_module_linker_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_module_linker_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_module_linker_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_module_linker_tests COMMAND vitabru_module_linker_tests)

    add_executable(vitabru_import_patcher_tests tests/import_patcher_tests.cpp)
    target_link_libraries(vitabru_import_patcher_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_import_patcher_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_import_patcher_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_import_patcher_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_import_patcher_tests COMMAND vitabru_import_patcher_tests)

    add_executable(vitabru_kernel_runtime_tests tests/kernel_runtime_tests.cpp)
    target_link_libraries(vitabru_kernel_runtime_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_kernel_runtime_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_kernel_runtime_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_kernel_runtime_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_kernel_runtime_tests COMMAND vitabru_kernel_runtime_tests)

    add_executable(vitabru_gxm_tests tests/gxm_runtime_tests.cpp)
    target_link_libraries(vitabru_gxm_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_gxm_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_gxm_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_gxm_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_gxm_tests COMMAND vitabru_gxm_tests)

    add_executable(vitabru_system_module_provider_tests tests/system_module_provider_tests.cpp)
    target_link_libraries(vitabru_system_module_provider_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_system_module_provider_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_system_module_provider_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_system_module_provider_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_system_module_provider_tests COMMAND vitabru_system_module_provider_tests)

    add_executable(vitabru_application_tests tests/application_tests.cpp)
    target_link_libraries(vitabru_application_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_application_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_application_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_application_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_application_tests COMMAND vitabru_application_tests)


    add_executable(vitabru_pup_tests tests/pup_tests.cpp)
    target_link_libraries(vitabru_pup_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_pup_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_pup_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_pup_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_pup_tests COMMAND vitabru_pup_tests)


    add_executable(vitabru_sce_metadata_tests tests/sce_metadata_tests.cpp)
    target_link_libraries(vitabru_sce_metadata_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_sce_metadata_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_sce_metadata_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_sce_metadata_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_sce_metadata_tests COMMAND vitabru_sce_metadata_tests)

    add_executable(vitabru_game_boot_tests tests/game_boot_tests.cpp)
    target_link_libraries(vitabru_game_boot_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_game_boot_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_game_boot_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_game_boot_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_game_boot_tests COMMAND vitabru_game_boot_tests)
endif()
