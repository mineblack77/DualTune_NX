#include "miniz.h"
#include <string.h>

size_t vgz_get_uncompressed_size(const uint8_t* in_buf, size_t in_size) {
    if (!in_buf || in_size < 10) return 0;

    // Check GZIP magic: 0x1F, 0x8B
    if (in_buf[0] == 0x1F && in_buf[1] == 0x8B) {
        if (in_size < 18) return in_size * 4;
        // Last 4 bytes of gzip is ISIZE (little-endian uint32_t)
        uint32_t isize = (uint32_t)in_buf[in_size - 4] |
                         ((uint32_t)in_buf[in_size - 3] << 8) |
                         ((uint32_t)in_buf[in_size - 2] << 16) |
                         ((uint32_t)in_buf[in_size - 1] << 24);
        if (isize == 0 || isize < in_size) {
            return in_size * 4;
        }
        return (size_t)isize;
    }

    // Check PKZIP magic: 'P', 'K', 0x03, 0x04
    if (in_size >= 30 && in_buf[0] == 0x50 && in_buf[1] == 0x4B && in_buf[2] == 0x03 && in_buf[3] == 0x04) {
        uint32_t uncomp_sz = (uint32_t)in_buf[22] |
                             ((uint32_t)in_buf[23] << 8) |
                             ((uint32_t)in_buf[24] << 16) |
                             ((uint32_t)in_buf[25] << 24);
        if (uncomp_sz == 0xFFFFFFFF || uncomp_sz == 0) {
            return 32 * 1024 * 1024; // Up to 32MB PSRAM
        }
        return (size_t)uncomp_sz;
    }

    // Uncompressed VGM
    return in_size;
}

size_t vgz_decompress(const uint8_t* in_buf, size_t in_size, uint8_t* out_buf, size_t max_out_size) {
    if (!in_buf || !out_buf || in_size < 10) return 0;

    // 1. GZIP decompression
    if (in_buf[0] == 0x1F && in_buf[1] == 0x8B) {
        uint8_t flg = in_buf[3];
        size_t offset = 10;
        if (flg & 4) { // FEXTRA
            if (offset + 2 > in_size) return 0;
            uint16_t xlen = in_buf[offset] | (in_buf[offset + 1] << 8);
            offset += 2 + xlen;
        }
        if (flg & 8) { // FNAME
            while (offset < in_size && in_buf[offset] != 0) offset++;
            offset++;
        }
        if (flg & 16) { // FCOMMENT
            while (offset < in_size && in_buf[offset] != 0) offset++;
            offset++;
        }
        if (flg & 2) { // FHCRC
            offset += 2;
        }

        if (offset >= in_size - 8) return 0;
        size_t in_len = in_size - offset - 8;

        size_t decomp_len = tinfl_decompress_mem_to_mem(
            out_buf,
            max_out_size,
            in_buf + offset,
            in_len,
            TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF
        );

        if (decomp_len != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
            return decomp_len;
        }
        return 0;
    }

    // 2. PKZIP decompression
    if (in_size >= 30 && in_buf[0] == 0x50 && in_buf[1] == 0x4B && in_buf[2] == 0x03 && in_buf[3] == 0x04) {
        uint16_t method = in_buf[8] | (in_buf[9] << 8);
        uint32_t comp_sz = (uint32_t)in_buf[18] | ((uint32_t)in_buf[19] << 8) |
                           ((uint32_t)in_buf[20] << 16) | ((uint32_t)in_buf[21] << 24);
        uint32_t uncomp_sz = (uint32_t)in_buf[22] | ((uint32_t)in_buf[23] << 8) |
                             ((uint32_t)in_buf[24] << 16) | ((uint32_t)in_buf[25] << 24);
        uint16_t fn_len = in_buf[26] | (in_buf[27] << 8);
        uint16_t extra_len = in_buf[28] | (in_buf[29] << 8);
        size_t offset = 30 + fn_len + extra_len;

        if (offset >= in_size) return 0;
        if (comp_sz == 0 || offset + comp_sz > in_size) comp_sz = in_size - offset;

        if (method == 0) {
            // Stored uncompressed
            size_t cpy = (uncomp_sz < max_out_size) ? uncomp_sz : max_out_size;
            memcpy(out_buf, in_buf + offset, cpy);
            return cpy;
        } else if (method == 8) {
            // Deflate
            size_t decomp_len = tinfl_decompress_mem_to_mem(
                out_buf,
                max_out_size,
                in_buf + offset,
                comp_sz,
                TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF
            );
            if (decomp_len != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
                return decomp_len;
            }
            return 0;
        }
    }

    // 3. Not compressed: plain copy
    size_t cpy = (in_size < max_out_size) ? in_size : max_out_size;
    memcpy(out_buf, in_buf, cpy);
    return cpy;
}
