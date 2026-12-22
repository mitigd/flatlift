cmake_minimum_required(VERSION 3.21)
project(flatlift_launcher LANGUAGES C CXX)

find_package(SDL3 3.4 REQUIRED CONFIG) # SDL_LoadSurface (PNG)
find_package(SDL3_ttf 3.2 REQUIRED CONFIG)
find_package(CURL 7.85 REQUIRED)
find_package(LibArchive REQUIRED)
find_package(Threads REQUIRED)
if(NOT WIN32)
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
endif()

set(PORT_GAME_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/examples/game.c" CACHE FILEPATH
    "Port config/game.c defining fl_game_name (compiled as C)")
set(PORT_LAUNCHER_THEME "" CACHE FILEPATH
    "Port-owned assets/launcher/theme.ini; empty uses generic fallback colors")
get_filename_component(port_config_dir "${PORT_GAME_CONFIG}" DIRECTORY)
get_filename_component(port_default_source "${port_config_dir}" DIRECTORY)
set(PORT_SOURCE_DIR "${port_default_source}" CACHE PATH "Port source packaged beside the launcher")

add_library(launcher_tasks Toolchain.cpp Build.cpp)
target_compile_features(launcher_tasks PUBLIC cxx_std_20)
target_link_libraries(launcher_tasks PUBLIC SDL3::SDL3 CURL::libcurl LibArchive::LibArchive Threads::Threads)
if(WIN32)
    find_package(ZLIB REQUIRED)
    target_link_libraries(launcher_tasks PUBLIC bcrypt shell32 ole32)
    target_link_libraries(launcher_tasks PUBLIC ZLIB::ZLIB)
    target_compile_definitions(launcher_tasks PRIVATE LIBARCHIVE_STATIC)
else()
    target_link_libraries(launcher_tasks PUBLIC OpenSSL::Crypto)
    # A static libarchive (tools/port/linux-appimage.sh) needs its codecs listed.
    if(LibArchive_LIBRARIES MATCHES "\\.a$")
        find_package(LibLZMA REQUIRED)
        find_package(ZLIB REQUIRED)
        target_link_libraries(launcher_tasks PUBLIC LibLZMA::LibLZMA ZLIB::ZLIB)
    endif()
endif()
add_executable(port-launcher main.cpp "${PORT_GAME_CONFIG}")
set(PORT_LAUNCHER_NAME "port-launcher" CACHE STRING "Launcher executable filename")
set_target_properties(port-launcher PROPERTIES OUTPUT_NAME "${PORT_LAUNCHER_NAME}")
if(WIN32)
    target_sources(port-launcher PRIVATE launcher.rc)
    target_include_directories(port-launcher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    foreach(sdl_target SDL3::SDL3-shared SDL3_ttf::SDL3_ttf-shared)
        if(TARGET ${sdl_target})
            add_custom_command(TARGET port-launcher POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "$<TARGET_FILE:${sdl_target}>" "$<TARGET_FILE_DIR:port-launcher>")
        endif()
    endforeach()
    if(MSVC)
        target_link_options(port-launcher PRIVATE /MANIFEST:NO)
    endif()
endif()
target_compile_features(port-launcher PRIVATE cxx_std_20)
target_link_libraries(port-launcher PRIVATE launcher_tasks SDL3_ttf::SDL3_ttf)
add_executable(flatlift-tools ToolchainCLI.cpp)
target_link_libraries(flatlift-tools PRIVATE launcher_tasks)
if(MSVC)
    target_compile_options(port-launcher PRIVATE /W4)
else()
    target_compile_options(port-launcher PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(launcher_tasks PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_custom_command(TARGET port-launcher POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:port-launcher>/assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/NotoSans-Regular.ttf"
        "$<TARGET_FILE_DIR:port-launcher>/assets/font.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/LICENSE-NotoSans.txt"
        "$<TARGET_FILE_DIR:port-launcher>/assets/LICENSE-NotoSans.txt"
    # Glyphs Noto Sans lacks (arrows, check mark) come from DejaVu Sans.
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/menu/assets/DejaVuSans.ttf"
        "$<TARGET_FILE_DIR:port-launcher>/assets/fallback.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/menu/assets/LICENSE-DejaVu.txt"
        "$<TARGET_FILE_DIR:port-launcher>/assets/LICENSE-DejaVu.txt")
if(EXISTS "${PORT_SOURCE_DIR}/port-build.ini")
    add_custom_command(TARGET port-launcher POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:port-launcher>/source"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PORT_SOURCE_DIR}/port-build.ini"
            "$<TARGET_FILE_DIR:port-launcher>/source/port-build.ini")
    foreach(port_folder config overrides)
        if(IS_DIRECTORY "${PORT_SOURCE_DIR}/${port_folder}")
            add_custom_command(TARGET port-launcher POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PORT_SOURCE_DIR}/${port_folder}"
                    "$<TARGET_FILE_DIR:port-launcher>/source/${port_folder}")
        endif()
    endforeach()
endif()
# Package the port's theme and its companion assets, never a shared game-theme tree.
if(PORT_LAUNCHER_THEME)
    get_filename_component(PORT_THEME_DIR "${PORT_LAUNCHER_THEME}" DIRECTORY)
    file(COPY "${PORT_THEME_DIR}/" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/assets/port")
    configure_file("${PORT_LAUNCHER_THEME}"
        "${CMAKE_CURRENT_BINARY_DIR}/assets/port/theme.ini" COPYONLY)
endif()

include(CTest)
if(BUILD_TESTING AND NOT WIN32)
    add_executable(test-launcher-toolchain tests/toolchain.cpp)
    target_include_directories(test-launcher-toolchain PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(test-launcher-toolchain PRIVATE -UNDEBUG)
    target_link_libraries(test-launcher-toolchain PRIVATE launcher_tasks)
    add_test(NAME launcher-toolchain COMMAND test-launcher-toolchain)
endif()

if(BUILD_TESTING)
    add_executable(test-launcher-build tests/build.cpp)
    target_include_directories(test-launcher-build PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC)
        target_compile_options(test-launcher-build PRIVATE /UNDEBUG)
    else()
        target_compile_options(test-launcher-build PRIVATE -UNDEBUG)
    endif()
    target_link_libraries(test-launcher-build PRIVATE launcher_tasks)
    add_test(NAME launcher-build COMMAND test-launcher-build)
endif()
