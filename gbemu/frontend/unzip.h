/* unzip.h - minimal ZIP reader (stored + deflate), libc-free.
 * Finds the first Game Boy ROM (.gb/.gbc/.cgb/.sgb) in an archive. */
#ifndef UNZIP_H
#define UNZIP_H

#include "../core/gb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UNZIP_OK          0
#define UNZIP_ERR_FORMAT  1   /* not a zip / corrupt */
#define UNZIP_ERR_NOROM   2   /* no .gb/.gbc inside */
#define UNZIP_ERR_METHOD  3   /* unsupported compression */
#define UNZIP_ERR_SIZE    4   /* output buffer too small */

/* Locate the ROM entry. On success *out_size is its uncompressed size. */
int unzip_find_rom(const gb_u8 *zip, gb_u32 zip_size, gb_u32 *entry, gb_u32 *out_size);
/* Extract the entry found by unzip_find_rom into out (out_size bytes). */
int unzip_extract(const gb_u8 *zip, gb_u32 zip_size, gb_u32 entry, gb_u8 *out, gb_u32 out_size);

/* raw DEFLATE decoder; returns 0 when exactly out_size bytes were produced */
int inflate_raw(const gb_u8 *src, gb_u32 src_size, gb_u8 *out, gb_u32 out_size);

#ifdef __cplusplus
}
#endif

#endif
