// T-FORM-DATA-SET-1: the form data set, per HTML 4.10.21.4 "constructing the
// entry list", and who the submitter is (4.10.21.2 implicit submission,
// 4.10.21.3 form submission algorithm).
//
// Before this, every named <input>/<textarea> was submitted: unchecked
// checkboxes (as `name=`), disabled controls, every button whether clicked or
// not; <select> and the clicked button's own name/value never were.
//
// The first tests use DuckDuckGo's bot-check page as our browser received it
// on 2026-12-11 (tests/fixtures/ddg/ddg_challenge.html, written by
// HB_DEBUG_DUMP_DOCUMENTS). The markup is verbatim; three session values were
// replaced by placeholders of the same length and alphabet before committing
// (the `ct` hidden field, the `gk` challenge id, the `o` parameter), and the
// four-character feedback code by 0000. The rest are one small fixture per
// rule.

#include <gtest/gtest.h>

#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "engine/document/DocumentModel.h"
#include "engine/forms/FormControls.h"
#include "engine/forms/FormSubmission.h"

namespace {
using Hummingbird::DOM::Element;
using Hummingbird::DOM::Node;
using Hummingbird::Engine::DocumentModel;
using Hummingbird::Engine::FormSubmission;
using Hummingbird::Engine::FormSubmitMethod;

constexpr std::string_view kBase = "https://example.dev/dir/page?old=1";

std::string read_fixture(const std::string& name) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/" + name, std::ios::binary);
    EXPECT_TRUE(file.good()) << "missing fixture " << name;
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

Element* find_if(Node* node, const std::function<bool(const Element&)>& matches) {
    if (auto* element = dynamic_cast<Element*>(node)) {
        if (matches(*element)) return element;
    }
    for (const auto& child : node->get_children()) {
        if (auto* found = find_if(child.get(), matches)) return found;
    }
    return nullptr;
}

Element* by_attribute(Node* root, std::string_view name, std::string_view value) {
    return find_if(root, [&](const Element& element) {
        const auto* found = element.find_attribute(name);
        return found && *found == value;
    });
}

// A parsed document plus "act on the element with this id".
class Page {
public:
    explicit Page(const std::string& html) { EXPECT_TRUE(model_.parse_html(html).ok); }

    Element* id(std::string_view value) { return by_attribute(model_.dom_root(), "id", value); }
    Node* root() { return model_.dom_root(); }

