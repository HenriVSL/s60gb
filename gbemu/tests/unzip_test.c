/* Verifies frontend/unzip.c: extracts the ROM from each zip given and
 * checks it against the CRC-32 stored in the archive. */
#include <stdio.h>
#include <stdlib.h>
#include "../frontend/unzip.h"

static unsigned crc32(const unsigned char *p, unsigned n)
{
    unsigned c = 0xFFFFFFFFu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1)); }
    return ~c;
}

int main(int argc, char **argv)
{
    int i, ok = 0, bad = 0, norom = 0;
    for (i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        long n; unsigned char *z, *out; gb_u32 entry, size; int r;
        if (!f) continue;
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        z = malloc(n); if (fread(z, 1, n, f) != (size_t)n) { fclose(f); continue; } fclose(f);
        r = unzip_find_rom(z, n, &entry, &size);
        if (r == UNZIP_ERR_NOROM) { norom++; free(z); continue; }
        if (r) { printf("FIND %d %s\n", r, argv[i]); bad++; free(z); continue; }
        out = malloc(size ? size : 1);
        r = unzip_extract(z, n, entry, out, size);
        if (r || crc32(out, size) != (z[entry+16] | z[entry+17]<<8 | z[entry+18]<<16 | (unsigned)z[entry+19]<<24)) {
            printf("BAD %d %s\n", r, argv[i]); bad++;
        } else ok++;
        free(out); free(z);
    }
    printf("%d ok, %d bad, %d without rom\n", ok, bad, norom);
    return bad != 0;
}
