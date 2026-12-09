add_library(vitabru_armv7 STATIC
    src/armv7/memory.cpp
    src/armv7/virtual_memory.cpp
    src/armv7/elf_loader.cpp
    src/armv7/module_linker.cpp
    src/armv7/import_patcher.cpp
    src/armv7/hle_registry.cpp
    src/armv7/system_module_provider.cpp
    src/armv7/application.cpp
    src/armv7/vita_archive.cpp
    src/armv7/game_boot.cpp
    src/armv7/kernel_runtime.cpp
    src/armv7/cpu.cpp
    src/armv7/arm.cpp
    src/armv7/vfp.cpp
    src/armv7/neon.cpp
    src/armv7/thumb.cpp
    src/gxm/runtime.cpp
    src/gxm/gles3_backend.cpp
    src/gxm/vulkan_backend.cpp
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

if(ANDROID)
    target_sources(vitabru_armv7 PRIVATE src/gxm/gles3_backend_android.cpp)
    target_link_libraries(vitabru_armv7 PUBLIC GLESv3 vulkan)
else()
    find_package(Vulkan REQUIRED)
    target_link_libraries(vitabru_armv7 PUBLIC Vulkan::Vulkan)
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


    add_executable(vitabru_gles3_backend_tests tests/gles3_backend_tests.cpp)
    target_link_libraries(vitabru_gles3_backend_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_gles3_backend_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_gles3_backend_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_gles3_backend_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_gles3_backend_tests COMMAND vitabru_gles3_backend_tests)

    add_executable(vitabru_vulkan_backend_tests tests/vulkan_backend_tests.cpp)
    target_link_libraries(vitabru_vulkan_backend_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_vulkan_backend_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_vulkan_backend_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_vulkan_backend_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_vulkan_backend_tests COMMAND vitabru_vulkan_backend_tests)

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

    add_executable(vitabru_vita_archive_tests tests/vita_archive_tests.cpp)
    target_link_libraries(vitabru_vita_archive_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_vita_archive_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_vita_archive_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_vita_archive_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_vita_archive_tests COMMAND vitabru_vita_archive_tests)

    add_executable(vitabru_application_tests tests/application_tests.cpp)
    target_link_libraries(vitabru_application_tests PRIVATE VitaBru::Armv7)
    target_compile_features(vitabru_application_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(vitabru_application_tests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(vitabru_application_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME vitabru_application_tests COMMAND vitabru_application_tests)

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