    std::optional<FormSubmission> submit(const Element* trigger, std::string_view base = kBase) {
        EXPECT_NE(trigger, nullptr);
        if (!trigger) return std::nullopt;
        return model_.build_form_submission(*trigger, base);
    }
    // The POST body, or the query of a GET, of the submission `id` causes;
    // "<none>" when it causes none.
    std::string data(std::string_view trigger_id) {
        const auto submission = submit(id(trigger_id));
        if (!submission) return "<none>";
        if (submission->method == FormSubmitMethod::Post) return submission->body;
        const auto question = submission->url.find('?');
        return question == std::string::npos ? std::string("<no query>") : submission->url.substr(question + 1);
    }

private:
    DocumentModel model_;
};

constexpr std::string_view kTile0 = "image-check_80dbb8e3c60214dd0db866219aa08550";
constexpr std::string_view kTile4 = "image-check_ff52c2d2cf8c0e166879e2805506e2c9";
constexpr std::string_view kTile8 = "image-check_26d6dc152174a62dd26ffb51ca66a3dc";
constexpr std::string_view kChallengeId = "0123456789abcdef0123456789abcdef";

std::string challenge_token(Page& page) {
    const auto* ct = by_attribute(page.root(), "name", "ct");
    EXPECT_NE(ct, nullptr);
    return ct ? *ct->find_attribute("value") : std::string{};
}

// ---- The captured DuckDuckGo challenge page ----

TEST(FormDataSetDdgChallengeTest, WithNothingTickedOnlyTheTokenAndTheSubmitButtonAreSent) {
    Page page(read_fixture("ddg/ddg_challenge.html"));
    const auto* button = by_attribute(page.root(), "name", "challenge-submit");
    ASSERT_NE(button, nullptr);
    const auto submission = page.submit(button, "https://html.duckduckgo.com/html/");
    ASSERT_TRUE(submission.has_value());

    EXPECT_EQ(submission->method, FormSubmitMethod::Post);
    // Nine unticked tiles contribute nothing (they used to be sent as
    // `image-check_â€¦=` each, which reads as nine answers); the nameless
    // "Images not loading?" checkbox never does; the button that was clicked
    // carries the challenge id (it used to be left out).
    const std::string token = challenge_token(page);
    ASSERT_EQ(token.size(), 840u);
    EXPECT_EQ(submission->body, "ct=" + token + "&challenge-submit=" + std::string(kChallengeId));
    ASSERT_NE(submission->form_element, nullptr);
    EXPECT_EQ(*submission->form_element->find_attribute("id"), "challenge-form");
}

TEST(FormDataSetDdgChallengeTest, TickedTilesAreSentAsOnInTreeOrderBetweenTheTokenAndTheButton) {
    Page page(read_fixture("ddg/ddg_challenge.html"));
    for (const auto tile : {kTile8, kTile0, kTile4}) {
        auto* box = page.id(tile);
        ASSERT_NE(box, nullptr) << tile;
        box->set_attribute("checked", "");
    }
    const auto submission = page.submit(by_attribute(page.root(), "name", "challenge-submit"),
                                        "https://html.duckduckgo.com/html/");
    ASSERT_TRUE(submission.has_value());
    // The tiles have no `value`, so a ticked one is "on".
    EXPECT_EQ(submission->body, "ct=" + challenge_token(page) + "&" + std::string(kTile0) + "=on&" +
                                    std::string(kTile4) + "=on&" + std::string(kTile8) +
                                    "=on&challenge-submit=" + std::string(kChallengeId));
}

TEST(FormDataSetDdgChallengeTest, ThePostGoesToTheFormsActionWithItsQueryKept) {
    Page page(read_fixture("ddg/ddg_challenge.html"));
    const auto submission = page.submit(by_attribute(page.root(), "name", "challenge-submit"),
                                        "https://html.duckduckgo.com/html/");
    ASSERT_TRUE(submission.has_value());
    // A POST keeps the action's own query (only GET replaces it): the
    // challenge's parameters travel in the URL, the answers in the body.
    EXPECT_EQ(submission->url.rfind("https://duckduckgo.com/anomaly.js?sv=html&cc=sre&st=1796991071&gk=", 0), 0u)
        << submission->url;
    EXPECT_NE(submission->url.find("&r=euw"), std::string::npos) << submission->url;
    // Not asserted: the exact URL. The action embeds the user's query raw
    // (`q=kachna zluta a+b&c`) and resolve_url keeps the spaces and the
    // non-ASCII bytes as they are, where the URL Standard percent-encodes
    // them; libcurl refuses a URL with a space (T-URL-PERCENT-ENCODE-1,
    // Hermes). When that lands, pin the whole URL here.
}

// ---- One fixture per rule ----

TEST(FormDataSetTest, AnUncheckedCheckboxOrRadioIsNotSubmittedAndACheckedOneSendsItsValueOrOn) {
    Page page(R"HTML(<form method="post" action="/a">
      <input type="checkbox" name="plain">
      <input type="checkbox" name="ticked" checked>
      <input type="checkbox" name="valued" value="yes" checked>
      <input type="checkbox" name="empty-value" value="" checked>
      <input type="CHECKBOX" name="upper">
      <input type="radio" name="size" value="s">
      <input type="radio" name="size" value="m" checked>
      <input type="radio" name="bare" checked>
      <input type="radio" name="none" value="x">
      <button id="go">Go</button>
    </form>)HTML");
    EXPECT_EQ(page.data("go"), "ticked=on&valued=yes&empty-value=&size=m&bare=on");
}

TEST(FormDataSetTest, DisabledControlsAreSkipped) {
    Page page(R"HTML(<form method="post" action="/a">
      <input name="a" value="1">
      <input name="b" value="2" disabled>
      <textarea name="c" disabled>3</textarea>
      <input type="checkbox" name="d" checked disabled>
      <select name="e" disabled><option selected>5</option></select>
      <fieldset disabled>
        <legend><input name="in-legend" value="kept"></legend>
        <legend><input name="in-second-legend" value="dropped"></legend>
        <input name="f" value="6">
        <div><input name="g" value="7"></div>
      </fieldset>
      <fieldset><input name="h" value="8"></fieldset>
      <button id="go">Go</button>
    </form>)HTML");
    EXPECT_EQ(page.data("go"), "a=1&in-legend=kept&h=8");
}

TEST(FormDataSetTest, OnlyTheButtonThatSubmittedIsInTheDataSet) {
    const std::string html = R"HTML(<form method="post" action="/a">
      <input name="q" value="x">
      <button id="save" name="action" value="save">Save</button>
      <button id="delete" name="action" value="delete">Delete</button>
      <input id="preview" type="submit" name="preview" value="Preview">
      <input id="bare" type="submit" name="bare">
      <button id="nameless">Nameless</button>
      <input type="reset" name="reset" value="r">
      <input type="button" name="plain" value="p">
      <input type="image" name="img" src="x.png">
      <button type="reset" name="breset" value="r">Reset</button>
      <button type="button" name="bbutton" value="b">Button</button>
    </form>)HTML";
    Page page(html);
    EXPECT_EQ(page.data("save"), "q=x&action=save");
    EXPECT_EQ(page.data("delete"), "q=x&action=delete");
    EXPECT_EQ(page.data("preview"), "q=x&preview=Preview");
    // No `value` attribute: the value is the empty string (HTML 4.10.5.1.19).
    EXPECT_EQ(page.data("bare"), "q=x&bare=");
    EXPECT_EQ(page.data("nameless"), "q=x");
}

