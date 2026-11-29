#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <vector>

// CFastBufferCat moves elements across category boundaries by replacing the
// first/last member. Filtering a flat insertion-order list is not equivalent.
template <class T, std::size_t CategoryCount>
class NativeCategoryBuffer {
public:
    struct Membership {
        std::size_t category;
        std::size_t index;
    };

    void Clear() {
        for (auto &category : categories_) category.clear();
    }

    Membership Add(T &value, std::size_t category) {
        auto &last = categories_.back();
        Membership membership{CategoryCount - 1u, last.size()};
        last.push_back(&value);
        return ChangeCategory(membership, category);
    }

    Membership ChangeCategory(Membership membership, std::size_t category) {
        while (membership.category < category) {
            T *value = RemoveByLastAt(categories_[membership.category], membership.index);
            auto &destination = categories_[++membership.category];
            destination.insert(destination.begin(), value);
            membership.index = 0u;
        }
        while (membership.category > category) {
            auto &source = categories_[membership.category];
            T *value = source[membership.index];
            if (membership.index != 0u) std::swap(source[0], source[membership.index]);
            source.erase(source.begin());
            auto &destination = categories_[--membership.category];
            membership.index = destination.size();
            destination.push_back(value);
        }
        return membership;
    }

    std::optional<Membership> Find(const T &value) const {
        for (std::size_t category = 0; category < CategoryCount; ++category) {
            const auto &values = categories_[category];
            const auto found = std::find(values.begin(), values.end(), &value);
            if (found != values.end()) return Membership{
                    category, static_cast<std::size_t>(found - values.begin())};
        }
        return std::nullopt;
    }

    bool Remove(T &value) {
        auto membership = Find(value);
        if (!membership) return false;
        *membership = ChangeCategory(*membership, CategoryCount - 1u);
        RemoveByLastAt(categories_.back(), membership->index);
        return true;
    }

    T *FirstOrNull() const {
        for (const auto &category : categories_)
            if (!category.empty()) return category.back();
        return nullptr;
    }

    template <class Visitor> void ForEach(Visitor visitor) const {
        for (const auto &category : categories_)
            for (T *value : category) visitor(*value);
    }

private:
    using Category = std::vector<T *>;

    static T *RemoveByLastAt(Category &category, std::size_t index) {
        T *value = category[index];
        if (index + 1u != category.size()) category[index] = category.back();
        category.pop_back();
        return value;
    }

    std::array<Category, CategoryCount> categories_;
};
