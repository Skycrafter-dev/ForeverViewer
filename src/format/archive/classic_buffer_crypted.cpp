#include "format/archive/classic_buffer_crypted.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <system_error>
#include <thread>

#include "format/archive/classic_archive_wire.h"
namespace {

using BlowfishBlock = std::array<unsigned char, 8>;
namespace ArchiveWire = TmnfFormat::ClassicArchiveWire;

BlowfishBlock ReverseBlowfishWords(const BlowfishBlock &source) {
    return {{source[3], source[2], source[1], source[0],
             source[7], source[6], source[5], source[4]}};
}

std::array<unsigned char, 16> KeyBytes(const SNat128 &key) {
    std::array<unsigned char, 16> bytes{};
    for (unsigned long wordIndex = 0ul; wordIndex < key.words.size();
         ++wordIndex) {
        const std::uint32_t word = key.words[wordIndex];
        const unsigned long byteIndex = wordIndex * 4ul;
        const ArchiveWire::NaturalBytes encoded =
                ArchiveWire::EncodeNatural(word);
        std::copy(encoded.begin(), encoded.end(), bytes.begin() + byteIndex);
    }
    return bytes;
}

std::uint32_t LoadLittleEndian(const unsigned char *bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8u) |
           (static_cast<std::uint32_t>(bytes[2]) << 16u) |
           (static_cast<std::uint32_t>(bytes[3]) << 24u);
}

void StoreLittleEndian(std::uint32_t value, unsigned char *bytes) {
    bytes[0] = static_cast<unsigned char>(value);
    bytes[1] = static_cast<unsigned char>(value >> 8u);
    bytes[2] = static_cast<unsigned char>(value >> 16u);
    bytes[3] = static_cast<unsigned char>(value >> 24u);
}

// The archives keep Blowfish words little-endian: the same as reversing
// each word around BF_ecb_encrypt, which reads and writes them big-endian.
void DecipherBlocks(const unsigned char *cipher, unsigned char *plain,
                    unsigned long blockCount, const BF_KEY &key) {
    for (unsigned long block = 0ul; block < blockCount; ++block) {
        BF_LONG words[2] = {LoadLittleEndian(cipher + block * 8ul),
                            LoadLittleEndian(cipher + block * 8ul + 4ul)};
        BF_decrypt(words, &key);
        StoreLittleEndian(words[0], plain + block * 8ul);
        StoreLittleEndian(words[1], plain + block * 8ul + 4ul);
    }
}

// Each file read sets up its pack's key; the schedule costs 521 block
// encryptions, so the last one is kept per thread.
struct KeyScheduleCache {
    std::array<unsigned char, 16> key{};
    BF_KEY schedule{};
    bool valid = false;
};

thread_local KeyScheduleCache keyScheduleCache;

} // namespace

CClassicBufferCrypted::CClassicBufferCrypted(ECipher cipher, int storing)
        : cipher_(cipher), storing_(storing != 0) {
}

CClassicBufferCrypted::~CClassicBufferCrypted(void) = default;

std::unique_ptr<CClassicBufferCrypted>
CClassicBufferCrypted::CreateBlowfishReaderForMemory(
        const unsigned char *bytes,
        unsigned long byteCount,
        unsigned long ciphertextOffset,
        const SNat128 &key) {
    if (bytes == nullptr || ciphertextOffset < BlowfishBlockByteCount ||
        ciphertextOffset > byteCount) {
        return nullptr;
    }

    auto reader = std::make_unique<CClassicBufferCrypted>(
            ECipher_BlowfishCbc, 0);
    reader->memory_ = bytes;
    reader->memorySize_ = byteCount;
    reader->ciphertextOffset_ = ciphertextOffset;
    reader->SetKey(key);
    std::copy_n(bytes + ciphertextOffset - BlowfishBlockByteCount,
                BlowfishBlockByteCount, reader->initialIv_.begin());
    reader->actualSize_ = byteCount - ciphertextOffset;
    reader->ResetReadState();
    return reader->error_ ? nullptr : std::move(reader);
}

void CClassicBufferCrypted::SetKey(const SNat128 &key) {
    keyValue_ = key;
    const std::array<unsigned char, 16> keyBytes = KeyBytes(keyValue_);
    KeyScheduleCache &cache = keyScheduleCache;
    if (!cache.valid || cache.key != keyBytes) {
        BF_set_key(&cache.schedule, static_cast<int>(keyBytes.size()),
                   keyBytes.data());
        cache.key = keyBytes;
        cache.valid = true;
    }
    blowfishKey_ = cache.schedule;
}

