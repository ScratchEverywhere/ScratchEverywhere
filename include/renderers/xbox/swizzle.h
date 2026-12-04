/*
 * QEMU texture swizzling routines
 *
 * Copyright (c) 2015 Jannik Vogel
 * Copyright (c) 2013 espes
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

#ifndef HW_XBOX_NV2A_PGRAPH_SWIZZLE_H
#define HW_XBOX_NV2A_PGRAPH_SWIZZLE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void swizzle_box(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    unsigned int depth,
    uint8_t *dst_buf,
    unsigned int row_pitch,
    unsigned int slice_pitch,
    unsigned int bytes_per_pixel);

void swizzle_subrect(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    unsigned int dst_width,
    unsigned int dst_height,
    uint8_t *dst_buf,
    unsigned int row_pitch,
    unsigned int bytes_per_pixel);

/* Convert an 8-bit font atlas directly into fresh swizzled texture storage.
 * bytes_per_pixel is 2 (A4R4G4B4) or 4 (A8B8G8R8); no staging allocation. */
int swizzle_font_alpha(const uint8_t *alpha, unsigned int width, unsigned int height,
                       uint8_t *dst, unsigned int dst_width, unsigned int dst_height,
                       unsigned int bytes_per_pixel);

void generate_swizzle_masks(
    unsigned int width,
    unsigned int height,
    unsigned int depth,
    uint32_t *mask_x,
    uint32_t *mask_y,
    uint32_t *mask_z);

void unswizzle_box(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    unsigned int depth,
    uint8_t *dst_buf,
    unsigned int row_pitch,
    unsigned int slice_pitch,
    unsigned int bytes_per_pixel);

static inline void unswizzle_rect(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    uint8_t *dst_buf,
    unsigned int pitch,
    unsigned int bytes_per_pixel)
{
    unswizzle_box(src_buf, width, height, 1, dst_buf, pitch, 0, bytes_per_pixel);
}

static inline void swizzle_rect(
    const uint8_t *src_buf,
    unsigned int width,
    unsigned int height,
    uint8_t *dst_buf,
    unsigned int pitch,
    unsigned int bytes_per_pixel)
{
    swizzle_box(src_buf, width, height, 1, dst_buf, pitch, 0, bytes_per_pixel);
}

#ifdef __cplusplus
}
#endif

#endif