TEST(FormDataSetTest, AButtonWithAnInvalidTypeIsASubmitButton) {
    Page page(R"HTML(<form method="post" action="/a"><input name="q" value="x">
      <button id="odd" type="banana" name="b" value="1">Odd</button>
      <button id="empty" type="" name="e" value="2">Empty</button></form>)HTML");
    EXPECT_EQ(page.data("odd"), "q=x&b=1");
    EXPECT_EQ(page.data("empty"), "q=x&e=2");
}

TEST(FormDataSetTest, ADisabledSubmitButtonSubmitsNothing) {
    Page page(R"HTML(<form method="post" action="/a"><input name="q" value="x">
      <button id="off" name="b" value="1" disabled>Off</button>
      <fieldset disabled><button id="in-fieldset" name="c" value="2">Off too</button></fieldset></form>)HTML");
    EXPECT_EQ(page.data("off"), "<none>");
    EXPECT_EQ(page.data("in-fieldset"), "<none>");
}

// Enter in a field "clicks" the form's default button (its first submit
// button in tree order), so that button's name and value are sent.
TEST(FormDataSetTest, ImplicitSubmissionSendsTheDefaultButton) {
    Page page(R"HTML(<form method="post" action="/a">
      <input id="field" name="q" value="x">
      <button type="button" name="not-submit" value="0">Menu</button>
      <button name="first" value="1">First</button>
      <input type="submit" name="second" value="2">
    </form>)HTML");
    EXPECT_EQ(page.data("field"), "q=x&first=1");
}

