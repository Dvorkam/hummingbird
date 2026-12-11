#include "engine/forms/FormControls.h"

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/dom/Text.h"
#include "core/utils/StringUtils.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagNames.h"

namespace Hummingbird::Engine::Forms {

namespace {
namespace Tag = Hummingbird::Html::TagNames;
namespace Attr = Hummingbird::Html::AttributeNames;

constexpr std::string_view kDisabled = "disabled";
constexpr std::string_view kFieldset = "fieldset";
constexpr std::string_view kLegend = "legend";

const DOM::Element* as_element(const DOM::Node* node) {
    return node && node->is_element() ? static_cast<const DOM::Element*>(node) : nullptr;
}

bool is_tag(const DOM::Element& element, std::string_view tag) {
    return element.get_tag_name() == tag;
}

bool is_submittable(const DOM::Element& element) {
    return is_tag(element, Tag::Button) || is_tag(element, Tag::Input) || is_tag(element, Tag::Select) ||
           is_tag(element, Tag::Textarea);
}

const DOM::Element* first_form_with_id(const DOM::Node* node, std::string_view id) {
    if (!node) {
        return nullptr;
    }
    if (const auto* element = as_element(node); element && is_tag(*element, Tag::Form)) {
        if (const auto* value = element->find_attribute(Attr::Id); value && *value == id) {
            return element;
        }
    }
    for (const auto& child : node->get_children()) {
        if (const auto* match = first_form_with_id(child.get(), id)) {
            return match;
        }
    }
    return nullptr;
}

// The first <legend> CHILD of a fieldset: controls inside it stay enabled.
const DOM::Element* first_legend_child(const DOM::Element& fieldset) {
    for (const auto& child : fieldset.get_children()) {
        if (const auto* element = as_element(child.get()); element && is_tag(*element, kLegend)) {
            return element;
        }
    }
    return nullptr;
}

void collect_form_controls(const DOM::Node* node, const DOM::Node* document, const DOM::Element& form,
                           std::vector<const DOM::Element*>& out) {
    if (const auto* element = as_element(node)) {
        if (is_submittable(*element) && form_owner(document, *element) == &form) {
            out.push_back(element);
        }
    }
    for (const auto& child : node->get_children()) {
        collect_form_controls(child.get(), document, form, out);
    }
}

void append_text(const DOM::Node& node, std::string& out) {
    for (const auto& child : node.get_children()) {
        if (const auto* text = dynamic_cast<const DOM::Text*>(child.get())) {
            out += text->get_text();
        } else if (const auto* element = as_element(child.get()); element && !is_tag(*element, Tag::Script)) {
            append_text(*element, out);
        }
    }
}
}  // namespace

std::string input_type(const DOM::Element& input) {
    const auto* type = input.find_attribute(Attr::Type);
    if (!type || type->empty()) {
        return "text";
    }
    return Core::Utils::to_lower(*type);
}

bool is_checkbox(const DOM::Element& element) {
    return is_tag(element, Tag::Input) && input_type(element) == "checkbox";
}

bool is_radio(const DOM::Element& element) {
    return is_tag(element, Tag::Input) && input_type(element) == "radio";
}

bool is_checkable(const DOM::Element& element) {
    if (!is_tag(element, Tag::Input)) {
        return false;
    }
    const std::string type = input_type(element);
    return type == "checkbox" || type == "radio";
}

bool is_submit_button(const DOM::Element& element) {
    if (is_tag(element, Tag::Button)) {
        const auto* type = element.find_attribute(Attr::Type);
        if (!type) {
            return true;
        }
        return !Core::Utils::equals_ignore_case(*type, "reset") && !Core::Utils::equals_ignore_case(*type, "button");
    }
    return is_tag(element, Tag::Input) && input_type(element) == "submit";
}

bool is_button(const DOM::Element& element) {
    if (is_tag(element, Tag::Button)) {
        return true;
    }
    if (!is_tag(element, Tag::Input)) {
        return false;
    }
    const std::string type = input_type(element);
    return type == "submit" || type == "reset" || type == "button" || type == "image";
}

bool is_disabled(const DOM::Element& control) {
    if (control.has_attribute(kDisabled)) {
        return true;
    }
    const DOM::Node* inside = &control;
    for (const DOM::Node* ancestor = control.get_parent(); ancestor; ancestor = ancestor->get_parent()) {
        const auto* element = as_element(ancestor);
        if (element && is_tag(*element, kFieldset) && element->has_attribute(kDisabled) &&
            inside != first_legend_child(*element)) {
            return true;
        }
        inside = ancestor;
    }
    return false;
}

const DOM::Element* form_owner(const DOM::Node* document, const DOM::Element& control) {
    if (const auto* form_id = control.find_attribute(Attr::Form); form_id && !form_id->empty()) {
        return first_form_with_id(document, *form_id);
    }
    for (const DOM::Node* ancestor = control.get_parent(); ancestor; ancestor = ancestor->get_parent()) {
        if (const auto* element = as_element(ancestor); element && is_tag(*element, Tag::Form)) {
            return element;
        }
    }
    return nullptr;
}

std::vector<const DOM::Element*> form_controls(const DOM::Node* document, const DOM::Element& form) {
    std::vector<const DOM::Element*> controls;
    // Without a document root only the form's own subtree can be searched;
    // `form=` associations from outside it are then out of reach.
    collect_form_controls(document ? document : &form, document, form, controls);
    return controls;
}

std::vector<const DOM::Element*> select_options(const DOM::Element& select) {
    std::vector<const DOM::Element*> options;
    for (const auto& child : select.get_children()) {
        const auto* element = as_element(child.get());
        if (!element) {
            continue;
        }
        if (is_tag(*element, Tag::Option)) {
            options.push_back(element);
        } else if (is_tag(*element, Tag::OptGroup)) {
            for (const auto& grandchild : element->get_children()) {
                if (const auto* option = as_element(grandchild.get()); option && is_tag(*option, Tag::Option)) {
                    options.push_back(option);
                }
            }
        }
    }
    return options;
}

bool is_option_disabled(const DOM::Element& option) {
    if (option.has_attribute(kDisabled)) {
        return true;
    }
    const auto* parent = as_element(option.get_parent());
    return parent && is_tag(*parent, Tag::OptGroup) && parent->has_attribute(kDisabled);
}

std::vector<const DOM::Element*> selected_options(const DOM::Element& select) {
    const auto options = select_options(select);
    std::vector<const DOM::Element*> selected;
    for (const auto* option : options) {
        if (option->has_attribute("selected")) {
            selected.push_back(option);
        }
    }
    if (select.has_attribute("multiple")) {
        return selected;
    }
    if (selected.size() > 1) {
        return {selected.back()};
    }
    if (selected.empty()) {
        for (const auto* option : options) {
            if (!is_option_disabled(*option)) {
                return {option};
            }
        }
    }
    return selected;
}

std::string option_value(const DOM::Element& option) {
    if (const auto* value = option.find_attribute(Attr::Value)) {
        return *value;
    }
    std::string text;
    append_text(option, text);
    std::string collapsed;
    for (const auto word : Core::Utils::split_ascii_whitespace(text)) {
        if (!collapsed.empty()) {
            collapsed.push_back(' ');
        }
        collapsed.append(word);
    }
    return collapsed;
}

}  // namespace Hummingbird::Engine::Forms
