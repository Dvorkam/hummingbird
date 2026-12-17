// What a click does to a checkbox, a radio button and a label (HTML 4.10.5.5,
// 4.10.4; DOM "activation behavior"), with the checkedness kept as STATE and
// not in the `checked` attribute (HTML 4.10.5.4), and `:checked`, the painter,
// the script `checked` property and form submission all reading that state.
//
// T-DDG-CHALLENGE-PAGE-1. The first tests drive DuckDuckGo's bot-check page as
// our browser received it on 2026-12-11 (tests/fixtures/ddg/ddg_challenge.html
// and its two stylesheets, see DocumentFormDataSet.test.cpp for what was
// scrubbed) through the real Tab. Its nine tiles are
//   <label for="image-check_ID"><input type="checkbox" class="anomaly-modal__check"
//          name="image-check_ID" id="image-check_ID"><img ...></label>
// with `.anomaly-modal__check{display:none}`: the box itself can never be
// clicked, only its label, and the only sign of a tick is what `:checked`
// styles. Before this nothing could tick one.
//
// The rest are one small fixture per rule, driven through DocumentPipeline
// the way the Tab drives it: dispatch the click, restyle when it reports a
// change, then offer the point for focus.

#include <gtest/gtest.h>

#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/dom/Element.h"
#include "core/dom/Node.h"
#include "core/platform_api/INetwork.h"
#include "core/platform_api/ImageDecoderFactory.h"
#include "core/platform_api/InputEvent.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "core/platform_api/ScriptEngineFactory.h"
#include "engine/document/DocumentPipeline.h"
#include "engine/forms/FormSubmission.h"
#include "engine/resources/ResourceStore.h"
#include "layout/RenderObject.h"
#include "layout/paint/StackingContext.h"
#include "style/types/ComputedStyle.h"
#include "test_utils/DdgChallengeCapture.h"
#include "test_utils/HeadlessTabHarness.h"
#include "test_utils/TestGraphicsContext.h"

