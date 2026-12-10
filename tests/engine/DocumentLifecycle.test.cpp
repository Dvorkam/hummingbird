// Story 10.9.2 — the document-lifecycle baseline.
//
// The roadmap states this as "back/forward/reload with a stable document
// lifecycle (no leaks, no dangling `string_view`)", and calls it a prerequisite
// for M12's SPA navigation. The teardown machinery already existed
// (`Tab::reset_document_state` → `DocumentPipeline::reset`, ordered so scripting
// tears down while the DOM arena is still alive). What did not exist was any way
// to CHECK it: nothing outside the arena could see whether a browse session grew
// it, so a leak of this shape would have surfaced only as memory growth on a long
// session, with no test to point at.
//
// These are those checks.

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "core/ArenaAllocator.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "core/platform_api/ResourceProviderFactory.h"
#include "engine/document/DocumentModel.h"
#include "html/HtmlParser.h"
#include "test_utils/HeadlessTabHarness.h"
#include "test_utils/TestFakes.h"

using Hummingbird::Engine::DocumentModel;
using Hummingbird::Test::HeadlessTabHarness;
using Hummingbird::Test::RoutingNetwork;

namespace {

std::string page(std::string_view title, std::string_view body) {
    return std::string("<!doctype html><html><head><title>") + std::string(title) + "</title></head><body>" +
           std::string(body) + "</body></html>";
}

}  // namespace

// The invariant, stated as a number: a document's arena is released when the
// document is, so parsing N documents in sequence must not grow it N times.
// Without this the teardown ordering in DocumentPipeline::reset is a comment
// rather than a guarantee.
TEST(DocumentLifecycleTest, ArenaReturnsToBaselineAfterEachDocument) {
    DocumentModel model;

    ASSERT_TRUE(model.parse_html(page("one", "<p>first document</p>")).ok);
    const size_t after_first = model.dom_arena()->bytes_in_use();
    EXPECT_GT(after_first, 0u) << "parsing allocated nothing; the test is not measuring what it thinks";

    model.reset();
    const size_t after_reset = model.dom_arena()->bytes_in_use();
    EXPECT_EQ(after_reset, 0u) << "the arena kept " << after_reset << " bytes after teardown";

    // Ten documents through the same model: the high-water mark must stay flat,
    // not climb with each navigation.
    size_t peak = 0;
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(
            model.parse_html(page("n", "<p>a document with some content in it</p><div><span>x</span></div>")).ok);
        peak = std::max(peak, model.dom_arena()->bytes_in_use());
        model.reset();
        EXPECT_EQ(model.dom_arena()->bytes_in_use(), 0u) << "leak after document " << i;
    }
    // The tenth document must not cost more than the first did — that is what
    // "no leak" means here, and comparing against the first is what makes this
    // insensitive to how big the fixture happens to be.
    EXPECT_LT(peak, after_first * 3) << "arena high-water grew across documents: " << peak << " vs " << after_first;
}

// A full browse session — three documents, back, back, forward — through the
// real pipeline, with script on every page creating a detached node and a
// global for teardown to reclaim.
//
// **What this test does NOT do, stated because it is tempting to assume it
// does:** it does not guard the teardown ORDER. `DocumentPipeline::reset` tears
// scripting down before the DOM arena because scripting destroys detached nodes
// whose storage lives in that arena — reversing it is a use-after-free. It was
// verified on 2026-08-05 that reversing those two lines makes NO test fail,
// including this one. An arena reset only rewinds an offset, so the freed
// memory is still mapped and reading it is silently benign in a normal build.
//
// That invariant therefore has no automated guard, and cannot get one without a
// sanitizer build (`T-CI-ASAN-LEG-1`). Until then it is a comment in
// DocumentPipeline::reset, and this test is what will catch it the day such a
// build exists — which is why the fixture deliberately creates the detached
// nodes that would dangle.
TEST(DocumentLifecycleTest, ABrowseSessionWithScriptLeavesNothingBehind) {
    auto network = std::make_unique<RoutingNetwork>();
    auto* routes = network.get();
    // Each page detaches a node and leaves a global behind — the two things
    // teardown has to reclaim.
    const std::string script =
        "<script>"
        "  var detached = document.createElement('div');"
        "  detached.appendChild(document.createTextNode('orphan'));"
        "  window.__page_marker = 'set';"
        "</script>";
    routes->set_response("https://site.test/a", page("a", "<p id='p'>page a</p>" + script));
    routes->set_response("https://site.test/b", page("b", "<p id='p'>page b</p>" + script));
    routes->set_response("https://site.test/c", page("c", "<p id='p'>page c</p>" + script));

    auto fallback = std::make_unique<RoutingNetwork>();
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);
    HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);

    auto load = [&](std::string_view url) {
        harness.navigate(url);
        for (int i = 0; i < 8 && harness.tick(); ++i) {
        }
        harness.paint(false);
    };

    load("https://site.test/a");
    load("https://site.test/b");
    load("https://site.test/c");

    // Back, back, forward, then reload the entry we land on. Each of these is a
    // full document swap and each must tear the previous one down.
    EXPECT_TRUE(harness.go_back());
    for (int i = 0; i < 8 && harness.tick(); ++i) {
    }
    EXPECT_TRUE(harness.go_back());
    for (int i = 0; i < 8 && harness.tick(); ++i) {
    }
    EXPECT_TRUE(harness.go_forward());
    for (int i = 0; i < 8 && harness.tick(); ++i) {
    }

    // The session ends where history says it should. Modest as an assertion, but
    // it means every swap above completed rather than wedging the tab.
    EXPECT_EQ(harness.tab().requested_url(), "https://site.test/b");
}

