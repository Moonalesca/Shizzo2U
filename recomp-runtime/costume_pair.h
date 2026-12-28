/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DOA2U_RECOMP_COSTUME_PAIR_H
#define DOA2U_RECOMP_COSTUME_PAIR_H

#include "big_xpr.h"
#include "mod_loader.h"
#include "xbe_file.h"

/* A mod costume installs only as a valid XPR and CAT together. extra_costumes.c
   installs by this check and mod_loader.c's netplay digest counts by it, so
   players whose digests match have the same stock outfits. */
typedef struct CostumeFile {
    const char *path;
    uint32_t size;
} CostumeFile;

enum { COSTUME_CAT_MAX_BYTES = 0x000c0000u };

static inline const char *costume_file_inspect(const char *key, bool model, uint32_t *bytes)
{
    const char *path = recomp_mod_replacement(key);
    if (path == NULL) return NULL;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    uint8_t head[12];
    const bool ok = fseek(f, 0, SEEK_END) == 0;
    const long end = ok ? ftell(f) : -1;
    const bool read_ok = end >= 12 && fseek(f, 0, SEEK_SET) == 0 && fread(head, 1u, sizeof head, f) == sizeof head;
    fclose(f);
    if (!read_ok || (unsigned long)end > UINT32_MAX) return NULL;
    uint32_t size = (uint32_t)end;
    if (model) {
        const uint32_t header = xbe_le32(head + 8u);
        if (memcmp(head, "XPR0", 4u) != 0 || xbe_le32(head + 4u) != size || header < 20u || header > size) return NULL;
        if (size > RECOMP_BIG_XPR_SLOT_BYTES) {
            if (header > RECOMP_BIG_XPR_SLOT_BYTES || size - header > RECOMP_BIG_XPR_MAX_DATA) return NULL;
            size = header; /* big_xpr.c loads the data section when the model opens */
        }
    } else if (size < 32u || size > COSTUME_CAT_MAX_BYTES || xbe_le32(head) != 32u) {
        return NULL;
    }
    *bytes = size;
    return path;
}

/* costumes/<c>/<stem>'s XPR, then its CAT; both paths are NULL unless both are valid.
   kind_label names an incomplete pair in the log, NULL for none. */
static inline bool costume_pair_inspect(unsigned c, const char *stem, const char *kind_label, CostumeFile pair[2])
{
    char key[48];
    snprintf(key, sizeof key, "costumes/%02u/%s.xpr", c, stem);
    pair[0].path = costume_file_inspect(key, true, &pair[0].size);
    snprintf(key, sizeof key, "costumes/%02u/%s.cat", c, stem);
    pair[1].path = costume_file_inspect(key, false, &pair[1].size);
    if (pair[0].path == NULL || pair[1].path == NULL) {
        if (kind_label != NULL && (pair[0].path != NULL || pair[1].path != NULL))
            fprintf(stderr, "recomp mods: incomplete %s %02u/%s skipped\n", kind_label, c, stem);
        pair[0].path = pair[1].path = NULL;
        return false;
    }
    return true;
}

#endif