namespace {
using Hummingbird::NetworkRequestOptions;
using Hummingbird::NetworkResponse;
using Hummingbird::Css::ComputedStyle;
using Hummingbird::DOM::Element;
using Hummingbird::DOM::Node;
using Hummingbird::Engine::DocumentPipeline;
using Hummingbird::Engine::FormSubmitMethod;
using Hummingbird::Layout::Point;
using Hummingbird::Layout::Rect;
using Hummingbird::Layout::RenderObject;
using Hummingbird::Test::HeadlessTabHarness;

std::string read_fixture(const std::string& name) {
    std::ifstream file(std::string(HB_TEST_FIXTURE_DIR) + "/" + name, std::ios::binary);
    EXPECT_TRUE(file.good()) << "missing fixture " << name;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

Element* find_if(Node* node, const std::function<bool(const Element&)>& matches) {
    if (!node) return nullptr;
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

Node* dom_root(const RenderObject* render_root) {
    return render_root ? const_cast<Node*>(render_root->get_dom_node()) : nullptr;
}

// Where `element`'s box is painted, in the coordinates a click arrives in;
// nothing when it has no box (`display: none`).
std::optional<Rect> box_of(const RenderObject* render_root, const Element* element) {
    if (!render_root || !element) return std::nullopt;
    for (const auto& entry : Hummingbird::Layout::Stacking::build_paint_order(*render_root, nullptr)) {
        if (entry.node && entry.node->get_dom_node() == element) return entry.absolute;
    }
    return std::nullopt;
}

Point centre(const Rect& rect) {
    return {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};
}

Hummingbird::InputEvent key(Hummingbird::EventType type, Hummingbird::Key which) {
    Hummingbird::InputEvent event{};
    event.type = type;
    event.key.key = which;
    return event;
}

// ---------------------------------------------------------------------------
// The captured DuckDuckGo challenge page, through the real Tab.
// ---------------------------------------------------------------------------

using Hummingbird::Test::DdgChallenge::kChallengeId;
using Hummingbird::Test::DdgChallenge::kPageUrl;
using Hummingbird::Test::DdgChallenge::kQuery;
using Hummingbird::Test::DdgChallenge::kSubmitUrl;
using Hummingbird::Test::DdgChallenge::kTile0;
using Hummingbird::Test::DdgChallenge::kTile4;
using Hummingbird::Test::DdgChallenge::kTile8;
const std::string kSheetL = "https://duckduckgo.com/dist/l.4db20359cb90b7c3b91a.css";
const std::string kSheetLc = "https://duckduckgo.com/dist/lc.e4363f4c4e05cdc2a4be.css";

// One POST as the transport received it.
struct PostedRequest {
    std::string url;
    std::string body;
    std::string content_type;
};

class FixtureNetwork final : public Hummingbird::INetwork {
public:
    void get(const std::string& url, std::function<void(NetworkResponse)> callback,
             const NetworkRequestOptions&) override {
        respond(pages, url, std::move(callback));
    }
    void post(const std::string& url, std::string_view body, std::function<void(NetworkResponse)> callback,
              const NetworkRequestOptions& options) override {
        posted.push_back({url, std::string(body), options.content_type});
        respond(post_pages.count(url) ? post_pages : pages, url, std::move(callback));
    }
    void shutdown() override {}

    // url -> (content type, body); a POST to a url missing from `post_pages`
    // is answered from `pages`.
    std::map<std::string, std::pair<std::string, std::string>> pages;
    std::map<std::string, std::pair<std::string, std::string>> post_pages;
    std::vector<PostedRequest> posted;

private:
    static void respond(const std::map<std::string, std::pair<std::string, std::string>>& from, const std::string& url,
                        std::function<void(NetworkResponse)> callback) {
        NetworkResponse response;
        response.url = url;
        response.effective_url = url;
        if (const auto found = from.find(url); found != from.end()) {
            response.status = 200;
            response.headers.add("Content-Type", found->second.first);
            response.body = found->second.second;
        } else {
            response.status = 404;
            response.headers.add("Content-Type", "text/plain");
            response.body = "not here";
        }
        if (callback) callback(std::move(response));
    }
};

class ChallengePage {
public:
    // How the challenge is reached: `Direct` serves it at kPageUrl on GET, as
    // the capture was saved; `BySearch` serves DuckDuckGo's HTML search form
    // there instead, and the challenge only as the answer to its POST, which
    // is how a person meets it.
    enum class Arrival { Direct, BySearch };

    explicit ChallengePage(Arrival arrival = Arrival::Direct) : ChallengePage(make_network(arrival)) {}

    Node* root() { return dom_root(harness_.tab().render_root()); }
    Element* id(std::string_view value) { return by_attribute(root(), "id", value); }
    std::optional<Rect> box(const Element* element) { return box_of(harness_.tab().render_root(), element); }
    const std::vector<PostedRequest>& posted() const { return network_->posted; }

    // The tile whose checkbox has this id: the `.anomaly-modal__box` around it.
    Element* tile(std::string_view checkbox_id) {
        for (Node* node = id(checkbox_id); node; node = node->get_parent()) {
            auto* element = dynamic_cast<Element*>(node);
            if (element && element->class_contains("anomaly-modal__box")) return element;
        }
        return nullptr;
    }

    // A click where the element is laid out, as the app's router makes it.
    ::testing::AssertionResult click(const Element* element) {
        const auto rect = box(element);
        if (!rect) return ::testing::AssertionFailure() << "the element has no box to click";
        const Point point = centre(*rect);
        harness_.dispatch_click(point);
        harness_.tab().focus_input_at(point, harness_.viewport());
        return ::testing::AssertionSuccess();
    }

    // The submission a click on Submit makes, not yet sent.
    std::optional<Hummingbird::Engine::FormSubmission> press_submit() {
        const auto rect = box(by_attribute(root(), "name", "challenge-submit"));
        if (!rect) return std::nullopt;
        return harness_.tab().submit_form_at(centre(*rect), harness_.viewport());
    }

    // Types into the focused field and presses Enter, then sends what that
    // submits.
    ::testing::AssertionResult type_and_press_enter(std::string_view text) {
        if (!harness_.tab().has_focused_input()) return ::testing::AssertionFailure() << "no field has focus";
        harness_.tab().handle_text_input(text);
        auto result = harness_.tab().handle_key_down(key(Hummingbird::EventType::KeyDown, Hummingbird::Key::Enter));
        if (!result.submitted_form) return ::testing::AssertionFailure() << "Enter submitted nothing";
        return send(*result.submitted_form);
    }

    // Clicks Submit and sends what that submits.
    ::testing::AssertionResult press_submit_and_send() {
        const auto submission = press_submit();
        if (!submission) return ::testing::AssertionFailure() << "the click hit no submit button";
        return send(*submission);
    }

    std::string token() {
        const auto* ct = by_attribute(root(), "name", "ct");
        return ct ? *ct->find_attribute("value") : std::string{};
    }

private:
    explicit ChallengePage(std::unique_ptr<FixtureNetwork> network)
        : network_(network.get()),
          harness_(std::move(network), nullptr, Hummingbird::create_resource_provider(),
                   Hummingbird::create_image_decoder()) {
        // Tall enough for the whole dialog: a click must be inside the viewport.
        harness_.set_viewport({0.0f, 0.0f, 1024.0f, 1600.0f});
        harness_.navigate(kPageUrl);
        settle();
    }

    static std::unique_ptr<FixtureNetwork> make_network(Arrival arrival) {
        auto network = std::make_unique<FixtureNetwork>();
        const std::pair<std::string, std::string> challenge{"text/html; charset=UTF-8",
                                                            read_fixture("ddg/ddg_challenge.html")};
        if (arrival == Arrival::BySearch) {
            network->pages[std::string(kPageUrl)] = {"text/html; charset=UTF-8", read_fixture("ddg/ddg_home.html")};
            network->post_pages[std::string(kPageUrl)] = challenge;
        } else {
            network->pages[std::string(kPageUrl)] = challenge;
        }
        network->pages[kSheetL] = {"text/css", read_fixture("ddg/ddg_challenge_l.css")};
        network->pages[kSheetLc] = {"text/css", read_fixture("ddg/ddg_challenge_lc.css")};
        return network;
    }

    void settle() {
        for (int i = 0; i < 8; ++i) harness_.tick();
    }

    // What the app's router does with a submission
    // (DocumentEventRouter::submit_or_navigate): the DOM `submit` event, then
    // the navigation.
    ::testing::AssertionResult send(const Hummingbird::Engine::FormSubmission& submission) {
        if (harness_.tab().dispatch_submit(submission.form_element).default_prevented) {
            return ::testing::AssertionFailure() << "the page cancelled the submit";
        }
        harness_.tab().navigate(submission);
        settle();
        return ::testing::AssertionSuccess();
    }

    FixtureNetwork* network_;  // owned by the Tab in `harness_`
    HeadlessTabHarness harness_;
};

// On the sheet exactly as served. Until the float fix of S084 this needed
// `.anomaly-modal__box:before{width:0}` appended to the sheet: the page's
// `.anomaly-modal__box:before{content:"";display:block;padding-top:100%;float:left}`
// was laid out container-wide and pushed each label out of its 100px
// `overflow:hidden` tile, where no click reached it.
TEST(FormActivationDdgChallengeTest, TilesTickOnThePageExactlyAsServed) {
    ChallengePage page;
    for (const auto tile_id : {kTile0, kTile4, kTile8}) {
        auto* checkbox = page.id(tile_id);
        ASSERT_NE(checkbox, nullptr);
        ASSERT_FALSE(checkbox->checkedness());
        // `.anomaly-modal__check{display:none}`: no box until it is ticked.
        ASSERT_FALSE(page.box(checkbox).has_value());

        ASSERT_TRUE(page.click(page.tile(tile_id))) << tile_id;

        EXPECT_TRUE(checkbox->checkedness()) << tile_id;
        // The state, not the attribute: the markup still has no `checked`.
        EXPECT_FALSE(checkbox->has_attribute("checked")) << tile_id;
        // `.anomaly-modal__check:checked{position:absolute;display:block}`
        const auto style = checkbox->get_computed_style();
        ASSERT_NE(style, nullptr);
        EXPECT_EQ(style->display, ComputedStyle::Display::Block) << tile_id;
        EXPECT_EQ(style->position, ComputedStyle::Position::Absolute) << tile_id;
        EXPECT_TRUE(page.box(checkbox).has_value()) << "a ticked tile shows its checkbox";
        // `.anomaly-modal__check:checked+img{box-shadow:0 0 0 3px #3969ef}`
        auto* image = by_attribute(page.root(), "id", "image-" + std::string(tile_id.substr(12)));
        ASSERT_NE(image, nullptr);
        ASSERT_NE(image->get_computed_style(), nullptr);
        EXPECT_TRUE(image->get_computed_style()->box_shadow.has_value()) << tile_id;
    }

    // Exactly the ticked tiles, in tree order, between the token and the button.
    auto submission = page.press_submit();
    ASSERT_TRUE(submission.has_value());
    EXPECT_EQ(submission->method, FormSubmitMethod::Post);
    EXPECT_EQ(submission->body, "ct=" + page.token() + "&" + std::string(kTile0) + "=on&" + std::string(kTile4) +
                                    "=on&" + std::string(kTile8) + "=on&challenge-submit=" + std::string(kChallengeId));

    // A second click on a tile takes the tick back: gone from the page and
    // from the request.
    ASSERT_TRUE(page.click(page.tile(kTile4)));
    auto* unticked = page.id(kTile4);
    EXPECT_FALSE(unticked->checkedness());
    EXPECT_EQ(unticked->get_computed_style()->display, ComputedStyle::Display::None);
    submission = page.press_submit();
    ASSERT_TRUE(submission.has_value());
    EXPECT_EQ(submission->body, "ct=" + page.token() + "&" + std::string(kTile0) + "=on&" + std::string(kTile8) +
                                    "=on&challenge-submit=" + std::string(kChallengeId));
}

// The errand from end to end, the way a person meets it: a search with spaces
// and accented letters on DuckDuckGo's HTML search form is answered with the
// challenge; three tiles are ticked through their labels; Submit is pressed and
// sent the way the app's router sends it. What reaches the transport is the
// challenge form's action, percent-encoded, as a POST carrying exactly the
// three tiles. The transport is a fixture: that libcurl accepts the encoded
// URL and refuses the raw one is CurlNetwork.test.cpp's (S085).
TEST(FormActivationDdgChallengeTest, ASearchWithAccentsIsChallengedAndTheTickedTilesArePosted) {
    ChallengePage page(ChallengePage::Arrival::BySearch);
    ASSERT_EQ(page.id(kTile0), nullptr) << "the search form comes first";

    // The search box is autofocused.
    ASSERT_TRUE(page.type_and_press_enter(kQuery));
    ASSERT_EQ(page.posted().size(), 1u);
    EXPECT_EQ(page.posted()[0].url, kPageUrl);
    EXPECT_EQ(page.posted()[0].content_type, "application/x-www-form-urlencoded");
    EXPECT_EQ(page.posted()[0].body, "q=kachna+%C5%BElut%C3%A1+a%2Bb%26c&b=");

    for (const auto tile_id : {kTile0, kTile4, kTile8}) {
        ASSERT_NE(page.id(tile_id), nullptr) << "the answer to the search is the challenge";
        ASSERT_TRUE(page.click(page.tile(tile_id))) << tile_id;
        ASSERT_TRUE(page.id(tile_id)->checkedness()) << tile_id;
    }
    const std::string token = page.token();
    ASSERT_EQ(token.size(), 840u);

    ASSERT_TRUE(page.press_submit_and_send());
    ASSERT_EQ(page.posted().size(), 2u);
    const auto& answer = page.posted()[1];
    EXPECT_EQ(answer.url, kSubmitUrl);
    EXPECT_EQ(answer.content_type, "application/x-www-form-urlencoded");
    EXPECT_EQ(answer.body, "ct=" + token + "&" + std::string(kTile0) + "=on&" + std::string(kTile4) + "=on&" +
                               std::string(kTile8) + "=on&challenge-submit=" + std::string(kChallengeId));
}

// "Images not loading?" is `<input class="feedback-toggle" type="checkbox"
// id="feedback" unchecked /><label for="feedback" class="feedback-text">`,
// with `.feedback-toggle{display:none}` and
// `.feedback-toggle:checked~.feedback-content{...display:block}`: a label next
// to its hidden checkbox, on the sheet exactly as served.
TEST(FormActivationDdgChallengeTest, TheFeedbackLabelTicksItsHiddenCheckboxAndOpensTheHelp) {
    ChallengePage page;
    auto* toggle = page.id("feedback");
    auto* label = by_attribute(page.root(), "for", "feedback");
    auto* help = find_if(page.root(), [](const Element& e) { return e.class_contains("feedback-content"); });
    ASSERT_NE(toggle, nullptr);
    ASSERT_NE(label, nullptr);
    ASSERT_NE(help, nullptr);
    ASSERT_FALSE(page.box(help).has_value());

    ASSERT_TRUE(page.click(label));
    EXPECT_TRUE(toggle->checkedness());
    EXPECT_FALSE(toggle->has_attribute("checked"));
    EXPECT_EQ(help->get_computed_style()->display, ComputedStyle::Display::Block);
    EXPECT_TRUE(page.box(help).has_value());

    // The nameless toggle is no part of the answer.
    const auto submission = page.press_submit();
    ASSERT_TRUE(submission.has_value());
    EXPECT_EQ(submission->body, "ct=" + page.token() + "&challenge-submit=" + std::string(kChallengeId));

    ASSERT_TRUE(page.click(label));
    EXPECT_FALSE(toggle->checkedness());
    EXPECT_FALSE(page.box(help).has_value());
}

// ---------------------------------------------------------------------------
// One fixture per rule, through DocumentPipeline.
// ---------------------------------------------------------------------------

constexpr const char* kBase = "https://example.dev/page";

// `input:checked + span` paints a marker, so a test can ask whether the rule
// applies to an element right now.
constexpr const char* kStyle =
    "<style>body{margin:0;padding:8px} input:checked + span{background:rgb(1,2,3)}"
    " .hidden{display:none} label, span, a{display:inline-block; padding:4px}</style>";

class Doc {
public:
    explicit Doc(const std::string& body, bool with_script_engine = true)
        : provider_(Hummingbird::create_resource_provider()),
          pipeline_(&store_, provider_.get(), nullptr,
                    with_script_engine ? Hummingbird::create_script_engine() : nullptr) {
        const std::string html =
            std::string("<!doctype html><html><head>") + kStyle + "</head><body>" + body + "</body></html>";
        EXPECT_TRUE(pipeline_.parse_html(html));
        restyle();
        if (pipeline_.run_scripts()) restyle();
    }

    Node* root() { return dom_root(pipeline_.render_root()); }
    Element* id(std::string_view value) {
        auto* element = by_attribute(root(), "id", value);
        EXPECT_NE(element, nullptr) << "no element with id " << value;
        return element;
    }
    bool checked(std::string_view element_id) { return id(element_id)->checkedness(); }
    // Does `input:checked + span` apply to this span?
    bool styled_checked(std::string_view span_id) {
        const auto style = id(span_id)->get_computed_style();
        return style && style->background.has_value() && style->background->r == 1 && style->background->g == 2 &&
               style->background->b == 3;
    }
    std::string log() {
        const auto* value = id("log")->find_attribute("data-log");
        return value ? *value : std::string{};
    }

    DocumentPipeline::HitTestContext at(std::string_view element_id) {
        const auto rect = box_of(pipeline_.render_root(), id(element_id));
        EXPECT_TRUE(rect.has_value()) << element_id << " has no box";
        return {rect ? centre(*rect) : Point{-1.0f, -1.0f}, viewport_, kBase, 0.0f, 1};
    }

    // What the app's router does with a mouse press.
    DocumentPipeline::ScriptDispatchResult click(std::string_view element_id) { return click_at(at(element_id)); }
    DocumentPipeline::ScriptDispatchResult click_at(const Point& point) {
        return click_at(DocumentPipeline::HitTestContext{point, viewport_, kBase, 0.0f, 1});
    }
    std::optional<Rect> box(std::string_view element_id) { return box_of(pipeline_.render_root(), id(element_id)); }

    DocumentPipeline::ScriptDispatchResult click_at(const DocumentPipeline::HitTestContext& context) {
        const auto result = pipeline_.dispatch_click(context);
        if (result.mutated) restyle();
        pipeline_.focus_input_at(context);
        return result;
    }

    void press_space() {
        const auto down =
            pipeline_.handle_key_down(key(Hummingbird::EventType::KeyDown, Hummingbird::Key::Space), kBase);
        if (down.mutated) restyle();
        const auto up = pipeline_.handle_key_up(key(Hummingbird::EventType::KeyUp, Hummingbird::Key::Space));
        if (up.mutated) restyle();
    }

    std::string submit(std::string_view button_id) {
        const auto submission = pipeline_.submit_form_at(at(button_id));
        return submission ? submission->body : std::string("<none>");
    }

    DocumentPipeline& pipeline() { return pipeline_; }

private:
    void restyle() { pipeline_.apply_styles_and_layout(graphics_, viewport_, kBase); }

    Hummingbird::Engine::ResourceStore store_;
    Hummingbird::ResourceProviderPtr provider_;
    DocumentPipeline pipeline_;
    Hummingbird::Test::TestGraphicsContext graphics_;
    Rect viewport_{0, 0, 600, 400};
};

TEST(FormActivationTest, AClickTicksACheckboxInItsStateAndLeavesTheAttributeAlone) {
    Doc doc(R"HTML(<form method="post" action="/a">
      <input type="checkbox" id="plain" name="plain"><span id="plain-mark">a</span>
      <input type="checkbox" id="preset" name="preset" checked><span id="preset-mark">b</span>
      <button id="go">Go</button></form>)HTML");
    EXPECT_FALSE(doc.checked("plain"));
    EXPECT_TRUE(doc.checked("preset"));
    EXPECT_FALSE(doc.styled_checked("plain-mark"));
    EXPECT_TRUE(doc.styled_checked("preset-mark"));
    EXPECT_EQ(doc.submit("go"), "preset=on");

    const auto ticked = doc.click("plain");
    EXPECT_TRUE(ticked.mutated) << "a tick must be reported so the Tab restyles";
    doc.click("preset");

    EXPECT_TRUE(doc.checked("plain"));
    EXPECT_FALSE(doc.id("plain")->has_attribute("checked"));
    EXPECT_TRUE(doc.styled_checked("plain-mark"));
    // Unticked by the user: the attribute (the DEFAULT) stays, the state and
    // everything that reads it say unticked.
    EXPECT_FALSE(doc.checked("preset"));
    EXPECT_TRUE(doc.id("preset")->has_attribute("checked"));
    EXPECT_FALSE(doc.styled_checked("preset-mark"));
    EXPECT_EQ(doc.submit("go"), "plain=on");
}

TEST(FormActivationTest, ItWorksWithoutAScriptEngine) {
    Doc doc(R"HTML(<input type="checkbox" id="box"><span id="mark">a</span>
      <label id="label" for="other">Other</label><input type="checkbox" id="other"><span id="other-mark">b</span>)HTML",
            /*with_script_engine=*/false);
    doc.click("box");
    doc.click("label");
    EXPECT_TRUE(doc.checked("box"));
    EXPECT_TRUE(doc.styled_checked("mark"));
    EXPECT_TRUE(doc.checked("other"));
    EXPECT_TRUE(doc.styled_checked("other-mark"));
}

TEST(FormActivationTest, CheckingARadioUnchecksTheRestOfItsGroupOnly) {
    Doc doc(R"HTML(<form id="f" method="post" action="/a">
      <input type="radio" name="size" value="s" id="s" checked><span id="s-mark">s</span>
      <input type="radio" name="size" value="m" id="m"><span id="m-mark">m</span>
      <input type="radio" name="colour" value="red" id="red" checked><span>red</span>
      <input type="radio" id="nameless-1" checked><span>n1</span>
      <input type="radio" id="nameless-2"><span>n2</span>
      <button id="go">Go</button></form>
      <form method="post" action="/b"><input type="radio" name="size" value="other-form" id="other" checked><span>o</span></form>
      <input type="radio" name="size" value="by-attribute" id="associated" form="f"><span>x</span>)HTML");
    EXPECT_EQ(doc.submit("go"), "size=s&colour=red");

    doc.click("m");
    EXPECT_TRUE(doc.checked("m"));
    EXPECT_FALSE(doc.checked("s"));
    EXPECT_TRUE(doc.id("s")->has_attribute("checked")) << "the default stays in the markup";
    EXPECT_TRUE(doc.styled_checked("m-mark"));
    EXPECT_FALSE(doc.styled_checked("s-mark"));
    // Another name, another form: other groups.
    EXPECT_TRUE(doc.checked("red"));
    EXPECT_TRUE(doc.checked("other"));
    EXPECT_EQ(doc.submit("go"), "size=m&colour=red");

    // A radio without a name is a group of one.
    doc.click("nameless-2");
    EXPECT_TRUE(doc.checked("nameless-1"));
    EXPECT_TRUE(doc.checked("nameless-2"));

    // `form=` puts a radio outside the form element into the form's group.
    doc.click("associated");
    EXPECT_TRUE(doc.checked("associated"));
    EXPECT_FALSE(doc.checked("m"));
    EXPECT_TRUE(doc.checked("other"));
    // Tree order: the associated radio stands after the form in the document.
    EXPECT_EQ(doc.submit("go"), "colour=red&size=by-attribute");

    // Clicking the chosen radio again leaves it chosen, and changes nothing.
    const auto again = doc.click("associated");
    EXPECT_TRUE(doc.checked("associated"));
    EXPECT_FALSE(again.mutated);
}

TEST(FormActivationTest, ALabelActivatesItsControlByForOrByDescent) {
    Doc doc(R"HTML(
      <label id="by-for" for="a">A</label><input type="checkbox" id="a" class="hidden"><span id="a-mark">a</span>
      <label id="wrapping"><span id="wrapped-text">B</span><input type="checkbox" id="b" class="hidden"><input type="checkbox" id="b2" class="hidden"></label>
      <label id="for-wins" for="c">C<input type="checkbox" id="inner" class="hidden"></label><input type="checkbox" id="c" class="hidden">
      <label id="dangling" for="missing">D<input type="checkbox" id="d" class="hidden"></label>
      <label id="not-labelable" for="div">E</label><div id="div">x</div>
      <label id="for-disabled" for="e">F</label><input type="checkbox" id="e" class="hidden" disabled>)HTML");

    doc.click("by-for");
    EXPECT_TRUE(doc.checked("a"));
    EXPECT_TRUE(doc.styled_checked("a-mark"));
    doc.click("by-for");
    EXPECT_FALSE(doc.checked("a"));

    // A click on anything inside the label that is not itself interactive.
    doc.click("wrapped-text");
    EXPECT_TRUE(doc.checked("b")) << "the FIRST labelable descendant";
    EXPECT_FALSE(doc.checked("b2"));

    doc.click("for-wins");
    EXPECT_TRUE(doc.checked("c"));
    EXPECT_FALSE(doc.checked("inner")) << "`for` names the control; the descendant is not it";

    // `for` naming nothing, or something that is not a form control: the
    // label has no control, and its descendant is NOT a fallback.
    doc.click("dangling");
    EXPECT_FALSE(doc.checked("d"));
    doc.click("not-labelable");

    const auto disabled = doc.click("for-disabled");
    EXPECT_FALSE(doc.checked("e"));
    EXPECT_FALSE(disabled.mutated);
}

TEST(FormActivationTest, AControlInsideItsLabelTogglesOnceAndALinkInsideALabelDoesNotToggle) {
    Doc doc(R"HTML(
      <label id="label"><input type="checkbox" id="box"><span id="mark">text</span>
        <a id="link" href="#elsewhere">link</a></label>)HTML");
    // The click lands on the checkbox: it is its own activation target, and
    // the label around it must not toggle it back.
    doc.click("box");
    EXPECT_TRUE(doc.checked("box"));
    // Interactive content inside a label keeps its own behaviour.
    doc.click("link");
    EXPECT_TRUE(doc.checked("box"));
    doc.click("mark");
    EXPECT_FALSE(doc.checked("box"));
}

TEST(FormActivationTest, ADisabledCheckboxDoesNotToggle) {
    Doc doc(R"HTML(<input type="checkbox" id="off" disabled><span>a</span>
      <fieldset disabled><input type="checkbox" id="in-fieldset"><span>b</span></fieldset>)HTML");
    EXPECT_FALSE(doc.click("off").mutated);
    doc.click("in-fieldset");
    EXPECT_FALSE(doc.checked("off"));
    EXPECT_FALSE(doc.checked("in-fieldset"));
}

// A click on `::before`/`::after` content targets the originating element.
// DuckDuckGo's sheet (ddg_challenge_lc.css, verbatim below) covers each
// 100px `overflow:hidden` tile with a transparent, absolutely positioned
// 1000px glyph generated by the LABEL, so most of a tile is that glyph and
// nothing else. The click lands on the tile's far corner, outside the label's
// own box: only the generated content is there. (The first version of this
// test clicked a block label filled by its ::before, and passed without the
// fix because the hit fell through to the label's own box.)
TEST(FormActivationTest, AClickOnALabelsGeneratedContentActivatesTheLabel) {
    Doc doc(R"HTML(<style>
      .anomaly-modal__box{position:relative;width:100px;height:100px;box-sizing:border-box;overflow:hidden;padding:3px}
      .anomaly-modal__box label::before{display:block;content:"█";font-size:1000px;position:absolute;color:rgba(0,0,0,0)}
      </style>
      <div class="anomaly-modal__box" id="tile"><label id="label" for="box">a</label></div>
      <input type="checkbox" id="box" class="hidden"><span id="mark">a</span>)HTML");
    const auto tile = doc.box("tile");
    const auto label = doc.box("label");
    ASSERT_TRUE(tile.has_value());
    ASSERT_TRUE(label.has_value());
    const Point corner{tile->x + tile->width - 5.0f, tile->y + tile->height - 5.0f};
    ASSERT_FALSE(corner.x < label->x + label->width && corner.y < label->y + label->height)
        << "the corner must be outside the label's own box";
    doc.click_at(corner);
    EXPECT_TRUE(doc.checked("box"));
}

// DOM dispatch order: the state flips BEFORE the click event (legacy-pre-
// activation), `input` then `change` follow it, and preventDefault on the
// click puts the old state back and fires neither.
constexpr const char* kRecorder = R"HTML(<div id="log"></div><script>
  var entries = [];
  function note(text) { entries.push(text); document.getElementById('log').setAttribute('data-log', entries.join(' ')); }
  function watch(id) {
    var el = document.getElementById(id);
    ['click', 'input', 'change'].forEach(function (type) {
      el.addEventListener(type, function (e) { note(id + '.' + type + '=' + el.checked); });
    });
  }
</script>)HTML";

TEST(FormActivationTest, EventsFireInOrderAndSeeTheNewState) {
    Doc doc(std::string(kRecorder) + R"HTML(
      <input type="checkbox" id="box"><span>a</span>
      <input type="radio" name="r" id="r1" checked><span>1</span><input type="radio" name="r" id="r2"><span>2</span>
      <script>watch('box'); watch('r1'); watch('r2');</script>)HTML");
    doc.click("box");
    EXPECT_EQ(doc.log(), "box.click=true box.input=true box.change=true");
    doc.click("r2");
    EXPECT_EQ(doc.log(), "box.click=true box.input=true box.change=true r2.click=true r2.input=true r2.change=true");
    // The chosen radio again: a click, and nothing changed.
    doc.click("r2");
    EXPECT_EQ(doc.log(),
              "box.click=true box.input=true box.change=true r2.click=true r2.input=true r2.change=true"
              " r2.click=true");
}

TEST(FormActivationTest, PreventDefaultOnTheClickRestoresTheState) {
    Doc doc(std::string(kRecorder) + R"HTML(
      <input type="checkbox" id="box"><span id="box-mark">a</span>
      <input type="checkbox" id="preset" checked><span>b</span>
      <input type="radio" name="r" id="r1" checked><span>1</span><input type="radio" name="r" id="r2"><span>2</span>
      <input type="radio" name="lonely" id="lonely"><span>3</span>
      <script>watch('box'); watch('r2');
        ['box', 'preset', 'r2', 'lonely'].forEach(function (id) {
          document.getElementById(id).addEventListener('click', function (e) { e.preventDefault(); });
        });</script>)HTML");
    const auto result = doc.click("box");
    EXPECT_TRUE(result.default_prevented);
    // The listener saw it ticked; afterwards it is as before, and no
    // `input`/`change` was fired.
    EXPECT_EQ(doc.log(), "box.click=true");
    EXPECT_FALSE(doc.checked("box"));
    EXPECT_FALSE(doc.styled_checked("box-mark"));

    doc.click("preset");
    EXPECT_TRUE(doc.checked("preset"));

    doc.click("r2");
    EXPECT_EQ(doc.log(), "box.click=true r2.click=true");
    EXPECT_FALSE(doc.checked("r2"));
    EXPECT_TRUE(doc.checked("r1")) << "the previously chosen radio is chosen again";

    // A group with nothing chosen goes back to nothing chosen.
    doc.click("lonely");
    EXPECT_FALSE(doc.checked("lonely"));
}

TEST(FormActivationTest, ALabelClickDispatchesAClickAtItsControl) {
    Doc doc(std::string(kRecorder) + R"HTML(
      <label id="label" for="box">L</label><input type="checkbox" id="box" class="hidden">
      <label id="blocked" for="other">M</label><input type="checkbox" id="other" class="hidden">
      <script>watch('box');
        document.getElementById('label').addEventListener('click', function () { note('label.click'); });
        document.getElementById('blocked').addEventListener('click', function (e) { e.preventDefault(); });
      </script>)HTML");
    doc.click("label");
    EXPECT_EQ(doc.log(), "label.click box.click=true box.input=true box.change=true");
    // Cancelling the click on the LABEL: its control is never clicked.
    doc.click("blocked");
    EXPECT_FALSE(doc.checked("other"));
}

TEST(FormActivationTest, TheScriptCheckedPropertyIsTheStateAndNotTheAttribute) {
    Doc doc(std::string(kRecorder) + R"HTML(
      <input type="checkbox" id="box"><span id="box-mark">a</span>
      <input type="checkbox" id="preset" checked><span id="preset-mark">b</span>
      <input type="checkbox" id="by-attribute"><span>c</span>
      <input type="radio" name="r" id="r1" checked><span>1</span><input type="radio" name="r" id="r2"><span>2</span>
      <script>
        var box = document.getElementById('box'), preset = document.getElementById('preset');
        box.checked = true;
        preset.checked = false;
        document.getElementById('by-attribute').setAttribute('checked', '');
        document.getElementById('r2').checked = true;
        note('box=' + box.checked + '/' + (box.getAttribute('checked') !== null));
        note('preset=' + preset.checked + '/' + (preset.getAttribute('checked') !== null));
        note('by-attribute=' + document.getElementById('by-attribute').checked);
        note('r1=' + document.getElementById('r1').checked);
        // Once dirty, the attribute no longer decides.
        box.removeAttribute('checked'); preset.setAttribute('checked', '');
        note('after=' + box.checked + '/' + preset.checked);
      </script>)HTML");
    EXPECT_EQ(doc.log(), "box=true/false preset=false/true by-attribute=true r1=false after=true/false");
    EXPECT_TRUE(doc.styled_checked("box-mark"));
    EXPECT_FALSE(doc.styled_checked("preset-mark"));
}

TEST(FormActivationTest, SpaceTogglesTheFocusedCheckboxAndChoosesTheFocusedRadio) {
    Doc doc(std::string(kRecorder) + R"HTML(
      <input type="checkbox" id="box"><span id="mark">a</span>
      <input type="radio" name="r" id="r1" checked><span>1</span><input type="radio" name="r" id="r2"><span>2</span>
      <script>watch('box');</script>)HTML");
    // A click ticks it and gives it the focus.
    doc.click("box");
    ASSERT_TRUE(doc.checked("box"));
    ASSERT_TRUE(doc.pipeline().has_focused_input());

    doc.press_space();
    EXPECT_FALSE(doc.checked("box"));
    EXPECT_FALSE(doc.styled_checked("mark"));
    doc.press_space();
    EXPECT_TRUE(doc.checked("box"));
    // Space is a click on the control: the same three events each time.
    EXPECT_EQ(doc.log(),
              "box.click=true box.input=true box.change=true"
              " box.click=false box.input=false box.change=false"
              " box.click=true box.input=true box.change=true");

    // Typed text is not for a checkbox.
    doc.pipeline().handle_text_input(" x");
    EXPECT_EQ(doc.id("box")->find_attribute("value"), nullptr);

    doc.click("r2");
    ASSERT_TRUE(doc.checked("r2"));
    doc.press_space();
    EXPECT_TRUE(doc.checked("r2")) << "Space on the chosen radio leaves it chosen";
    EXPECT_FALSE(doc.checked("r1"));
}

TEST(FormActivationTest, ACancelledKeydownDoesNotToggle) {
    Doc doc(R"HTML(<input type="checkbox" id="box"><span>a</span>
      <script>document.getElementById('box').addEventListener('keydown', function (e) { e.preventDefault(); });</script>)HTML");
    doc.click("box");
    ASSERT_TRUE(doc.checked("box"));
    doc.press_space();
    EXPECT_TRUE(doc.checked("box"));
}

// A click on a label is a click on its control for the two things the app
// asks the document after a press: what to focus, and what to submit.
TEST(FormActivationTest, ALabelFocusesItsTextFieldAndSubmitsItsButton) {
    Doc doc(R"HTML(<form method="post" action="/a">
      <label id="name-label" for="name">Name</label><input id="name" name="name">
      <label id="go-label" for="go">Send</label><button id="go" name="how" value="label">Go</button>
      <label id="plain-label" for="plain">Not a submit</label><button id="plain" type="button">No</button>
    </form>)HTML");
    doc.click("name-label");
    ASSERT_TRUE(doc.pipeline().has_focused_input());
    doc.pipeline().handle_text_input("Ada");
    EXPECT_EQ(*doc.id("name")->find_attribute("value"), "Ada");

    EXPECT_EQ(doc.submit("go-label"), "name=Ada&how=label");
    EXPECT_EQ(doc.submit("plain-label"), "<none>");
}

// Enter on a focused checkbox is implicit submission, as on a text field.
TEST(FormActivationTest, EnterOnAFocusedCheckboxSubmitsItsForm) {
    Doc doc(R"HTML(<form method="post" action="/a"><input type="checkbox" id="box" name="box"><span>a</span>
      <button name="go" value="1">Go</button></form>)HTML");
    doc.click("box");
    const auto result =
        doc.pipeline().handle_key_down(key(Hummingbird::EventType::KeyDown, Hummingbird::Key::Enter), kBase);
    ASSERT_TRUE(result.submitted_form.has_value());
    EXPECT_EQ(result.submitted_form->body, "box=on&go=1");
}
}  // namespace
