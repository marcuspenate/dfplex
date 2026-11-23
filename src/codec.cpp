#include "codec.h"

#include <zlib.h>

#include <cstring>

namespace dfplex::codec {

bool compress_append(const uint8_t *src, size_t n, std::string &out, int level) {
    uLongf cap = compressBound(uLong(n));
    size_t old = out.size();
    out.resize(old + cap);
    if (compress2(reinterpret_cast<Bytef *>(&out[old]), &cap, src, uLong(n), level) != Z_OK) {
        out.resize(old);
        return false;
    }
    out.resize(old + cap);
    return true;
}

bool decompress(const uint8_t *src, size_t n, size_t raw_size, std::vector<uint8_t> &out) {
    out.resize(raw_size);
    uLongf len = uLongf(raw_size);
    return uncompress(out.data(), &len, src, uLong(n)) == Z_OK && len == raw_size;
}

void xor_bytes(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t x, y;
        std::memcpy(&x, a + i, 8);
        std::memcpy(&y, b + i, 8);
        x ^= y;
        std::memcpy(out + i, &x, 8);
    }
    for (; i < n; ++i)
        out[i] = a[i] ^ b[i];
}

} // namespace dfplex::codec
