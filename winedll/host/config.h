/* Minimal Linux host config.h for building third_party/wine/tools/widl */
#pragma once
#define __WINE_CONFIG_H
#define RTL_IMAGE_MAX_DOS_HEADER 0x10000000u
#define HAVE_GETOPT_LONG 1
#define HAVE_GETOPT_H 1
#define HAVE_UNISTD_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_MMAN_H 1
#define HAVE_FCNTL_H 1
#define HAVE_DIRECT_H 0
#define HAVE_STRCASECMP 1
#define HAVE_STRNCASECMP 1
#define HAVE_STRNLEN 1
#define HAVE_STRTOLL 1
#define HAVE_STRTOULL 1
#define HAVE_VSNPRINTF 1
#define HAVE_SNPRINTF 1
#define HAVE_ASPRINTF 1
#define HAVE_MKSTEMPS 1
#define HAVE_LSTAT 1
#define PACKAGE_VERSION "11.0"
#define PACKAGE_STRING "Wine 11.0"
#define INCLUDEDIR "/usr/include"
#define BINDIR "/usr/bin"
#define LIBDIR "/usr/lib"
#define SONAME_LIBZ "libz.so.1"
#define WORDS_BIGENDIAN 0
#undef WORDS_BIGENDIAN
