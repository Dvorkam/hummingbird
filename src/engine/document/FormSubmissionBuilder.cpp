#include "engine/document/FormSubmissionBuilder.h"

#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/utils/Log.h"
#include "core/utils/StringUtils.h"
#include "core/utils/Url.h"
#include "core/utils/UrlEncoding.h"
#include "engine/document/DocumentInputUtils.h"
#include "engine/forms/FormControls.h"
#include "html/HtmlAttributeNames.h"
#include "html/HtmlTagNames.h"

namespace Hummingbird::Engine {

namespace {

namespace Tag = Hummingbird::Html::TagNames;
namespace Attr = Hummingbird::Html::AttributeNames;

struct Entry {
    std::string name;
    std::string value;
};

// HTML "create an entry": every CR not followed by LF and every LF not
// preceded by CR becomes CRLF, in names and in values. A textarea therefore
// submits its line breaks as %0D%0A, as every browser does.
std::string normalize_newlines(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r') {
            out.append("\r\n");
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                ++i;
            }
        } else if (c == '\n') {
            out.append("\r\n");
        } else {
            out.push_back(c);
        }
    }
    return out;
}

void append_entry(std::vector<Entry>& entries, std::string_view name, std::string_view value) {
    entries.push_back({normalize_newlines(name), normalize_newlines(value)});
}

std::string_view attribute_or_empty(const DOM::Element& element, std::string_view name) {
    const auto* value = element.find_attribute(name);
    return value ? std::string_view(*value) : std::string_view{};
}

bool has_datalist_ancestor(const DOM::Element& element) {
    for (const DOM::Node* ancestor = element.get_parent(); ancestor; ancestor = ancestor->get_parent()) {
        if (ancestor->is_element() && static_cast<const DOM::Element*>(ancestor)->get_tag_name() == "datalist") {
            return true;
        }
    }
    return false;
}

// HTML "constructing the entry list", steps 5.1-5.11 for one control, for the
// control kinds this engine has. Not implemented: `dirname`, file selection
// (a file input submits an empty file name, which is what a browser sends for
// "no file chosen" in a urlencoded form), form-associated custom elements.
void append_control_entries(const DOM::Element& control, const DOM::Element* submitter, std::vector<Entry>& entries) {
    if (has_datalist_ancestor(control) || Forms::is_disabled(control)) {
        return;
    }
    // A button is submitted only when it is the one that submitted the form.
    if (Forms::is_button(control) && &control != submitter) {
        return;
    }
    const bool is_input = control.get_tag_name() == Tag::Input;
    const std::string type = is_input ? Forms::input_type(control) : std::string{};
    if (is_input && Forms::is_checkable(control) && !is_checkbox_checked(control)) {
        return;
    }
    const std::string_view name = attribute_or_empty(control, Attr::Name);
    if (name.empty()) {
        return;
    }

    if (control.get_tag_name() == Tag::Select) {
        for (const auto* option : Forms::selected_options(control)) {
            if (!Forms::is_option_disabled(*option)) {
                append_entry(entries, name, Forms::option_value(*option));
            }
        }
        return;
    }
    if (is_input && Forms::is_checkable(control)) {
        const auto* value = control.find_attribute(Attr::Value);
        append_entry(entries, name, value ? std::string_view(*value) : std::string_view("on"));
        return;
    }
    if (is_input && type == "file") {
        append_entry(entries, name, {});
        return;
    }
    if (is_input && type == "hidden" && Core::Utils::equals_ignore_case(name, "_charset_")) {
        append_entry(entries, name, "UTF-8");
        return;
    }
    // Text fields, hidden fields, the submitter, and <textarea>, whose content
    // the parser folds into `value` (see Parser::handle_character_data).
    append_entry(entries, name, attribute_or_empty(control, Attr::Value));
}

// Input types whose field "blocks implicit submission" (HTML 4.10.21.2).
bool blocks_implicit_submission(const DOM::Element& control) {
    if (control.get_tag_name() != Tag::Input) {
        return false;
    }
    static constexpr std::string_view kTypes[] = {"text", "search", "tel",  "url",  "email",          "password",
                                                  "date", "month",  "week", "time", "datetime-local", "number"};
    const std::string type = Forms::input_type(control);
    for (const auto known : kTypes) {
        if (type == known) {
            return true;
        }
    }
    // An unknown type is a text field.
    static constexpr std::string_view kOtherTypes[] = {"hidden", "range",  "color", "checkbox", "radio",
                                                       "file",   "submit", "image", "reset",    "button"};
    for (const auto other : kOtherTypes) {
        if (type == other) {
            return false;
        }
    }
    return true;
}

