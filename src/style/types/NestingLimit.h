#pragma once

namespace Hummingbird::Css {

// How deep anything in a stylesheet may nest before the style code stops
// following it: functions inside functions (`minmax(minmax(...))`), a `var()`
// in a fallback, a custom property that refers to another, a selector inside
// `:not()`, a rule inside `@media`.
//
// Each of those is read by a function that calls itself once per level, so the
// level count is a number of stack frames chosen by the page. Uncapped, 4000
// levels (a stylesheet of about 100 KB) ended the process with a stack
// overflow in four separate places (T-CSS-RECURSION-DEPTH-1).
//
// ONE limit and ONE guard, for every such recursion in `src/style/**`, on
// purpose: the limit used to be a constant in the one site that had been
// caught (`:not()` nesting, 8) while the sites beside it had none.
//
// Why 32. Measured on the stylesheets of the sites this engine is tested
// against (seznam.cz, novinky.cz, duckduckgo.com; 100 to 400 KB each): the
// deepest parentheses are 3, the deepest braces 4, the longest custom property
// chain 2. 32 is eight times the deepest of those. It is also small against
// the stack: in a Release build each of the four recursions survived 1000
// levels and overflowed a 1 MiB stack at 4000, so a level costs under 1 KB
// there, and 32 levels stay far below the stack even with frames several
// times larger in a debug build and the DOM recursion (`kMaxDomDepth`)
// already underneath.
//
// Browsers follow deeper custom property chains than this, so a 33-level
// alias chain is a known difference from them, chosen over a crash.
inline constexpr int kMaxNestingDepth = 32;

// The most compound selectors one complex selector (`a > b + c ~ d`) may chain.
//
// Not nesting, but the same hazard one step later: the matcher follows a
// selector with one call per compound (`match_chain`), and with `+` or `~`
// between them neither that depth nor the work is bounded by the DOM's depth
// limit, only by how many siblings the page has. `p+p+...+p` 8000 long over
// 8000 paragraphs took more than a minute to style. A selector over the limit
// is invalid and its rule is dropped. The longest selector in the same
// measured stylesheets has 8 compounds.
inline constexpr int kMaxSelectorCompounds = 64;

// Counts one level of nesting for as long as it lives. The counter belongs to
// whoever owns the recursion (one per parser, one per substitution), so
// different kinds of nesting inside each other add up, which is what the stack
// sees.
//
//     NestingGuard nesting(m_nesting_depth);
//     if (nesting.too_deep()) { /* give up on this level, without recursing */ }
class NestingGuard {
public:
    explicit NestingGuard(int& depth) : m_depth(depth) { ++m_depth; }
    ~NestingGuard() { --m_depth; }
    NestingGuard(const NestingGuard&) = delete;
    NestingGuard& operator=(const NestingGuard&) = delete;

    bool too_deep() const { return m_depth > kMaxNestingDepth; }

private:
    int& m_depth;
};

}  // namespace Hummingbird::Css