void CClassicBufferCrypted::Blowfish_InitForReading(
        CClassicBuffer *source,
        const SNat128 &key,
        unsigned long ciphertextOffset) {
    source_ = source;
    keyValue_ = key;
    ciphertextOffset_ = ciphertextOffset;
    error_ = source_ == nullptr ||
            source_->IsSeekable() == 0 ||
            ciphertextOffset_ < BlowfishBlockByteCount ||
            ciphertextOffset_ > source_->GetActualSize();
    if (error_) {
        return;
    }

    SetKey(key);

    source_->SetCurOffset(ciphertextOffset_ - BlowfishBlockByteCount);
    if (source_->ReadAll(initialIv_.data(), BlowfishBlockByteCount) == 0) {
        error_ = true;
        return;
    }
    actualSize_ = source_->GetActualSize() - ciphertextOffset_;
    ResetReadState();
}

void CClassicBufferCrypted::ResetReadState(void) {
    if (memory_ != nullptr) {
        memoryOffset_ = ciphertextOffset_;
        // Small reads (pack headers, file prefixes) decipher little; long
        // ones double their batches.
        nextDecipherBytes_ = 512ul;
    } else if (source_ != nullptr) {
        source_->SetCurOffset(ciphertextOffset_);
    } else {
        error_ = true;
        return;
    }
    currentIv_ = initialIv_;
    plainBlock_.fill(0u);
    plainBlockOffset_ = BlowfishBlockByteCount;
    pageOffset_ = FeedbackPageByteCount;
    logicalOffset_ = 0ul;
    feedbackLow_ = 0ul;
    feedbackHigh_ = 0ul;
    error_ = false;
}

bool CClassicBufferCrypted::ApplyPageFeedbackIfNeeded(void) {
    if (pageOffset_ < FeedbackPageByteCount) {
        return true;
    }
    const ArchiveWire::NaturalBytes low = ArchiveWire::EncodeNatural(
            static_cast<std::uint32_t>(feedbackLow_));
    const ArchiveWire::NaturalBytes high = ArchiveWire::EncodeNatural(
            static_cast<std::uint32_t>(feedbackHigh_));
    for (unsigned long index = 0ul; index < low.size(); ++index) {
        currentIv_[index] ^= low[index];
        currentIv_[index + low.size()] ^= high[index];
    }
    feedbackLow_ = 0ul;
    feedbackHigh_ = 0ul;
    pageOffset_ = 0ul;
    return true;
}

void CClassicBufferCrypted::DecryptReversedBlock(
        const std::array<unsigned char, BlowfishBlockByteCount> &cipher,
        std::array<unsigned char, BlowfishBlockByteCount> &plain) const {
    const BlowfishBlock reversedInput = ReverseBlowfishWords(cipher);
    BlowfishBlock reversedPlain{};
    BF_ecb_encrypt(reversedInput.data(),
                   reversedPlain.data(),
                   &blowfishKey_,
                   BF_DECRYPT);
    plain = ReverseBlowfishWords(reversedPlain);
}

bool CClassicBufferCrypted::DecipherAhead(void) {
    constexpr unsigned long MaximumBatchBytes = 1ul << 20u;
    constexpr unsigned long ParallelBatchBytes = 256ul << 10u;
    const unsigned long available =
            (memorySize_ - memoryOffset_) & ~(BlowfishBlockByteCount - 1ul);
    const unsigned long batchBytes = std::min(nextDecipherBytes_, available);
    if (batchBytes == 0ul) return false;
    nextDecipherBytes_ = std::min(nextDecipherBytes_ * 2ul, MaximumBatchBytes);
    deciphered_.resize(batchBytes);
    decipheredStart_ = memoryOffset_;
    const unsigned long blockCount = batchBytes / BlowfishBlockByteCount;
    const unsigned char *cipher = memory_ + memoryOffset_;
    const std::size_t threadCount = batchBytes < ParallelBatchBytes
            ? 1u
            : std::min<std::size_t>(
                      std::max(1u, std::thread::hardware_concurrency()), 8u);
    const unsigned long blocksPerThread =
            (blockCount + threadCount - 1u) / threadCount;
    const auto decipher = [&](std::size_t part) {
        const unsigned long first = part * blocksPerThread;
        if (first >= blockCount) return;
        DecipherBlocks(cipher + first * BlowfishBlockByteCount,
                       deciphered_.data() + first * BlowfishBlockByteCount,
                       std::min(blocksPerThread, blockCount - first),
                       blowfishKey_);
    };
    std::vector<std::thread> helpers;
    for (std::size_t part = 1u; part < threadCount; ++part) {
        try {
            helpers.emplace_back(decipher, part);
        } catch (const std::system_error &) {
            for (std::size_t rest = part; rest < threadCount; ++rest) {
                decipher(rest);
            }
            break;
        }
    }
    decipher(0u);
    for (std::thread &helper : helpers) helper.join();
    return true;
}

