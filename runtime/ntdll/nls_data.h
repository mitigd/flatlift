/* Wine NLS tables compiled into the runtime (runtime/ntdll/embed_nls.py), so a
 * game build needs no Wine install on the player's machine. */
#pragma once

typedef struct FlNlsFile {
    const char *name;
    const unsigned char *data;
    unsigned size;
} FlNlsFile;

extern const FlNlsFile fl_nls_files[];
extern const unsigned fl_nls_count;
