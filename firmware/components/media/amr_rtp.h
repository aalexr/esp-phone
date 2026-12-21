#pragma once
// AMR / AMR-WB RTP payload, bandwidth-efficient mode (RFC 4867), converted to and from the
// "storage" frames the codec library uses: 1 header byte (FT << 3 | Q << 2) + octet-aligned bits.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Frame size in bits for frame type ft, or -1.
int amr_frame_bits(bool wb, int ft);

// One storage frame -> RTP payload (CMR 15 = no request). Returns the payload length or -1.
int amr_pack_be(bool wb, const uint8_t *storage, size_t len, uint8_t *out, size_t n);

// Octet-aligned variants: CMR byte, ToC byte, frame bytes.
int amr_pack_oa(bool wb, const uint8_t *storage, size_t len, uint8_t *out, size_t n);
int amr_unpack_oa(bool wb, const uint8_t *payload, size_t len, uint8_t *out, size_t n);

// All frames of an RTP payload -> storage frames (out[i], AMR_STORAGE_MAX bytes each).
// len[i] = 0 marks NO_DATA / speech lost. Returns the frame count (0..max) or -1 on error.
#define AMR_STORAGE_MAX 64
int amr_split(bool wb, bool octet_align, const uint8_t *payload, size_t len, uint8_t out[][AMR_STORAGE_MAX],
              int *lens, int max);

// First frame of an RTP payload -> storage frame. Returns its length, 0 for NO_DATA, -1 on error.
int amr_unpack_be(bool wb, const uint8_t *payload, size_t len, uint8_t *out, size_t n);