bool CClassicBufferCrypted::ReadNextBlock(void) {
    if (!ApplyPageFeedbackIfNeeded() ||
        (source_ == nullptr && memory_ == nullptr)) {
        error_ = true;
        return false;
    }

    BlowfishBlock cipher{};
    if (memory_ != nullptr) {
        if (memorySize_ - memoryOffset_ < BlowfishBlockByteCount) {
            error_ = true;
            return false;
        }
        if ((memoryOffset_ < decipheredStart_ ||
             memoryOffset_ - decipheredStart_ >= deciphered_.size()) &&
            !DecipherAhead()) {
            error_ = true;
            return false;
        }
        std::copy_n(memory_ + memoryOffset_, BlowfishBlockByteCount,
                    cipher.begin());
        std::copy_n(deciphered_.data() + (memoryOffset_ - decipheredStart_),
                    BlowfishBlockByteCount, plainBlock_.begin());
        memoryOffset_ += BlowfishBlockByteCount;
    } else {
        if (source_->ReadAll(cipher.data(), BlowfishBlockByteCount) == 0) {
            error_ = true;
            return false;
        }
        DecryptReversedBlock(cipher, plainBlock_);
    }
    for (unsigned long index = 0ul; index < BlowfishBlockByteCount;
         ++index) {
        plainBlock_[index] ^= currentIv_[index];
    }
    currentIv_ = cipher;
    plainBlockOffset_ = 0ul;
    return true;
}

unsigned long CClassicBufferCrypted::BlowfishCBC_Read(
        void *destination,
        unsigned long byteCount) {
    if (byteCount == 0ul) {
        return 0ul;
    }
    if (destination == nullptr || cipher_ != ECipher_BlowfishCbc ||
        storing_ || byteCount > actualSize_ - std::min(actualSize_, logicalOffset_)) {
        error_ = true;
        return ClassicBufferReadError;
    }

    auto *output = static_cast<unsigned char *>(destination);
    unsigned long written = 0ul;
    while (written < byteCount) {
        if (plainBlockOffset_ == BlowfishBlockByteCount &&
            !ReadNextBlock()) {
            return ClassicBufferReadError;
        }
        const unsigned long available =
                BlowfishBlockByteCount - plainBlockOffset_;
        const unsigned long count = std::min(
                byteCount - written, available);
        std::copy_n(plainBlock_.begin() + plainBlockOffset_,
                    count,
                    output + written);
        plainBlockOffset_ += count;
        pageOffset_ += count;
        logicalOffset_ += count;
        written += count;
    }
    return written;
}

unsigned long CClassicBufferCrypted::BlowfishCBC_Write(
        const void *source,
        unsigned long byteCount) {
    (void)source;
    (void)byteCount;
    error_ = true;
    return 0ul;
}

unsigned long CClassicBufferCrypted::Read(
        void *destination,
        unsigned long byteCount) {
    return BlowfishCBC_Read(destination, byteCount);
}

unsigned long CClassicBufferCrypted::Write(
        const void *source,
        unsigned long byteCount) {
    return BlowfishCBC_Write(source, byteCount);
}

int CClassicBufferCrypted::Close(void) {
    if (source_ != nullptr) {
        source_->Close();
    }
    source_ = nullptr;
    memory_ = nullptr;
    memorySize_ = 0ul;
    deciphered_.clear();
    return 1;
}

void CClassicBufferCrypted::SetCurOffset(unsigned long offset) {
    if (offset == 0ul) {
        ResetReadState();
        return;
    }
    error_ = true;
}

unsigned long CClassicBufferCrypted::GetCurOffset(void) const {
    return logicalOffset_;
}

unsigned long CClassicBufferCrypted::GetActualSize(void) const {
    return actualSize_;
}

int CClassicBufferCrypted::IsStoringSecured(void) const {
    return storing_ ? 1 : 0;
}

int CClassicBufferCrypted::IsSeekable(void) const {
    return 0;
}

const CFastStringInt *CClassicBufferCrypted::GetFileName(void) {
    return source_ != nullptr ? source_->GetFileName() : nullptr;
}

void CClassicBufferCrypted::MixPageFeedback(
        const unsigned char *payload,
        unsigned long byteCount) {
    if (payload == nullptr) {
        return;
    }
    for (unsigned long index = 0ul; index < byteCount; ++index) {
        const std::uint32_t low = static_cast<std::uint32_t>(feedbackLow_);
        const std::uint32_t high = static_cast<std::uint32_t>(feedbackHigh_);
        const std::uint32_t mixed =
                static_cast<std::uint32_t>(payload[index]) | 0xaau;
        feedbackLow_ = mixed ^ (low << 13u) ^ (high >> 19u);
        feedbackHigh_ = (low >> 19u) | (high << 13u);
    }
}

void CClassicBufferCrypted::MixPageFeedbackWord(unsigned long value) {
    const ArchiveWire::NaturalBytes bytes = ArchiveWire::EncodeNatural(
            static_cast<std::uint32_t>(value));
    MixPageFeedback(bytes.data(), bytes.size());
}

int CClassicBufferCrypted::Error(void) const {
    return error_ ? 1 : 0;
}
