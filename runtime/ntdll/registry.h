/* Registry contents a port compiles in.
 *
 * A port defines
 *     const FlRegEntry fl_registry[] = { FL_REG_SZ(...), FL_REG_DWORD(...), ..., FL_REG_END };
 * and flatlift's NT registry (ntdll/reg.c) starts with those keys and values.
 * Keys are written "HKLM\\Software\\..." or "HKCU\\Software\\..." (HKEY_LOCAL_MACHINE /
 * HKEY_CURRENT_USER spelled out also work). Strings are UTF-8 and stored as UTF-16 REG_SZ.
 * The registry lives in memory: values the game writes last until it exits. */
#pragma once
#include <stdint.h>

typedef struct FlRegEntry {
    const char *key;      /* NULL ends the table */
    const char *name;     /* NULL: create the key only; "" is the key's default value */
    uint32_t type;        /* REG_SZ (1), REG_EXPAND_SZ (2), REG_BINARY (3), REG_DWORD (4) */
    const char *str;      /* REG_SZ / REG_EXPAND_SZ */
    uint32_t dword;       /* REG_DWORD */
    const void *bin;      /* REG_BINARY */
    uint32_t bin_size;
} FlRegEntry;

#define FL_REG_KEY(k)                { (k), 0, 0, 0, 0, 0, 0 }
#define FL_REG_SZ(k, n, s)           { (k), (n), 1u, (s), 0, 0, 0 }
#define FL_REG_EXPAND_SZ(k, n, s)    { (k), (n), 2u, (s), 0, 0, 0 }
#define FL_REG_DWORD(k, n, v)        { (k), (n), 4u, 0, (uint32_t)(v), 0, 0 }
#define FL_REG_BINARY(k, n, p, size) { (k), (n), 3u, 0, 0, (p), (uint32_t)(size) }
#define FL_REG_END                   { 0, 0, 0, 0, 0, 0, 0 }