// DuckDuckGo's own search form (tests/fixtures/ddg/ddg_home.html): Enter in
// `q` sends `b=` too, exactly as a click on the button does.
TEST(FormDataSetTest, TheDdgHomeFormSendsItsButtonOnEnterAndOnClick) {
    Page page(read_fixture("ddg/ddg_home.html"));
    page.id("search_form_input_homepage")->set_attribute("value", "duck");
    EXPECT_EQ(page.data("search_form_input_homepage"), "q=duck&b=");
    EXPECT_EQ(page.data("search_button_homepage"), "q=duck&b=");
}

TEST(FormDataSetTest, ADisabledDefaultButtonBlocksImplicitSubmission) {
    Page page(R"HTML(<form method="post" action="/a"><input id="field" name="q" value="x">
      <button name="first" value="1" disabled>First</button>
      <button name="second" value="2">Second</button></form>)HTML");
    EXPECT_EQ(page.data("field"), "<none>");
}

TEST(FormDataSetTest, WithoutASubmitButtonEnterSubmitsOnlyASingleTextField) {
    Page one(R"HTML(<form action="/a"><input id="field" name="q" value="x">
      <input type="hidden" name="h" value="1"><input type="checkbox" name="c" checked>
      <textarea name="t">y</textarea></form>)HTML");
    EXPECT_EQ(one.data("field"), "q=x&h=1&c=on&t=y");

    Page two(R"HTML(<form action="/a"><input id="field" name="q" value="x">
      <input type="password" name="p" value="y"></form>)HTML");
    EXPECT_EQ(two.data("field"), "<none>");

    // With a submit button the number of fields does not matter.
    Page with_button(R"HTML(<form action="/a"><input id="field" name="q" value="x">
      <input type="password" name="p" value="y"><button>Go</button></form>)HTML");
    EXPECT_EQ(with_button.data("field"), "q=x&p=y");
}

TEST(FormDataSetTest, ASelectSendsItsSelectedEnabledOptions) {
    Page page(R"HTML(<form method="post" action="/a">
      <select name="attr"><option value="1">One</option><option value="2" selected>Two</option></select>
      <select name="text"><option>  First   label </option><option selected>  Second
          label  </option></select>
      <select name="default"><option disabled>Choose</option><option value="first-enabled">A</option><option value="b">B</option></select>
      <select name="two-selected"><option value="1" selected>1</option><option value="2" selected>2</option></select>
      <select name="multi" multiple><option value="1" selected>1</option><option value="2">2</option><option value="3" selected>3</option></select>
      <select name="multi-none" multiple><option value="1">1</option></select>
      <select name="placeholder"><option value="" disabled selected>Choose</option><option value="x">X</option></select>
      <select name="grouped"><optgroup label="g" disabled><option value="off">Off</option></optgroup><optgroup label="h"><option value="on">On</option></optgroup></select>
      <select name="empty"></select>
      <select><option value="nameless" selected>N</option></select>
      <button id="go">Go</button>
    </form>)HTML");
    EXPECT_EQ(page.data("go"),
              "attr=2&text=Second+label&default=first-enabled&two-selected=2&multi=1&multi=3&grouped=on");
}

// Controls associated by `form=` take their place in TREE order, wherever in
// the document they stand; a descendant that names another form is not ours.
TEST(FormDataSetTest, FormAttributeControlsAreSubmittedInTreeOrder) {
    Page page(R"HTML(<body>
      <input name="before" value="1" form="f">
      <form id="f" method="post" action="/a">
        <input name="inside-1" value="2">
        <input name="other-forms" value="x" form="g">
        <input name="nowhere" value="x" form="missing">
        <input name="inside-2" value="3">
        <button id="go" name="go" value="4">Go</button>
      </form>
      <form id="g" method="post" action="/b"><input name="g-own" value="5"><button id="go-g">Go</button></form>
      <textarea name="after" form="f">6</textarea>
      <button id="outside" form="f" name="outside" value="7">Outside</button>
    </body>)HTML");
    EXPECT_EQ(page.data("go"), "before=1&inside-1=2&inside-2=3&go=4&after=6");
    EXPECT_EQ(page.data("outside"), "before=1&inside-1=2&inside-2=3&after=6&outside=7");
    EXPECT_EQ(page.data("go-g"), "other-forms=x&g-own=5");
}