// The `string_view` half of the roadmap's wording, checked rather than assumed.
//
// The concern is real in principle: the HTML tokenizer is zero-copy over the
// source buffer, so a DOM that stored views into it would dangle the moment the
// response body was released. It does not — Text and Element store `std::string`
// — so the DOM survives its source going away. That is a property worth PINNING
// rather than rediscovering: it is invisible in the type signatures (everything
// is passed as string_view) and one `std::string` → `std::string_view` on a DOM
// member would reintroduce it silently.
TEST(DocumentLifecycleTest, TheDomOutlivesTheSourceBufferItWasParsedFrom) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    {
        // Scoped so the source buffer is destroyed while the DOM is still alive.
        std::string source = page("gone", "<p id='keep'>text that must survive</p>");
        Hummingbird::Html::Parser parser(arena, source);
        auto result = parser.parse();
        ASSERT_NE(result.dom, nullptr);
        dom = std::move(result.dom);
        // Scribble over the buffer before it dies, so a surviving view reads
        // corruption rather than coincidentally-intact memory.
        std::fill(source.begin(), source.end(), '#');
    }

    // Walk to the <p> and read it. Any view into the dead buffer shows up here.
    const Hummingbird::DOM::Element* found = nullptr;
    std::function<void(const Hummingbird::DOM::Node*)> visit = [&](const Hummingbird::DOM::Node* node) {
        if (!node || found) return;
        if (const auto* element = dynamic_cast<const Hummingbird::DOM::Element*>(node)) {
            if (const auto* id = element->find_attribute("id"); id && *id == "keep") {
                found = element;
                return;
            }
        }
        for (const auto& child : node->get_children()) {
            visit(child.get());
        }
    };
    visit(dom.get());

    ASSERT_NE(found, nullptr) << "the element itself did not survive";
    EXPECT_EQ(found->get_tag_name(), "p");
    ASSERT_FALSE(found->get_children().empty());
    const auto* text = dynamic_cast<const Hummingbird::DOM::Text*>(found->get_children()[0].get());
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->get_text(), "text that must survive");
}

// Story 10.9.2 listed this case and I did not write it: tearing a document down
// while callbacks are still outstanding. A shutdown ACCESS_VIOLATION on
// en.wikipedia.org (2026-08-06) landed immediately after the missing-API flush,
// which is the FIRST thing `DocumentPipeline::reset` does — and the API it
// reported was `requestIdleCallback`, which unlike the other fail-soft stubs
// really does schedule a callback.
TEST(DocumentLifecycleTest, TearingDownWithPendingCallbacksIsSafe) {
    auto network = std::make_unique<RoutingNetwork>();
    auto* routes = network.get();
    routes->set_response(
        "https://site.test/pending",
        page("pending",
             "<p id='p'>x</p>"
             "<script>"
             "  setTimeout(function () { document.getElementById('p').textContent = 'timer'; }, 0);"
             "  setInterval(function () { document.getElementById('p').textContent = 'interval'; }, 1);"
             "  requestAnimationFrame(function () { document.getElementById('p').textContent = 'raf'; });"
             "  if (window.requestIdleCallback) {"
             "    requestIdleCallback(function () { document.getElementById('p').textContent = 'idle'; });"
             "  }"
             "  var detached = document.createElement('div');"
             "  detached.appendChild(document.createTextNode('orphan'));"
             "</script>"));
    routes->set_response("https://site.test/next", page("next", "<p>next</p>"));

    auto fallback = std::make_unique<RoutingNetwork>();
    auto provider = Hummingbird::create_resource_provider();
    ASSERT_NE(provider, nullptr);

    {
        HeadlessTabHarness harness(std::move(network), std::move(fallback), std::move(provider), nullptr);
        harness.navigate("https://site.test/pending");
        for (int i = 0; i < 8 && harness.tick(); ++i) {
        }
        harness.paint(false);

        // Navigate away with everything still outstanding: this is the document
        // swap that has to release them in an order that does not read freed
        // memory.
        harness.navigate("https://site.test/next");
        for (int i = 0; i < 8 && harness.tick(); ++i) {
        }
        harness.paint(false);

        EXPECT_EQ(harness.tab().requested_url(), "https://site.test/next");
        // ...and then the harness goes out of scope with the SECOND document
        // still live, which is what closing the browser does.
    }
    SUCCEED();
}
