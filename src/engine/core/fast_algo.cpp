#include "engine/core/fast_algo.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <type_traits>

#include <openssl/evp.h>

#include "engine/core/classic_buffer.h"

namespace {

bool IsPrime(unsigned long value) {
    if (value < 2u) {
        return false;
    }
    if ((value & 1u) == 0u) {
        return value == 2u;
    }
    for (unsigned long divisor = 3u;
         divisor <= value / divisor;
         divisor += 2u) {
        if (value % divisor == 0u) {
            return false;
        }
    }
    return true;
}

template <typename Character>
unsigned long HashText(const Character *text, unsigned long *lengthOut) {
    std::uint32_t hash = 0u;
    unsigned long length = 0u;
    if (text != nullptr) {
        while (text[length] != Character{}) {
            using SignedCharacter = std::make_signed_t<Character>;
            hash = (hash << 4u) + static_cast<std::uint32_t>(
                    static_cast<SignedCharacter>(text[length]));
            const std::uint32_t high = hash & 0xf0000000u;
            if (high != 0u) {
                hash = (hash & 0x0fffffffu) ^ (high >> 24u);
            }
            ++length;
        }
    }
    if (lengthOut != nullptr) {
        *lengthOut = length;
    }
    return hash;
}

using DigestContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

bool FinishDigest(EVP_MD_CTX *context, SNat128 &digest) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> bytes{};
    unsigned int size = 0u;
    if (EVP_DigestFinal_ex(context, bytes.data(), &size) != 1 || size != 16u) {
        return false;
    }
    for (std::size_t i = 0u; i < digest.words.size(); ++i) {
        digest.words[i] = u32(bytes[4u * i]) |
                (u32(bytes[4u * i + 1u]) << 8u) |
                (u32(bytes[4u * i + 2u]) << 16u) |
                (u32(bytes[4u * i + 3u]) << 24u);
    }
    return true;
}

}  // namespace

bool CFastAlgo::ComputeMD5_Digest(
        CClassicBuffer &buffer, SNat128 &digest, u32 endOffset) {
    const u32 end = std::min(endOffset, u32(buffer.GetActualSize()));
    u32 offset = u32(buffer.GetCurOffset());
    DigestContext context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_md5(), nullptr) != 1) {
        return false;
    }
    std::array<unsigned char, 4096u> bytes;
    // Native uses an absolute endpoint and unsigned subtraction, even when
    // the current offset is beyond that endpoint. Failed reads preserve output.
    for (u32 count = std::min(end - offset, 4096u); count != 0u;
         count = std::min(end - offset, 4096u)) {
        if (!buffer.ReadAll(bytes.data(), count) ||
            EVP_DigestUpdate(context.get(), bytes.data(), count) != 1) {
            return false;
        }
        offset += count;
    }
    return FinishDigest(context.get(), digest);
}

bool CFastAlgo::ComputeMD5_Digest(
        const void *bytes, u32 byteCount, SNat128 &digest) {
    DigestContext context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return context &&
            EVP_DigestInit_ex(context.get(), EVP_md5(), nullptr) == 1 &&
            EVP_DigestUpdate(context.get(), bytes, byteCount) == 1 &&
            FinishDigest(context.get(), digest);
}

unsigned long CFastAlgo::ComputeHashSize(unsigned long value) {
    unsigned long candidate = value <= 8u
            ? 11u
            : ((value * 4u / 3u) | 1u);
    while (!IsPrime(candidate)) {
        candidate += 2u;
    }
    return candidate;
}

unsigned long CFastAlgo::ComputeHashVal(
        const char *text,
        unsigned long *lengthOut) {
    return HashText(text, lengthOut);
}

unsigned long CFastAlgo::ComputeHashVal(
        const wchar_t *text,
        unsigned long *lengthOut) {
    return HashText(text, lengthOut);
}
