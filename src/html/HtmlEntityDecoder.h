#pragma once

#include <string>
#include <string_view>

namespace Hummingbird::Html::Utils {

// Where the text being decoded came from. It changes the answer, so it is not a
// detail the caller may skip.
//
// 106 of HTML's named references have no trailing semicolon (`&amp`, `&copy`,
// `&nbsp`), which makes `?page=1&copy=2` ambiguous: is that `&copy` followed by
// `=2`, or a query parameter called `copy`? HTML resolves it by CONTEXT — in an
// attribute value a semicolon-less match followed by `=` or an alphanumeric is
// left alone, so legacy URLs keep working, while the same text in a document
// decodes. Getting this wrong silently rewrites links.
enum class EntityContext {
    Text,
    AttributeValue,
};

std::string decode_named_entities(std::string_view text, EntityContext context = EntityContext::Text);

}  // namespace Hummingbird::Html::Utils