TEST(FormDataSetTest, LineBreaksAreSubmittedAsCrLf) {
    Page page("<form method=\"post\" action=\"/a\"><textarea name=\"t\">one\ntwo\r\nthree\rfour</textarea>"
              "<button id=\"go\">Go</button></form>");
    EXPECT_EQ(page.data("go"), "t=one%0D%0Atwo%0D%0Athree%0D%0Afour");
}

TEST(FormDataSetTest, TheSubmittersFormactionAndFormmethodOverrideTheForms) {
    Page page(R"HTML(<form method="get" action="/search">
      <input name="q" value="x">
      <button id="plain">Search</button>
      <button id="post" formmethod="post" formaction="/save" name="how" value="post">Save</button>
      <button id="here" formaction="">Here</button>
      <input id="get-elsewhere" type="submit" formaction="https://other.example/find?stale=1">
    </form>)HTML");

    const auto plain = page.submit(page.id("plain"));
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(plain->method, FormSubmitMethod::Get);
    EXPECT_EQ(plain->url, "https://example.dev/search?q=x");

    const auto post = page.submit(page.id("post"));
    ASSERT_TRUE(post.has_value());
    EXPECT_EQ(post->method, FormSubmitMethod::Post);
    EXPECT_EQ(post->url, "https://example.dev/save");
    EXPECT_EQ(post->body, "q=x&how=post");

    // An empty formaction is the document's own URL (its query replaced, GET).
    const auto here = page.submit(page.id("here"));
    ASSERT_TRUE(here.has_value());
    EXPECT_EQ(here->url, "https://example.dev/dir/page?q=x");

    const auto elsewhere = page.submit(page.id("get-elsewhere"));
    ASSERT_TRUE(elsewhere.has_value());
    EXPECT_EQ(elsewhere->url, "https://other.example/find?q=x");
}

TEST(FormDataSetTest, NamelessFileCharsetAndDatalistControls) {
    Page page(R"HTML(<form method="post" action="/a">
      <input value="nameless">
      <input name="" value="empty-name">
      <input type="file" name="upload">
      <input type="hidden" name="_charset_">
      <input type="hidden" name="_CHARSET_" value="ignored">
      <input type="text" name="_charset_" value="text-keeps-its-value">
      <datalist><input name="in-datalist" value="x"></datalist>
      <input type="banana" name="unknown-type" value="is-text">
      <button id="go">Go</button>
    </form>)HTML");
    EXPECT_EQ(page.data("go"),
              "upload=&_charset_=UTF-8&_CHARSET_=UTF-8&_charset_=text-keeps-its-value&unknown-type=is-text");
}

// ---- The helpers the rules are built from ----

TEST(FormControlsTest, FormOwnerFollowsTheFormAttributeBeforeTheAncestor) {
    Page page(R"HTML(<form id="outer"><input id="own"><input id="pointed" form="other">
      <input id="dangling" form="missing"><input id="empty" form=""></form>
      <form id="other"></form><input id="orphan">)HTML");
    using Hummingbird::Engine::Forms::form_owner;
    EXPECT_EQ(form_owner(page.root(), *page.id("own")), page.id("outer"));
    EXPECT_EQ(form_owner(page.root(), *page.id("pointed")), page.id("other"));
    EXPECT_EQ(form_owner(page.root(), *page.id("dangling")), nullptr);
    // An empty `form` attribute is as good as none (HTML 4.10.17.3).
    EXPECT_EQ(form_owner(page.root(), *page.id("empty")), page.id("outer"));
    EXPECT_EQ(form_owner(page.root(), *page.id("orphan")), nullptr);
}
}  // namespace
