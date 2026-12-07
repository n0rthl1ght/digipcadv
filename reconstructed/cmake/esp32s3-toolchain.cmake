set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR xtensa)

set(ESP_TOOLCHAIN_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../.tools/esp-toolchain" CACHE PATH
    "Portable Espressif Xtensa toolchain")
set(CMAKE_C_COMPILER "${ESP_TOOLCHAIN_ROOT}/bin/xtensa-esp-elf-gcc")
set(CMAKE_CXX_COMPILER "${ESP_TOOLCHAIN_ROOT}/bin/xtensa-esp-elf-g++")
set(CMAKE_ASM_COMPILER "${ESP_TOOLCHAIN_ROOT}/bin/xtensa-esp-elf-gcc")
set(CMAKE_AR "${ESP_TOOLCHAIN_ROOT}/bin/xtensa-esp-elf-ar")
set(CMAKE_OBJCOPY "${ESP_TOOLCHAIN_ROOT}/bin/xtensa-esp-elf-objcopy")
set(CMAKE_SIZE "${ESP_TOOLCHAIN_ROOT}/bin/xtensa-esp-elf-size")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_FLAGS_INIT "-mdynconfig=${ESP_TOOLCHAIN_ROOT}/lib/xtensa_esp32s3.so -mlongcalls")
set(CMAKE_CXX_FLAGS_INIT "-mdynconfig=${ESP_TOOLCHAIN_ROOT}/lib/xtensa_esp32s3.so -mlongcalls")
