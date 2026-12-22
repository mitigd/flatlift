cmake_minimum_required(VERSION 3.20)
project(flatlift_widl C)

set(WINE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/wine")
set(WIDL_DIR "${WINE_SRC}/tools/widl")
set(WRC_DIR  "${WINE_SRC}/tools/wrc")

find_package(BISON REQUIRED)
find_package(FLEX REQUIRED)

BISON_TARGET(widl_parser "${WIDL_DIR}/parser.y" "${CMAKE_CURRENT_BINARY_DIR}/parser.tab.c"
    DEFINES_FILE "${CMAKE_CURRENT_BINARY_DIR}/parser.tab.h")
FLEX_TARGET(widl_lexer "${WIDL_DIR}/parser.l" "${CMAKE_CURRENT_BINARY_DIR}/parser.yy.c"
    COMPILE_FLAGS "-P parser_")
ADD_FLEX_BISON_DEPENDENCY(widl_lexer widl_parser)

BISON_TARGET(wpp_parser "${WRC_DIR}/ppy.y" "${CMAKE_CURRENT_BINARY_DIR}/ppy.tab.c"
    DEFINES_FILE "${CMAKE_CURRENT_BINARY_DIR}/ppy.tab.h")
FLEX_TARGET(wpp_lexer "${WRC_DIR}/ppl.l" "${CMAKE_CURRENT_BINARY_DIR}/ppl.yy.c"
    COMPILE_FLAGS "-P ppy_")
ADD_FLEX_BISON_DEPENDENCY(wpp_lexer wpp_parser)

add_executable(widl
    "${WIDL_DIR}/attribute.c"
    "${WIDL_DIR}/client.c"
    "${WIDL_DIR}/expr.c"
    "${WIDL_DIR}/hash.c"
    "${WIDL_DIR}/header.c"
    "${WIDL_DIR}/metadata.c"
    "${WIDL_DIR}/proxy.c"
    "${WIDL_DIR}/register.c"
    "${WIDL_DIR}/server.c"
    "${WIDL_DIR}/typegen.c"
    "${WIDL_DIR}/typelib.c"
    "${WIDL_DIR}/typetree.c"
    "${WIDL_DIR}/utils.c"
    "${WIDL_DIR}/widl.c"
    "${WIDL_DIR}/write_msft.c"
    "${WIDL_DIR}/write_sltg.c"
    "${WRC_DIR}/wpp.c"
    ${BISON_widl_parser_OUTPUTS}
    ${FLEX_widl_lexer_OUTPUTS}
    ${BISON_wpp_parser_OUTPUTS}
    ${FLEX_wpp_lexer_OUTPUTS}
)

target_include_directories(widl PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${WIDL_DIR}"
    "${WRC_DIR}"
    "${WINE_SRC}/include"
)
target_compile_definitions(widl PRIVATE _GNU_SOURCE __WINE_PE_BUILD=0)
target_compile_options(widl PRIVATE -O2 -Wno-unused-function -Wno-unused-parameter -Wno-sign-compare -Wno-implicit-fallthrough)
