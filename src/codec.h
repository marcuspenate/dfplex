#pragma once
// zlib + XOR delta helpers for frames and texture batches.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dfplex::codec {

// Appends zlib(src) to `out`.
bool compress_append(const uint8_t *src, size_t n, std::string &out, int level = 1);
// Inflates exactly `raw_size` bytes into `out`.
bool decompress(const uint8_t *src, size_t n, size_t raw_size, std::vector<uint8_t> &out);
// out[i] = a[i] ^ b[i]
void xor_bytes(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t n);

} // namespace dfplex::codec
