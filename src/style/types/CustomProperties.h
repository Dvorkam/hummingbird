#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace Hummingbird::Css {

// An element's custom properties (`--brand: #c00`), including everything it
// inherited.
//
// Custom properties inherit, and almost no element declares any of its own, so
// the overwhelmingly common case is "exactly what my parent had". Holding that
// as a per-element map means every element copies every property its ancestors
// declared: on lemonde.fr, whose design system declares ~358 variables on
// `:root`, that was **5,237,898 string-pair copies across 14632 nodes in a
// single restyle**, and the restyle cost 920ms of which selector matching was
// only 137ms (T-PERF-STYLE-APPLY-COST-1).
//
// So the table is shared and immutable, and an element that declares nothing
// takes a pointer to its parent's. Copying is confined to the elements that
// actually add something, which is a handful per page.
//
// Why `shared_ptr` here, when a `const&` or a view is the better default for
// passing things around: this is genuine shared OWNERSHIP with no single owner
// to point at. A computed style outlives the element's parent's style whenever
// a subtree is restyled, so the table cannot belong to the parent and be
// borrowed by the child. That is the case `shared_ptr` is for, and it is worth
// distinguishing from reaching for one out of habit — the refcount is not free,
// it is just far cheaper than 358 string pairs.
class CustomProperties {
public:
    // Transparent hashing so a lookup can take a `string_view` without
    // allocating a `std::string` to do it. `resolve_custom_property` runs once
    // per `var()` in the sheet.
    struct Hash {
        using is_transparent = void;
        size_t operator()(std::string_view name) const { return std::hash<std::string_view>{}(name); }
    };
    using Table = std::unordered_map<std::string, std::string, Hash, std::equal_to<>>;

    CustomProperties() = default;
    CustomProperties(CustomProperties&&) = default;
    CustomProperties& operator=(CustomProperties&&) = default;

    // Copying hands out a READ-ONLY view and takes the writer's licence away
    // from BOTH sides, so the next write on either allocates a fresh table.
    //
    // Without this the implicit copy would carry `m_own` across and the two
    // objects would share one mutable table: writing to the copy would silently
    // rewrite the original's custom properties. That is the classic way a
    // copy-on-write type is got wrong — the sharing is implemented and the
    // "copy" half is left to the compiler, which does not know the invariant.
    //
    // `m_own` is `mutable` for exactly this: taking a copy is the moment the
    // source stops being the sole owner, and it has to record that even though
    // the copy sees it as `const`.
    CustomProperties(const CustomProperties& other) : m_table(other.m_table) { other.m_own.reset(); }
    CustomProperties& operator=(const CustomProperties& other) {
        if (this != &other) {
            m_table = other.m_table;
            other.m_own.reset();
            m_own.reset();
        }
        return *this;
    }

    // The value, or nullptr when unset. A pointer rather than an optional copy:
    // the caller wants to read the string, not own one.
    const std::string* find(std::string_view name) const {
        if (!m_table) return nullptr;
        const auto it = m_table->find(name);
        return it == m_table->end() ? nullptr : &it->second;
    }

    bool empty() const { return !m_table || m_table->empty(); }
    size_t size() const { return m_table ? m_table->size() : 0; }

    // Declares one on THIS element, materialising an own table on first write.
    // Only called while building a style, and only for properties the element
    // actually declared.
    void set(std::string name, std::string value) {
        materialise();
        (*m_own)[std::move(name)] = std::move(value);
    }

    // Folds the parent's table underneath what this element declared, so the
    // element's own values win — which is the cascade, not a merge preference.
    //
    // Returns how many entries had to be COPIED, which is zero in the common
    // case and is the number `T-PERF-STYLE-APPLY-COST-1` is watching. A count
    // of "entries inherited" would stay at 5.2 million and show no improvement
    // at all, because inheriting is exactly what stopped costing anything.
    size_t inherit_from(const CustomProperties& parent) {
        if (parent.empty()) return 0;
        if (empty()) {
            // The whole point: one pointer, no copies, no allocation.
            m_table = parent.m_table;
            m_own.reset();
            return 0;
        }
        // A NEW table, not the parent's overlaid in place. Sharing then
        // writing through would publish this element's declarations to every
        // other element still holding the parent's table - pinned by
        // DeclaringACustomPropertyDoesNotLeakToASibling, which fails on exactly
        // that mistake.
        Table merged = *parent.m_table;
        for (const auto& [name, value] : *m_table) {
            merged[name] = value;
        }
        const size_t copied = parent.m_table->size();
        m_own = std::make_shared<Table>(std::move(merged));
        m_table = m_own;
        return copied;
    }

private:
    void materialise() {
        if (!m_own) {
            m_own = m_table ? std::make_shared<Table>(*m_table) : std::make_shared<Table>();
            m_table = m_own;
        }
    }

    // `m_table` is what everybody reads and may be shared with any number of
    // other elements. `m_own` is non-null only while this object is the SOLE
    // owner of the table and may therefore keep writing to it in place —
    // without it, a second `set` would silently mutate a table the parent is
    // still using, and a copy would mutate the object it was copied from.
    std::shared_ptr<const Table> m_table;
    mutable std::shared_ptr<Table> m_own;
};

}  // namespace Hummingbird::Css