// A GET submission REPLACES the action URL's query with the form data and keeps
// its fragment (HTML "mutate action URL"). This used to append to an existing
// query — sending `?x=1&q=...` where every browser sends `?q=...` — and wrote
// the query after a fragment, where the server never sees it.
std::string with_form_query(std::string action, std::string_view query) {
    std::string fragment;
    if (const size_t hash = action.find('#'); hash != std::string::npos) {
        fragment = action.substr(hash);
        action.resize(hash);
    }
    if (const size_t question = action.find('?'); question != std::string::npos) {
        action.resize(question);
    }
    action.push_back('?');
    action.append(query);
    action.append(fragment);
    return action;
}

// The `method` / `formmethod` attribute: missing, empty and invalid are GET.
FormSubmitMethod parse_form_method(const std::string* method) {
    if (!method || method->empty() || Core::Utils::equals_ignore_case(*method, "get")) {
        return FormSubmitMethod::Get;
    }
    if (Core::Utils::equals_ignore_case(*method, "post")) {
        return FormSubmitMethod::Post;
    }
    HB_LOG_WARN("[form] unsupported method: " << *method << ", falling back to GET");
    return FormSubmitMethod::Get;
}

}  // namespace

std::optional<FormSubmission> build_form_submission_from_dom(const DOM::Node* dom_tree, const DOM::Element& trigger,
                                                             std::string_view base_url) {
    if (base_url.empty()) {
        return std::nullopt;
    }

    const DOM::Element* form = Forms::form_owner(dom_tree, trigger);
    if (!form) {
        if (const auto* form_id = trigger.find_attribute(Attr::Form); form_id && !form_id->empty()) {
            HB_LOG_WARN("[form] form id not found: " << *form_id);
        }
        return std::nullopt;
    }

    const auto controls = Forms::form_controls(dom_tree, *form);

    // Who submitted. An activated submit button is the submitter. Anything
    // else is IMPLICIT submission (Enter in a field, HTML 4.10.21.2): the
    // form's default button, its first submit button in tree order, is
    // activated in the field's place, so its name and value are sent exactly
    // as if it had been clicked. A disabled default button means Enter does
    // nothing; a form with no submit button submits on Enter only while it
    // has a single text-like field.
    const DOM::Element* submitter = nullptr;
    if (Forms::is_submit_button(trigger)) {
        if (Forms::is_disabled(trigger)) {
            return std::nullopt;
        }
        submitter = &trigger;
    } else {
        size_t blocking_fields = 0;
        for (const auto* control : controls) {
            if (!submitter && Forms::is_submit_button(*control)) {
                submitter = control;
            }
            if (blocks_implicit_submission(*control)) {
                ++blocking_fields;
            }
        }
        if (submitter && Forms::is_disabled(*submitter)) {
            return std::nullopt;
        }
        if (!submitter && blocking_fields > 1) {
            return std::nullopt;
        }
    }

    // The submitter's formmethod/formaction override the form's own.
    FormSubmitMethod form_method = parse_form_method(form->find_attribute(Attr::Method));
    std::string_view action = attribute_or_empty(*form, Attr::Action);
    std::string_view enctype = attribute_or_empty(*form, "enctype");
    if (submitter) {
        if (const auto* method = submitter->find_attribute("formmethod")) {
            form_method = parse_form_method(method);
        }
        if (const auto* form_action = submitter->find_attribute("formaction")) {
            action = *form_action;
        }
        if (const auto* form_enctype = submitter->find_attribute("formenctype")) {
            enctype = *form_enctype;
        }
    }
    // A known attribute with a value we do not implement: say so rather than
    // silently sending another encoding than the page asked for.
    if (form_method == FormSubmitMethod::Post && !enctype.empty() &&
        !Core::Utils::equals_ignore_case(enctype, "application/x-www-form-urlencoded")) {
        HB_LOG_WARN("[form] unsupported enctype: " << enctype << ", sending application/x-www-form-urlencoded");
    }

    std::string resolved_action = action.empty() ? std::string(base_url) : Core::resolve_url(base_url, action);
    if (resolved_action.empty()) {
        return std::nullopt;
    }

    std::vector<Entry> entries;
    for (const auto* control : controls) {
        append_control_entries(*control, submitter, entries);
    }

    std::string encoded_fields;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) {
            encoded_fields.push_back('&');
        }
        encoded_fields.append(Core::Utils::form_url_encode_component(entries[i].name));
        encoded_fields.push_back('=');
        encoded_fields.append(Core::Utils::form_url_encode_component(entries[i].value));
    }

    FormSubmission submission;
    submission.method = form_method;
    submission.content_type = "application/x-www-form-urlencoded";
    submission.form_element = form;  // target of the DOM `submit` event (7.2.4.4)
    if (form_method == FormSubmitMethod::Post) {
        submission.url = std::move(resolved_action);
        submission.body = std::move(encoded_fields);
        return submission;
    }

    submission.url = with_form_query(std::move(resolved_action), encoded_fields);
    return submission;
}

}  // namespace Hummingbird::Engine
