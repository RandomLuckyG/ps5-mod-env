cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{PS5_PAYLOAD_SDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{PS5_PAYLOAD_SDK}/toolchain/prospero.cmake" CACHE PATH "")
endif()

project(ps5_mod_env VERSION 1.3.3 LANGUAGES CXX)

# An SDK without the offsets of the newest firmwares builds fine and then fails on those consoles
option(ALLOW_OLD_SDK "Build with an SDK that has no offsets for firmware 14.42" OFF)
if(NOT ALLOW_OLD_SDK AND DEFINED ENV{PS5_PAYLOAD_SDK})
    file(READ "$ENV{PS5_PAYLOAD_SDK}/target/lib/crt1.o" CRT1_HEX HEX)
    if(NOT CRT1_HEX MATCHES "^(..)*00004214")
        message(FATAL_ERROR "This ps5-payload-sdk has no offsets for firmware 14.42. Use a newer one, or -DALLOW_OLD_SDK=ON.")
    endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SOURCES
    src/main.cpp
    src/safety.cpp
    src/log_hub.cpp
    src/mem_engine.cpp
    src/injector.cpp
    src/vfs_save.cpp
    src/vfs_apply.cpp
    src/plugin_service.cpp
    src/firmware_check.cpp
    src/console_io.cpp
    src/crash_logs.cpp
    src/pad_macro.cpp
    src/selftest.cpp
    src/ftp_server.cpp
    src/net_server.cpp
    src/handlers/util.cpp
    src/handlers/ai.cpp
    src/handlers/fs.cpp
    src/handlers/logs.cpp
    src/handlers/proc.cpp
    src/handlers/mem.cpp
    src/handlers/scan.cpp
    src/handlers/hooks.cpp
    src/handlers/debug.cpp
    src/handlers/watch.cpp
    src/handlers/observe.cpp
    src/handlers/macro.cpp
    src/handlers/exec.cpp
    src/handlers/sprx.cpp
    src/handlers/patch.cpp
    src/handlers/vfs_save.cpp
    src/handlers/console.cpp
    src/handlers/mods.cpp
    src/handlers/selftest.cpp
)

add_executable(ps5_mod_env.elf ${SOURCES})

target_include_directories(ps5_mod_env.elf PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(ps5_mod_env.elf PRIVATE PS5_MOD_ENV_VERSION="${PROJECT_VERSION}")
target_compile_options(ps5_mod_env.elf PRIVATE
    -Os
    -ffunction-sections
    -fdata-sections
    -fno-exceptions
    -fno-rtti
    -Wall
    -Wextra
    -Wno-unused-parameter
)
target_link_options(ps5_mod_env.elf PRIVATE -Wl,--gc-sections)
target_link_libraries(ps5_mod_env.elf PRIVATE pthread ScePad SceUserService dl)

set_target_properties(ps5_mod_env.elf PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist"
)

if(CMAKE_STRIP)
    add_custom_command(TARGET ps5_mod_env.elf POST_BUILD
        COMMAND ${CMAKE_STRIP} --strip-all "$<TARGET_FILE:ps5_mod_env.elf>"
        COMMENT "Stripping dist/ps5_mod_env.elf"
    )
endif()
