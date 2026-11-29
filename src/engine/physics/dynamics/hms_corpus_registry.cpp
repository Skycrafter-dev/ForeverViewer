#include "engine/physics/dynamics/hms_corpus_registry.h"

void CHmsCorpusCategoryStore::Clear(void) {
    categories_.Clear();
}

CHmsCorpusCategoryStore::Membership CHmsCorpusCategoryStore::ChangeCategory(
        Membership membership, EHmsCorpusCat newCategory) {
    const auto result = categories_.ChangeCategory(
            {static_cast<std::size_t>(membership.category), membership.index},
            static_cast<std::size_t>(newCategory));
    return {static_cast<EHmsCorpusCat>(result.category),
            static_cast<unsigned long>(result.index)};
}

CHmsCorpusCategoryStore::Membership CHmsCorpusCategoryStore::Add(
        CHmsCorpus &corpus, EHmsCorpusCat category) {
    const auto result = categories_.Add(corpus, static_cast<std::size_t>(category));
    return {static_cast<EHmsCorpusCat>(result.category),
            static_cast<unsigned long>(result.index)};
}

std::optional<CHmsCorpusCategoryStore::Membership>
CHmsCorpusCategoryStore::Find(const CHmsCorpus &corpus) const {
    const auto result = categories_.Find(corpus);
    if (!result) return std::nullopt;
    return Membership{static_cast<EHmsCorpusCat>(result->category),
            static_cast<unsigned long>(result->index)};
}

bool CHmsCorpusCategoryStore::Remove(CHmsCorpus &corpus) {
    return categories_.Remove(corpus);
}

CHmsCorpus *CHmsCorpusCategoryStore::FirstOrNull(void) const {
    return categories_.FirstOrNull();
}
