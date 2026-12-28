/*
 * QEMU texture swizzling routines
 *
 * Copyright (c) 2015 Jannik Vogel
 * Copyright (c) 2013 espes
 * Copyright (c) 2007-2010 The Nouveau Project.
 * Copyright (c) 2025 Matt Borgerson
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <http://www.gnu.org/licenses/>.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "swizzle.h"

/*
 * Helpers for converting to and from swizzled (Z-ordered) texture formats.
 * Swizzled textures store pixels in a more cache-friendly layout for rendering
 * than linear textures.
 * Width, height, and depth must be powers of two.
 * See also:
 * https://en.wikipedia.org/wiki/Z-order_curve
 */

/*
 * Create masks representing the interleaving of each linear texture dimension (x, y, z).
 * These can be used to map linear texture coordinates to a swizzled "Z" offset.
 * For example, a 2D 8x32 texture needs 3 bits for x, and 5 bits for y:
 * mask_x:  00010101
 * mask_y:  11101010
 * mask_z:  00000000
 * for "Z": yyyxyxyx
 */
void generate_swizzle_masks(unsigned int width,
                            unsigned int height,
                            unsigned int depth,
                            uint32_t *mask_x,
                            uint32_t *mask_y,
                            uint32_t *mask_z)
{
    uint32_t x = 0, y = 0, z = 0;
    uint32_t bit = 1;
    uint32_t mask_bit = 1;
    bool done;
    do {
        done = true;
        if (bit < width) {
            x |= mask_bit;
            mask_bit <<= 1;
            done = false;
        }
        if (bit < height) {
            y |= mask_bit;
            mask_bit <<= 1;
            done = false;
        }
        if (bit < depth) {
            z |= mask_bit;
            mask_bit <<= 1;
            done = false;
        }
        bit <<= 1;
    } while (!done);
    assert((x ^ y ^ z) == (mask_bit - 1)); /* masks are mutually exclusive */
    *mask_x = x;
    *mask_y = y;
    *mask_z = z;
}

static inline void swizzle_box_internal(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    unsigned int depth,
    uint8_t *dst_buf,
    unsigned int row_pitch,
    unsigned int slice_pitch,
    unsigned int bytes_per_pixel)
{
    uint32_t mask_x, mask_y, mask_z;
    generate_swizzle_masks(width, height, depth, &mask_x, &mask_y, &mask_z);

    /*
     * Map linear texture to swizzled texture using swizzle masks.
     * https://fgiesen.wordpress.com/2011/01/17/texture-tiling-and-swizzling/
     */

    int x, y, z;
    int off_z = 0;
    for (z = 0; z < depth; z++) {
        int off_y = 0;
        for (y = 0; y < height; y++) {
            int off_x = 0;
            const uint8_t *src_tmp = src_buf + y * row_pitch;
            uint8_t *dst_tmp = dst_buf + (off_y + off_z) * bytes_per_pixel;
            for (x = 0; x < width; x++) {
                const uint8_t *src = src_tmp + x * bytes_per_pixel;
                uint8_t *dst = dst_tmp + off_x * bytes_per_pixel;
                memcpy(dst, src, bytes_per_pixel);

                /*
                 * Increment x offset, letting the increment
                 * ripple through bits that aren't in the mask.
                 * Equivalent to:
                 * off_x = (off_x + (~mask_x + 1)) & mask_x;
                 */
                off_x = (off_x - mask_x) & mask_x;
            }
            off_y = (off_y - mask_y) & mask_y;
        }
        src_buf += slice_pitch;
        off_z = (off_z - mask_z) & mask_z;
    }
}

static inline void unswizzle_box_internal(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    unsigned int depth,
    uint8_t *dst_buf,
    unsigned int row_pitch,
    unsigned int slice_pitch,
    unsigned int bytes_per_pixel)
{
    uint32_t mask_x, mask_y, mask_z;
    generate_swizzle_masks(width, height, depth, &mask_x, &mask_y, &mask_z);

    int x, y, z;
    int off_z = 0;
    for (z = 0; z < depth; z++) {
        int off_y = 0;
        for (y = 0; y < height; y++) {
            int off_x = 0;
            const uint8_t *src_tmp = src_buf + (off_y + off_z) * bytes_per_pixel;
            uint8_t *dst_tmp = dst_buf + y * row_pitch;
            for (x = 0; x < width; x++) {
                const uint8_t *src = src_tmp + off_x * bytes_per_pixel;
                uint8_t *dst = dst_tmp + x * bytes_per_pixel;
                memcpy(dst, src, bytes_per_pixel);

                off_x = (off_x - mask_x) & mask_x;
            }
            off_y = (off_y - mask_y) & mask_y;
        }
        dst_buf += slice_pitch;
        off_z = (off_z - mask_z) & mask_z;
    }
}

