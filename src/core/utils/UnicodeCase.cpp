#include "core/utils/UnicodeCase.h"

#include <algorithm>

#include "core/utils/UnicodeCaseData.h"
#include "core/utils/Utf8Utils.h"

namespace Hummingbird::Core::Utils {

namespace {

namespace Data = Core::UnicodeCaseData;

template <typename Row, std::size_t N>
const Row* find_row(const Row (&rows)[N], char32_t code_point) {
    const Row* end = rows + N;
    const Row* it =
        std::lower_bound(rows, end, code_point, [](const Row& row, char32_t key) { return row.code_point < key; });
    return (it != end && it->code_point == code_point) ? it : nullptr;
}

CaseMapped from_sequence(const char32_t (&sequence)[3]) {
    CaseMapped mapped;
    for (char32_t cp : sequence) {
        if (cp == 0) break;
        mapped.code_points[mapped.count++] = cp;
    }
    return mapped;
}

}  // namespace

CaseMapped map_case(char32_t code_point, CaseMapping mapping) {
    if (const Data::FullCase* full = find_row(Data::kFullCases, code_point)) {
        switch (mapping) {
            case CaseMapping::Upper:
                return from_sequence(full->upper);
            case CaseMapping::Lower:
                return from_sequence(full->lower);
            case CaseMapping::Title:
                return from_sequence(full->title);
        }
    }
    CaseMapped mapped;
    mapped.count = 1;
    mapped.code_points[0] = code_point;
    if (const Data::SimpleCase* simple = find_row(Data::kSimpleCases, code_point)) {
        switch (mapping) {
            case CaseMapping::Upper:
                mapped.code_points[0] = simple->upper;
                break;
            case CaseMapping::Lower:
                mapped.code_points[0] = simple->lower;
                break;
            case CaseMapping::Title:
                mapped.code_points[0] = simple->title;
                break;
        }
    }
    return mapped;
}

std::size_t append_case_mapped(std::string& out, std::string_view text, std::size_t pos, CaseMapping mapping) {
    const Utf8Decoded decoded = decode_utf8(text, pos);
    if (decoded.length == 0) return 0;
    const std::string_view original = text.substr(pos, decoded.length);
    if (!decoded.valid) {
        out.append(original);
        return decoded.length;
    }
    const CaseMapped mapped = map_case(decoded.code_point, mapping);
    if (mapped.count == 1 && mapped.code_points[0] == decoded.code_point) {
        out.append(original);
        return decoded.length;
    }
    for (std::size_t i = 0; i < mapped.count; ++i) {
        append_utf8(out, mapped.code_points[i]);
    }
    return decoded.length;
}

namespace {

std::string map_whole(std::string_view text, CaseMapping mapping) {
    std::string out;
    out.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        pos += append_case_mapped(out, text, pos, mapping);
    }
    return out;
}

}  // namespace

std::string to_upper_utf8(std::string_view text) {
    return map_whole(text, CaseMapping::Upper);
}

std::string to_lower_utf8(std::string_view text) {
    return map_whole(text, CaseMapping::Lower);
}

}  // namespace Hummingbird::Core::Utils