/* Multiversioned to optimize for common bytes_per_pixel */         \
#define C(m, bpp)                                                   \
    m##_internal(src_buf, width, height, depth, dst_buf, row_pitch, \
                 slice_pitch, bpp)
#define MULTIVERSION(m)                                                     \
    void m(const uint8_t *src_buf, unsigned int width, unsigned int height, \
           unsigned int depth, uint8_t *dst_buf, unsigned int row_pitch,    \
           unsigned int slice_pitch, unsigned int bytes_per_pixel)          \
    {                                                                       \
        switch (bytes_per_pixel) {                                          \
        case 1:                                                             \
            C(m, 1);                                                        \
            break;                                                          \
        case 2:                                                             \
            C(m, 2);                                                        \
            break;                                                          \
        case 3:                                                             \
            C(m, 3);                                                        \
            break;                                                          \
        case 4:                                                             \
            C(m, 4);                                                        \
            break;                                                          \
        default:                                                            \
            C(m, bytes_per_pixel);                                          \
        }                                                                   \
    }

MULTIVERSION(swizzle_box)
MULTIVERSION(unswizzle_box)

#undef C
#undef MULTIVERSION

void swizzle_subrect(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    unsigned int dst_width,
    unsigned int dst_height,
    uint8_t *dst_buf,
    unsigned int row_pitch,
    unsigned int bytes_per_pixel)
{
    uint32_t mask_x, mask_y, mask_z;
    generate_swizzle_masks(dst_width, dst_height, 1, &mask_x, &mask_y, &mask_z);

    if (bytes_per_pixel == 4) {
        uint32_t off_y = 0;
        uint32_t *dst32 = (uint32_t *)dst_buf;
        for (unsigned int y = 0; y < height; y++) {
            uint32_t off_x = 0;
            const uint32_t *src32 = (const uint32_t *)(src_buf + y * row_pitch);
            uint32_t *d = dst32 + off_y;
            for (unsigned int x = 0; x < width; x++) {
                d[off_x] = src32[x];
                off_x = (off_x - mask_x) & mask_x;
            }
            off_y = (off_y - mask_y) & mask_y;
        }
    } else if (bytes_per_pixel == 2) {
        uint32_t off_y = 0;
        uint16_t *dst16 = (uint16_t *)dst_buf;
        for (unsigned int y = 0; y < height; y++) {
            uint32_t off_x = 0;
            const uint16_t *src16 = (const uint16_t *)(src_buf + y * row_pitch);
            uint16_t *d = dst16 + off_y;
            for (unsigned int x = 0; x < width; x++) {
                d[off_x] = src16[x];
                off_x = (off_x - mask_x) & mask_x;
            }
            off_y = (off_y - mask_y) & mask_y;
        }
    } else {
        uint32_t off_y = 0;
        for (unsigned int y = 0; y < height; y++) {
            uint32_t off_x = 0;
            const uint8_t *src_tmp = src_buf + y * row_pitch;
            uint8_t *dst_tmp = dst_buf + off_y * bytes_per_pixel;
            for (unsigned int x = 0; x < width; x++) {
                memcpy(dst_tmp + off_x * bytes_per_pixel, src_tmp + x * bytes_per_pixel, bytes_per_pixel);
                off_x = (off_x - mask_x) & mask_x;
            }
            off_y = (off_y - mask_y) & mask_y;
        }
    }
}

int swizzle_font_alpha(const uint8_t *alpha, unsigned int width, unsigned int height,
                       uint8_t *dst, unsigned int dst_width, unsigned int dst_height,
                       unsigned int bytes_per_pixel)
{
    if (!alpha || !dst || !width || !height || width > dst_width || height > dst_height ||
        (dst_width & (dst_width - 1)) || (dst_height & (dst_height - 1)) ||
        (bytes_per_pixel != 2 && bytes_per_pixel != 4)) return 0;
    uint32_t mask_x, mask_y, mask_z;
    generate_swizzle_masks(dst_width, dst_height, 1, &mask_x, &mask_y, &mask_z);
    uint32_t off_y = 0;
    for (unsigned int y = 0; y < dst_height; ++y) {
        const uint8_t *row = alpha + (y < height ? y : height - 1) * width;
        uint32_t off_x = 0;
        for (unsigned int x = 0; x < dst_width; ++x) {
            uint32_t a = row[x < width ? x : width - 1];
            if (bytes_per_pixel == 2)
                ((uint16_t *)dst)[off_y + off_x] = (uint16_t)((a >> 4) << 12) | 0x0fff;
            else
                ((uint32_t *)dst)[off_y + off_x] = (a << 24) | 0x00ffffff;
            off_x = (off_x - mask_x) & mask_x;
        }
        off_y = (off_y - mask_y) & mask_y;
    }
    return 1;
}
