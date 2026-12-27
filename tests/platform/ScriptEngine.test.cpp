#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/ArenaAllocator.h"
#include "core/dom/DomDepthLimit.h"
#include "core/dom/Element.h"
#include "core/dom/Text.h"
#include "core/platform_api/ScriptEngineFactory.h"
#include "core/platform_api/ScriptFetch.h"
#include "core/utils/Url.h"
#include "engine/script/DocumentScriptHost.h"
#include "html/HtmlParser.h"
#include "layout/RenderObject.h"
#include "layout/TreeBuilder.h"
#include "style/compute/StyleEngine.h"
#include "style/parser/CssParser.h"
#include "test_utils/TestGraphicsContext.h"

TEST(ScriptEngineTest, EvalSucceedsInQuickJsEngine) {
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    auto result = engine->eval("1 + 1", "inline");
    EXPECT_TRUE(result.ok);
    EXPECT_TRUE(result.error.empty());
}

// QuickJS's default 1 MiB recursion budget is the whole of a Windows thread's
// default stack, so this one line used to kill the process with
// STATUS_STACK_OVERFLOW before QuickJS's own check could fire. It must be an
// ordinary, catchable RangeError that leaves the engine usable.
TEST(ScriptEngineTest, UnboundedRecursionThrowsRangeErrorInsteadOfOverflowingTheStack) {
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    auto uncaught = engine->eval("function f(n) { return f(n + 1) + 1; } f(0);", "inline");
    EXPECT_FALSE(uncaught.ok);
    EXPECT_NE(uncaught.error.find("RangeError"), std::string::npos) << uncaught.error.substr(0, 200);

    // Catchable, and modest real recursion still works afterwards.
    auto caught = engine->eval(
        "var depth = 0; function g() { depth++; g(); }"
        "try { g(); } catch (e) { if (!(e instanceof RangeError)) throw e; }"
        "if (depth < 32) throw new Error('recursion budget too small: ' + depth);"
        "function sum(n) { return n === 0 ? 0 : n + sum(n - 1); }"
        "if (sum(30) !== 465) throw new Error('bounded recursion broke');",
        "inline");
    EXPECT_TRUE(caught.ok) << caught.error;
}

TEST(ScriptEngineTest, EvalReportsErrors) {
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);

    auto result = engine->eval("function {", "inline");
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}

TEST(ScriptEngineTest, EvalMutatesDomThroughBindings) {
    Hummingbird::Core::ArenaAllocator arena(1024, 1);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto target = Hummingbird::DOM::Element::create(arena, "span");
    target->set_attribute("id", "target");
    target->append_child(Hummingbird::DOM::Text::create(arena, "Hello"));
    root->append_child(std::move(target));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "const target = document.getElementById('target');"
        "if (target) {"
        "  target.textContent = 'Updated';"
        "  target.setAttribute('data-js', 'ok');"
        "}",
        "inline");
    EXPECT_TRUE(result.ok);
    EXPECT_TRUE(result.error.empty());

    auto* found = host.get_element_by_id("target");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(host.get_text_content(found), "Updated");
    const auto* attr = found->find_attribute("data-js");
    ASSERT_NE(attr, nullptr);
    EXPECT_EQ(*attr, "ok");
    EXPECT_TRUE(host.consume_mutations());
    EXPECT_FALSE(host.consume_mutations());
}

TEST(ScriptEngineTest, BuildsListFromScratchThroughBindings) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto container = Hummingbird::DOM::Element::create(arena, "ul");
    container->set_attribute("id", "list");
    root->append_child(std::move(container));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // JS builds three <li> children, then removes the middle one.
    auto result = engine->eval(
        "var list = document.getElementById('list');"
        "for (var i = 0; i < 3; i++) {"
        "  var li = document.createElement('li');"
        "  li.appendChild(document.createTextNode('item' + i));"
        "  list.appendChild(li);"
        "}"
        "list.removeChild(list.children[1]);",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    auto* list = host.get_element_by_id("list");
    ASSERT_NE(list, nullptr);
    auto kids = host.child_elements(list);
    ASSERT_EQ(kids.size(), 2u);
    EXPECT_EQ(host.get_text_content(kids[0]), "item0");
    EXPECT_EQ(host.get_text_content(kids[1]), "item2");
    EXPECT_TRUE(host.consume_mutations());
}

TEST(ScriptEngineTest, DepthLimitRejectsPublicAppendWithoutLosingTheNode) {
    Hummingbird::Core::ArenaAllocator arena(1 << 18, 16);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    root->set_attribute("id", "root");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const std::string script =
        "var root = document.getElementById('root');"
        "var cursor = root;"
        "for (var i = 1; i < " +
        std::to_string(Hummingbird::DOM::kMaxDomDepth) +
        "; ++i) { var child = document.createElement('div');"
        "  if (cursor.appendChild(child) !== child) throw new Error('boundary'); cursor = child; }"
        "var extra = document.createElement('span');"
        "if (cursor.appendChild(extra) != null) throw new Error('limit');"
        "if (extra.parentNode !== null) throw new Error('ownership');"
        "if (root.appendChild(extra) !== extra) throw new Error('reusable');";
    const auto result = engine->eval(script, "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(host.parent_node(root->last_child()), root.get());
}

TEST(ScriptEngineTest, ClassListDatasetAndAttributesThroughBindings) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto item = Hummingbird::DOM::Element::create(arena, "li");
    item->set_attribute("id", "item");
    item->set_attribute("class", "todo");
    root->append_child(std::move(item));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "var el = document.getElementById('item');"
        "var had = el.classList.contains('todo');"
        "el.classList.add('active');"
        "el.classList.toggle('completed');"
        "el.classList.remove('todo');"
        "el.dataset.id = '7';"
        "el.dataset.userName = 'kate';"
        "el.setAttribute('title', 'hi');"
        "var readback = el.dataset.id + '/' + el.getAttribute('title') + '/' + el.className +"
        "  '/' + had + '/' + el.classList.contains('completed');"
        "el.removeAttribute('title');"
        "readback;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    auto* el = host.get_element_by_id("item");
    ASSERT_NE(el, nullptr);
    // classList mutations rewrote the class attribute (todo removed, others added).
    EXPECT_EQ(host.get_attribute(el, "class"), "active completed");
    // dataset round-tripped through data-* attributes with camelCase mapping.
    EXPECT_EQ(host.get_attribute(el, "data-id"), "7");
    EXPECT_EQ(host.get_attribute(el, "data-user-name"), "kate");
    // removeAttribute took effect.
    EXPECT_FALSE(host.has_attribute(el, "title"));
    EXPECT_TRUE(host.consume_mutations());
}

// The seven tree-navigation getters share one body and select with `magic`
// (10.10.7). That collapse is only safe if each enumerator is wired to the
// property it claims, and four of the seven had NO test at all when it was
// made — a transposed pair would have shipped silently and been found by a page.
//
// The fixture puts a text node BETWEEN every element for one reason: without
// them `nextSibling` and `nextElementSibling` return the same node, and a test
// that cannot tell two bindings apart does not cover either of them. Here every
// one of the seven has a distinct correct answer.
TEST(ScriptEngineTest, TreeNavigationGettersEachResolveTheirOwnRelation) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    root->set_attribute("id", "root");

    const auto add_para = [&](const char* id) {
        auto para = Hummingbird::DOM::Element::create(arena, "p");
        para->set_attribute("id", id);
        root->append_child(std::move(para));
    };
    root->append_child(Hummingbird::DOM::Text::create(arena, "lead"));
    add_para("a");
    root->append_child(Hummingbird::DOM::Text::create(arena, "mid"));
    add_para("b");
    root->append_child(Hummingbird::DOM::Text::create(arena, "tail"));
    add_para("c");

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // `nodeType` distinguishes a text node (3) from an element (1), which is how
    // the sibling-vs-element-sibling pairs are told apart.
    auto result = engine->eval(
        "var b = document.getElementById('b');"
        "var root = document.getElementById('root');"
        "var name = function (n) { return n === null ? 'null' : (n.nodeType === 3 ? 'text' : n.id); };"
        "root.setAttribute('data-result', ["
        "  'parent=' + name(b.parentNode),"
        "  'first=' + name(root.firstChild),"
        "  'last=' + name(root.lastChild),"
        "  'next=' + name(b.nextSibling),"
        "  'prev=' + name(b.previousSibling),"
        "  'nextEl=' + name(b.nextElementSibling),"
        "  'prevEl=' + name(b.previousElementSibling),"
        "  'childNodes=' + root.childNodes.length,"
        "  'children=' + root.children.length"
        "].join(' '));",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    auto* found = host.get_element_by_id("root");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(host.get_attribute(found, "data-result"),
              "parent=root "
              "first=text "
              "last=c "
              "next=text "
              "prev=text "
              "nextEl=c "
              "prevEl=a "
              // Six children counting the three text nodes, three counting only
              // elements — the pair that catches a ChildNodes/Children swap.
              "childNodes=6 "
              "children=3");
}

// The element-sibling getters must stop at the edges rather than wrapping or
// returning the adjacent text node.
TEST(ScriptEngineTest, ElementSiblingGettersReturnNullAtTheEdges) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    root->set_attribute("id", "root");
    auto only = Hummingbird::DOM::Element::create(arena, "p");
    only->set_attribute("id", "only");
    root->append_child(Hummingbird::DOM::Text::create(arena, "before"));
    root->append_child(std::move(only));
    root->append_child(Hummingbird::DOM::Text::create(arena, "after"));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "var only = document.getElementById('only');"
        "document.getElementById('root').setAttribute('data-result',"
        "  (only.nextElementSibling === null) + '/' + (only.previousElementSibling === null) + '/' +"
        "  (only.nextSibling === null) + '/' + (only.previousSibling === null));",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    auto* found = host.get_element_by_id("root");
    ASSERT_NE(found, nullptr);
    // No element neighbours, but the text nodes on both sides are still there.
    EXPECT_EQ(host.get_attribute(found, "data-result"), "true/true/false/false");
}

TEST(ScriptEngineTest, FormControlSurfaceThroughBindings) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "form");
    auto field = Hummingbird::DOM::Element::create(arena, "input");
    field->set_attribute("id", "field");
    root->append_child(std::move(field));
    auto box = Hummingbird::DOM::Element::create(arena, "input");
    box->set_attribute("id", "box");
    box->set_attribute("type", "checkbox");
    root->append_child(std::move(box));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var f = document.getElementById('field');"
        "check('empty', f.value === '');"
        "f.value = 'typed';"
        "check('value', f.value === 'typed');"
        "var b = document.getElementById('box');"
        "check('unchecked', b.checked === false);"
        "b.checked = true;"
        "check('checked', b.checked === true);"
        "f.disabled = true;"
        "check('disabled', f.disabled === true);"
        "f.focus();"  // no-throw smoke
        "f.blur();"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;

    EXPECT_EQ(host.get_value(host.get_element_by_id("field")), "typed");
    EXPECT_TRUE(host.get_checked(host.get_element_by_id("box")));
}

TEST(ScriptEngineTest, InnerHtmlThroughBindings) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto ul = Hummingbird::DOM::Element::create(arena, "ul");
    ul->set_attribute("id", "list");
    root->append_child(std::move(ul));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "var l = document.getElementById('list');"
        "l.innerHTML = '<li>a</li><li class=\"done\">b</li>';"
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "check('count', l.children.length === 2);"
        "check('class', l.children[1].className === 'done');"
        "check('query', l.querySelector('.done').textContent === 'b');"
        "check('serialize', l.innerHTML.indexOf('<li class=\"done\">b</li>') >= 0);"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;

    auto* list = host.get_element_by_id("list");
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(host.child_elements(list).size(), 2u);
    EXPECT_TRUE(host.consume_mutations());
}

TEST(ScriptEngineTest, SelectorQueriesThroughBindings) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto ul = Hummingbird::DOM::Element::create(arena, "ul");
    ul->set_attribute("id", "list");
    for (int i = 0; i < 3; ++i) {
        auto li = Hummingbird::DOM::Element::create(arena, "li");
        li->set_attribute("class", i == 1 ? "item active" : "item");
        li->append_child(Hummingbird::DOM::Text::create(arena, i == 1 ? "mid" : "x"));
        ul->append_child(std::move(li));
    }
    root->append_child(std::move(ul));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "var list = document.getElementById('list');"
        "function check(name, cond) { if (!cond) throw new Error('failed: ' + name); }"
        "check('qsa count', document.querySelectorAll('li.item').length === 3);"
        "var active = document.querySelector('.active');"
        "check('qs text', active.textContent === 'mid');"
        "check('byClass', list.getElementsByClassName('item').length === 3);"
        "check('byTag', document.getElementsByTagName('li').length === 3);"
        "check('scoped', list.querySelectorAll('li').length === 3);"
        "check('matches', active.matches('li.active'));"
        "check('closest', active.closest('#list') === list);"
        "check('identity', active === document.querySelector('.active'));"
        "check('miss', document.querySelector('.nope') === null);"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

TEST(ScriptEngineTest, EventListenerAddRemoveDedupeAndDispatch) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto el = Hummingbird::DOM::Element::create(arena, "button");
    el->set_attribute("id", "x");
    root->append_child(std::move(el));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var el = document.getElementById('x');"
        "globalThis.c = 0;"
        "function h() { globalThis.c++; }"
        // Duplicate (type, callback, capture) registration is ignored -> fires once.
        "el.addEventListener('t', h);"
        "el.addEventListener('t', h);"
        "el.dispatchEvent('t');"
        "check('dedupe', globalThis.c === 1);"
        // removeEventListener stops it.
        "el.removeEventListener('t', h);"
        "el.dispatchEvent('t');"
        "check('removed', globalThis.c === 1);"
        // Capture flag is part of the listener identity.
        "globalThis.cc = 0;"
        "function hc() { globalThis.cc++; }"
        "el.addEventListener('c', hc, true);"
        "el.removeEventListener('c', hc);"  // capture mismatch: not removed
        "el.dispatchEvent('c');"
        "check('capture-keep', globalThis.cc === 1);"
        "el.removeEventListener('c', hc, true);"  // now removed
        "el.dispatchEvent('c');"
        "check('capture-remove', globalThis.cc === 1);"
        // The handler sees the event fields and correct this/target.
        "var seen = null;"
        "el.addEventListener('e', function(evt) {"
        "  seen = (evt.type === 'e') && (evt.target === el) && (evt.currentTarget === el) && (this === el);"
        "});"
        "el.dispatchEvent('e');"
        "check('event-fields', seen === true);"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

TEST(ScriptEngineTest, EventObjectPreventDefaultAndStopImmediate) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto el = Hummingbird::DOM::Element::create(arena, "button");
    el->set_attribute("id", "x");
    root->append_child(std::move(el));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var el = document.getElementById('x');"
        // dispatchEvent returns true when nothing cancels.
        "el.addEventListener('a', function(e) {});"
        "check('not-canceled', el.dispatchEvent('a') === true);"
        // preventDefault -> defaultPrevented + dispatchEvent returns false.
        "el.addEventListener('b', function(e) {"
        "  check('type', e.type === 'b');"
        "  check('target', e.target === el);"
        "  check('currentTarget', e.currentTarget === el);"
        "  check('not-prevented-yet', e.defaultPrevented === false);"
        "  e.preventDefault();"
        "  check('prevented', e.defaultPrevented === true);"
        "});"
        "check('canceled', el.dispatchEvent('b') === false);"
        // stopImmediatePropagation halts the remaining listeners on this node.
        "globalThis.n = 0;"
        "el.addEventListener('c', function(e) { globalThis.n++; e.stopImmediatePropagation(); });"
        "el.addEventListener('c', function(e) { globalThis.n++; });"
        "el.dispatchEvent('c');"
        "check('immediate-stop', globalThis.n === 1);"
        // Keyboard fields flow from the init object (ahead of 7.2.4 routing).
        "var seenKey = null;"
        "el.addEventListener('keydown', function(e) { seenKey = e.key + '/' + e.code; });"
        "el.dispatchEvent({ type: 'keydown', key: 'Enter', code: 'Enter' });"
        "check('key', seenKey === 'Enter/Enter');"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

TEST(ScriptEngineTest, CaptureTargetBubblePropagationOrder) {
    // root > gp > p > child
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto gp = Hummingbird::DOM::Element::create(arena, "div");
    gp->set_attribute("id", "gp");
    auto p = Hummingbird::DOM::Element::create(arena, "div");
    p->set_attribute("id", "p");
    auto child = Hummingbird::DOM::Element::create(arena, "div");
    child->set_attribute("id", "child");
    p->append_child(std::move(child));
    gp->append_child(std::move(p));
    root->append_child(std::move(gp));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "globalThis.log = [];"
        "function on(id, tag, capture) {"
        "  document.getElementById(id).addEventListener('x', function() { globalThis.log.push(tag); }, capture);"
        "}"
        "on('gp', 'gp-cap', true);  on('gp', 'gp-bub', false);"
        "on('p',  'p-cap',  true);  on('p',  'p-bub',  false);"
        "on('child', 'c-cap', true); on('child', 'c-bub', false);"
        "window.addEventListener('x', function(e) {"
        "  globalThis.log.push('win-cap');"
        "  globalThis.winCapture = e.target === document.getElementById('child') &&"
        "    e.currentTarget === window && e.eventPhase === 1;"
        "}, true);"
        "window.addEventListener('x', function(e) {"
        "  globalThis.log.push('win-bub');"
        "  globalThis.winBubble = e.target === document.getElementById('child') &&"
        "    e.currentTarget === window && e.eventPhase === 3;"
        "});"
        // document catches the bubbling event too (delegation).
        "document.addEventListener('x', function(e) {"
        "  globalThis.log.push('doc-bub');"
        "  globalThis.docTarget = (e.target === document.getElementById('child'));"
        "  globalThis.docCurrent = (e.currentTarget === document);"
        "});"
        "document.getElementById('child').dispatchEvent({ type: 'x', bubbles: true });"
        "check('order', globalThis.log.join(',') === 'win-cap,gp-cap,p-cap,c-cap,c-bub,p-bub,gp-bub,doc-bub,win-bub');"
        "check('doc-target', globalThis.docTarget === true);"
        "check('doc-current', globalThis.docCurrent === true);"
        "check('window-phases', globalThis.winCapture && globalThis.winBubble);"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

TEST(ScriptEngineTest, StopPropagationAndNonBubblingEvents) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto parent = Hummingbird::DOM::Element::create(arena, "div");
    parent->set_attribute("id", "p");
    auto child = Hummingbird::DOM::Element::create(arena, "div");
    child->set_attribute("id", "c");
    parent->append_child(std::move(child));
    root->append_child(std::move(parent));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var c = document.getElementById('c');"
        "var p = document.getElementById('p');"
        // stopPropagation in the child's bubble handler prevents the parent's.
        "globalThis.reached = [];"
        "c.addEventListener('e', function(ev) { globalThis.reached.push('c'); ev.stopPropagation(); });"
        "p.addEventListener('e', function(ev) { globalThis.reached.push('p'); });"
        "c.dispatchEvent({ type: 'e', bubbles: true });"
        "check('stopped', globalThis.reached.join(',') === 'c');"
        // A non-bubbling event never reaches the parent's bubble listener.
        "globalThis.reached2 = [];"
        "c.addEventListener('n', function() { globalThis.reached2.push('c'); });"
        "p.addEventListener('n', function() { globalThis.reached2.push('p'); });"
        "c.dispatchEvent('n');"  // bubbles defaults to false
        "check('non-bubbling', globalThis.reached2.join(',') === 'c');"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

TEST(ScriptEngineTest, LocationHashAndHashchange) {
    Hummingbird::Core::ArenaAllocator arena(1024, 1);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/todo#/all");

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "check('href', location.href === 'https://example.dev/todo#/all');"
        "check('hash', location.hash === '#/all');"
        "check('window.location', window.location === location);"
        "globalThis.log = [];"
        "window.addEventListener('hashchange', function(e) {"
        "  globalThis.log.push(location.hash + '|' + e.oldURL + '|' + e.newURL);"
        "});"
        // Assigning location.hash fires hashchange, no reload.
        "location.hash = '#/active';"
        "check('href2', location.href === 'https://example.dev/todo#/active');"
        "check('fired', globalThis.log.length === 1);"
        "check('detail', globalThis.log[0] ==="
        "  '#/active|https://example.dev/todo#/all|https://example.dev/todo#/active');"
        // A no-op assignment (same hash) does not re-fire.
        "location.hash = '#/active';"
        "check('no-refire', globalThis.log.length === 1);"
        // Bare 'x' normalizes to '#x'.
        "location.hash = 'plain';"
        "check('normalized', location.hash === '#plain' && globalThis.log.length === 2);"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    // navigate_fragment (the app-facing entry) also fires hashchange.
    EXPECT_TRUE(engine->navigate_fragment("https://example.dev/todo#/completed"));
    auto after = engine->eval(
        "if (globalThis.log.length !== 3) throw new Error('nf count ' + globalThis.log.length);"
        "if (location.hash !== '#/completed') throw new Error('nf hash ' + location.hash);"
        "true;",
        "inline");
    EXPECT_TRUE(after.ok) << after.error;

    // Navigating to the same fragment reports no change.
    EXPECT_FALSE(engine->navigate_fragment("https://example.dev/todo#/completed"));
}

TEST(ScriptEngineTest, ListenersTornDownOnNavigation) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto el = Hummingbird::DOM::Element::create(arena, "div");
    el->set_attribute("id", "x");
    el->set_attribute("data-count", "0");
    Hummingbird::DOM::Element* el_ptr = el.get();
    root->append_child(std::move(el));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // Count into a DOM attribute, not a global: since 9.0.2 the JS global is
    // replaced on navigation, so only the DOM is observable on both sides.
    ASSERT_TRUE(engine
                    ->eval("document.getElementById('x').addEventListener('ping', function() {"
                           "  var e = document.getElementById('x');"
                           "  e.setAttribute('data-count', String(Number(e.getAttribute('data-count')) + 1)); });"
                           "document.getElementById('x').dispatchEvent('ping');",
                           "inline")
                    .ok);
    ASSERT_EQ(host.get_attribute(el_ptr, "data-count"), "1");  // baseline

    // Simulate navigation teardown: the registry is swept.
    engine->reset_bindings();

    auto after = engine->eval("document.getElementById('x').dispatchEvent('ping');", "inline");
    EXPECT_TRUE(after.ok) << after.error;
    EXPECT_EQ(host.get_attribute(el_ptr, "data-count"), "1");  // no stale listener fired
}

// One consolidated teardown/leak check for the JS<->native ownership contract
// (doc/dev_guide/dom_arena_ownership.md, story 7.5.4): a single navigation must
// release every per-document JS reference at once — listeners, timers, node
// wrappers, and (since story 9.0.2) the JS global object itself.
TEST(ScriptEngineTest, NavigationTeardownReleasesPerDocumentState) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto el = Hummingbird::DOM::Element::create(arena, "button");
    el->set_attribute("id", "x");
    el->set_attribute("data-clicks", "0");
    el->set_attribute("data-timers", "0");
    Hummingbird::DOM::Element* el_ptr = el.get();
    root->append_child(std::move(el));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // Page A registers a listener, schedules a repeating timer, stashes a node
    // wrapper in a global, and sets a plain global marker. The listener and the
    // timer count into DOM attributes, not globals: the DOM outlives the JS
    // global, so their post-teardown checks stay observable either way.
    ASSERT_TRUE(engine
                    ->eval("function bump(name) { var e = document.getElementById('x');"
                           "  e.setAttribute(name, String(Number(e.getAttribute(name)) + 1)); }"
                           "globalThis.marker = 'page-a';"
                           "var el = document.getElementById('x');"
                           "el.addEventListener('ping', function() { bump('data-clicks'); });"
                           "setInterval(function() { bump('data-timers'); }, 10);"
                           "globalThis.saved = el;"
                           "el.dispatchEvent('ping');",
                           "inline")
                    .ok);
    EXPECT_EQ(host.get_attribute(el_ptr, "data-clicks"), "1");  // baseline: the listener works
    EXPECT_TRUE(engine->has_pending_timers());

    // --- navigation teardown (before the arena would be reset) ---
    engine->reset_bindings();

    // Listener registry swept: re-dispatching fires nothing.
    ASSERT_TRUE(engine->eval("document.getElementById('x').dispatchEvent('ping');", "inline").ok);
    EXPECT_EQ(host.get_attribute(el_ptr, "data-clicks"), "1");

    // Timers swept: none pending, and advancing the clock fires nothing.
    EXPECT_FALSE(engine->has_pending_timers());
    EXPECT_FALSE(engine->run_due_timers(1000.0));
    EXPECT_EQ(host.get_attribute(el_ptr, "data-timers"), "0");

    // The global object itself is per-document (9.0.2): page A's marker is gone,
    // and so is the global that stashed a node wrapper — the wrapper is no longer
    // reachable from script at all, which is why it can never be dereferenced
    // after the arena resets.
    ASSERT_TRUE(engine
                    ->eval("if (globalThis.marker !== undefined)"
                           "  throw new Error('stale global survived: ' + globalThis.marker);"
                           "if (globalThis.saved !== undefined)"
                           "  throw new Error('stale wrapper still reachable');",
                           "inline")
                    .ok);

    // ...and the fresh global came up with the full binding surface reinstalled.
    ASSERT_TRUE(engine
                    ->eval("if (typeof document.getElementById !== 'function')"
                           "  throw new Error('document bindings missing');"
                           "if (typeof window.setTimeout !== 'function' || typeof setTimeout !== 'function')"
                           "  throw new Error('window bindings missing');"
                           "if (document.getElementById('x').getAttribute('id') !== 'x')"
                           "  throw new Error('node access broken after context swap');",
                           "inline")
                    .ok);
}

// The acceptance case for T-JS-GLOBAL-ISOLATION-1 (story 9.0.2): two documents in
// the same tab share an engine, and page A must not be able to reach page B —
// neither through a plain global, nor by monkey-patching a binding it inherited.
TEST(ScriptEngineTest, NavigationGivesTheNextDocumentAFreshGlobal) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto el = Hummingbird::DOM::Element::create(arena, "span");
    el->set_attribute("id", "x");
    root->append_child(std::move(el));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // Page A leaves behind a global, a global function, and a clobbered binding.
    ASSERT_TRUE(engine
                    ->eval("globalThis.marker = 'page-a';"
                           "function pageAHelper() { return 'a'; }"
                           "document.getElementById = function() { return null; };",
                           "inline")
                    .ok);

    engine->reset_bindings();  // navigation

    // Page B sees none of it, and gets a working document binding back.
    auto page_b = engine->eval(
        "if (globalThis.marker !== undefined) throw new Error('marker leaked: ' + globalThis.marker);"
        "if (typeof pageAHelper !== 'undefined') throw new Error('function declaration leaked');"
        "var found = document.getElementById('x');"
        "if (!found || found.getAttribute('id') !== 'x') throw new Error('clobbered binding leaked');",
        "inline");
    EXPECT_TRUE(page_b.ok) << page_b.error;
}

TEST(ScriptEngineTest, WrapperIdentityIsStablePerNode) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto child = Hummingbird::DOM::Element::create(arena, "span");
    child->set_attribute("id", "x");
    child->append_child(Hummingbird::DOM::Text::create(arena, "hi"));
    root->append_child(std::move(child));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // The same DOM node must yield the same JS object across lookups/traversal.
    auto result = engine->eval(
        "var a = document.getElementById('x');"
        "var b = a.parentNode.firstChild;"
        "var same = (a === b) && (a.parentNode === document.getElementById('x').parentNode);"
        "if (!same) throw new Error('wrapper identity broken');"
        "same;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

// Navigation drops the wrapper cache and rebuilds it against the new context.
// Since 9.0.2 replaced the JS global too, a wrapper stashed by the previous page
// is no longer reachable from script at all — the opaque-handle neutralization
// in release_document_state() stays as defense in depth, but the property a page
// can actually observe is that the next document gets fresh, working wrappers
// over the same nodes.
TEST(ScriptEngineTest, ResetBindingsRebuildsWrappersForTheNextDocument) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto child = Hummingbird::DOM::Element::create(arena, "span");
    child->set_attribute("id", "x");
    root->append_child(std::move(child));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // Stash a wrapper in a global, then simulate navigation teardown.
    ASSERT_TRUE(engine->eval("globalThis.saved = document.getElementById('x');", "inline").ok);
    engine->reset_bindings();

    auto result = engine->eval(
        "if (globalThis.saved !== undefined) throw new Error('stale wrapper still reachable');"
        "var fresh = document.getElementById('x');"
        "if (fresh.nodeType !== 1 || fresh.parentNode === null)"
        "  throw new Error('rebuilt wrapper is not live');"
        "if (fresh !== document.getElementById('x'))"
        "  throw new Error('wrapper identity not re-established');"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

namespace {
// Builds <div><div id=out data-log=""></div></div> bound to a fresh engine, so
// timer callbacks can append to `out`'s data-log and the test reads it from C++.
struct TimerFixture {
    Hummingbird::Core::ArenaAllocator arena{8192, 8};
    Hummingbird::Engine::DocumentScriptHost host;
    Hummingbird::ScriptEnginePtr engine;
    // `root` must outlive the fixture: ArenaPtr destruction runs the DOM tree's
    // destructors, so caching it here keeps `out` and the bound host valid.
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Element> root;
    Hummingbird::DOM::Element* out = nullptr;

    TimerFixture() {
        root = Hummingbird::DOM::Element::create(arena, "div");
        auto out_el = Hummingbird::DOM::Element::create(arena, "div");
        out_el->set_attribute("id", "out");
        out_el->set_attribute("data-log", "");
        out = out_el.get();
        root->append_child(std::move(out_el));
        host.reset(root.get(), &arena);
        engine = Hummingbird::create_script_engine();
        engine->bind_host(&host);
    }
    std::string log() { return host.get_attribute(out, "data-log"); }
};
}  // namespace

TEST(ScriptEngineTest, TimersFireInDeadlineThenRegistrationOrder) {
    TimerFixture fx;
    // Schedule out of deadline order; two share a deadline (registration breaks the tie).
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "setTimeout(function(){log('B');}, 20);"
        "setTimeout(function(){log('A');}, 10);"
        "setTimeout(function(){log('C');}, 20);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fx.engine->has_pending_timers());

    EXPECT_FALSE(fx.engine->run_due_timers(5));  // nothing due yet
    EXPECT_EQ(fx.log(), "");
    EXPECT_TRUE(fx.engine->run_due_timers(10));  // A (deadline 10)
    EXPECT_EQ(fx.log(), "A");
    EXPECT_TRUE(fx.engine->run_due_timers(25));  // B then C (deadline 20, registration order)
    EXPECT_EQ(fx.log(), "ABC");
    EXPECT_FALSE(fx.engine->has_pending_timers());
    EXPECT_FALSE(fx.engine->run_due_timers(50));  // one-shots are gone
}

TEST(ScriptEngineTest, ClearTimeoutCancelsBeforeItFires) {
    TimerFixture fx;
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "var id = setTimeout(function(){log('X');}, 10);"
        "clearTimeout(id);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fx.engine->has_pending_timers());
    EXPECT_FALSE(fx.engine->run_due_timers(100));
    EXPECT_EQ(fx.log(), "");
}

TEST(ScriptEngineTest, SetIntervalRepeatsUntilCleared) {
    TimerFixture fx;
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "var id = setInterval(function(){log('t');}, 10);"
        "setTimeout(function(){clearInterval(id);}, 35);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;

    EXPECT_TRUE(fx.engine->run_due_timers(10));  // t (reschedules to 20)
    EXPECT_TRUE(fx.engine->run_due_timers(20));  // t (reschedules to 30)
    EXPECT_TRUE(fx.engine->run_due_timers(30));  // t (reschedules to 40)
    EXPECT_EQ(fx.log(), "ttt");
    fx.engine->run_due_timers(35);  // clearInterval fires; interval (next at 40) removed
    EXPECT_FALSE(fx.engine->has_pending_timers());
    EXPECT_FALSE(fx.engine->run_due_timers(100));
    EXPECT_EQ(fx.log(), "ttt");
}

TEST(ScriptEngineTest, TimersAreCanceledOnNavigationTeardown) {
    TimerFixture fx;
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "setTimeout(function(){log('X');}, 10);"
        "setInterval(function(){log('Y');}, 10);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fx.engine->has_pending_timers());

    // Navigation teardown sweeps the document's timers.
    fx.engine->reset_bindings();
    EXPECT_FALSE(fx.engine->has_pending_timers());
    EXPECT_FALSE(fx.engine->run_due_timers(1000));
    EXPECT_EQ(fx.log(), "");
}

TEST(ScriptEngineTest, TimerCallbackCanScheduleAndClearReentrantly) {
    TimerFixture fx;
    // A one-shot that, when it fires, schedules another one-shot: the new timer
    // must not fire in the same pass (avoids a same-tick storm) but on a later run.
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "setTimeout(function(){ log('1'); setTimeout(function(){ log('2'); }, 0); }, 10);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;

    EXPECT_TRUE(fx.engine->run_due_timers(10));  // fires '1' and schedules the nested timer
    EXPECT_EQ(fx.log(), "1");                    // '2' did NOT fire in this pass
    EXPECT_TRUE(fx.engine->has_pending_timers());
    EXPECT_TRUE(fx.engine->run_due_timers(10));  // now the nested timer (deadline 10) fires
    EXPECT_EQ(fx.log(), "12");
    EXPECT_FALSE(fx.engine->has_pending_timers());
}

TEST(ScriptEngineTest, MicrotasksDrainAfterScriptTask) {
    TimerFixture fx;
    // Synchronous code runs first; the promise reaction is a microtask that runs
    // at the checkpoint after the script task, before eval returns (7.3.2).
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "log('1');"
        "Promise.resolve().then(function(){ log('3'); });"
        "log('2');",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(fx.log(), "123");  // 1,2 synchronous, then the drained microtask 3
}

TEST(ScriptEngineTest, MicrotaskRunsBeforeNextTimerTask) {
    TimerFixture fx;
    // Interleaving: a microtask queued in the script must run before the next
    // task (the timer callback); a microtask queued inside the timer callback
    // runs before that callback's checkpoint returns.
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "log('s');"
        "Promise.resolve().then(function(){ log('m'); });"
        "setTimeout(function(){ log('t'); Promise.resolve().then(function(){ log('u'); }); }, 0);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(fx.log(), "sm");  // script 's', then its microtask 'm' — timer not yet due
    EXPECT_TRUE(fx.engine->has_pending_timers());

    EXPECT_TRUE(fx.engine->run_due_timers(0));  // fires 't', then drains its microtask 'u'
    EXPECT_EQ(fx.log(), "smtu");
}

// A host callback can re-enter the engine while script is still on the stack:
// JS element.focus() routes through IScriptHost and comes back as a nested focus
// dispatch. That nested dispatch must NOT run the outer script's queued promise
// continuations — a real event loop reaches a microtask checkpoint when the JS
// stack empties, not when an inner task returns. The outermost entry drains what
// the whole re-entrant chain queued (T-DISPATCH-MICROTASK-REENTRANT-1, 9.0.1).
TEST(ScriptEngineTest, NestedDispatchDefersMicrotaskCheckpointToOutermost) {
    TimerFixture fx;
    auto field_el = Hummingbird::DOM::Element::create(fx.arena, "input");
    field_el->set_attribute("id", "field");
    fx.root->append_child(std::move(field_el));

    // The focus sink is the re-entry point: it dispatches `focus` from inside
    // the click listener's call to focus().
    fx.host.set_focus_sink([&](Hummingbird::DOM::Element* el, bool focused) {
        if (!focused) return;
        fx.engine->dispatch_dom_event(el, Hummingbird::ScriptDomEvent{"focus", false, false, "", ""});
    });

    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "document.getElementById('field').addEventListener('focus', function(){"
        "  log('f'); Promise.resolve().then(function(){ log('n'); }); });"
        "document.getElementById('out').addEventListener('click', function(){"
        "  log('c');"
        "  Promise.resolve().then(function(){ log('m'); });"
        "  document.getElementById('field').focus();"
        "  log('d'); });",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(fx.log(), "");  // nothing runs until the click

    fx.engine->dispatch_dom_event(fx.out, Hummingbird::ScriptDomEvent{"click", true, true, "", ""});

    // 'c' -> nested focus 'f' -> back in the click listener 'd', and only then
    // the checkpoint: 'm' (queued by the outer listener) before 'n' (queued by
    // the nested one), FIFO. Without the guard the nested dispatch's drain would
    // run 'm' — and 'n' — before 'd'.
    EXPECT_EQ(fx.log(), "cfdmn");
}

TEST(ScriptEngineTest, ChainedMicrotasksAllDrainInOrder) {
    TimerFixture fx;
    // A microtask that queues another microtask: the checkpoint keeps draining
    // until the queue is empty, in FIFO order.
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "Promise.resolve().then(function(){ log('a');"
        "  Promise.resolve().then(function(){ log('c'); }); });"
        "Promise.resolve().then(function(){ log('b'); });",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(fx.log(), "abc");  // a,b at depth 1 (FIFO), then c queued by a
}

// Missing-API telemetry (7.5.2): touching an unimplemented API logs once
// (deduped, first-touch order) and no-ops instead of throwing, so the rest of the
// script keeps running — the fail-soft contract that keeps hn.js's fetch/XHR
// references from killing its collapse handlers.
TEST(ScriptEngineTest, MissingApiTelemetryIsFailSoftAndDeduped) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "globalThis.ran = 0;"
        "fetch('/a'); fetch('/b');"                                    // real since 9.1.1: NOT reported
        "matchMedia('(min-width:0)'); matchMedia('(max-width:0)');"    // reported once (still a stub)
        "var x = new XMLHttpRequest(); x.open('GET', '/'); x.send();"  // reported once
        "globalThis.ran = 1;",                                         // proves no abort
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
    ASSERT_TRUE(engine->eval("if (globalThis.ran !== 1) throw new Error('script aborted');", "inline").ok);

    // Deduped, in first-touch order. localStorage and sessionStorage are NOT here:
    // both became real (if inert, with no store) APIs in 8.2.2 / 8.2.3. `fetch`
    // left this list in 9.1.1 for the same reason — and note the calls above do
    // not hang: with no fetch sink wired up, the binding REJECTS rather than
    // returning the never-settling promise the old stub handed back.
    EXPECT_EQ(engine->missing_apis(), (std::vector<std::string>{"matchMedia", "XMLHttpRequest"}));

    // Telemetry is per-document: navigation teardown clears it.
    engine->reset_bindings();
    EXPECT_TRUE(engine->missing_apis().empty());
}

// Minimal URL + URLSearchParams polyfill (needed for Hacker News' hn.js, which
// does `new URL(el.href, location)` in its delegated click handler). It must
// parse absolute + relative URLs, expose pathname/searchParams/hash, and — above
// all — never throw, so the handler reaches its collapse branch.
TEST(ScriptEngineTest, UrlPolyfillParsesAndNeverThrows) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var base = 'https://news.ycombinator.com/item?id=9';"
        // Absolute pseudo-scheme (the collapse toggle's href) — base ignored, no throw.
        "var j = new URL('javascript:void(0)', base);"
        "check('js-proto', j.protocol === 'javascript:');"
        "check('js-path', j.pathname === 'void(0)');"
        "check('js-not-vote', j.pathname !== '/vote');"
        // Relative resolved against the base document.
        "var v = new URL('vote?id=9&how=up&goto=news', base);"
        "check('vote-path', v.pathname === '/vote');"
        "check('vote-id', v.searchParams.get('id') === '9');"
        "check('vote-how', v.searchParams.get('how') === 'up');"
        "check('vote-missing', v.searchParams.get('nope') === null);"
        // Absolute http with query + fragment.
        "var f = new URL('https://x.test/a/b?k=1#frag');"
        "check('abs-path', f.pathname === '/a/b');"
        "check('abs-hash', f.hash === '#frag');"
        "check('abs-host', f.host === 'x.test');"
        // Garbage must not throw — opaque pathname, empty params.
        "var g = new URL('%%% not a url @@@', base);"
        "check('garbage-params', g.searchParams.get('x') === null);"
        "check('URLSearchParams', new URLSearchParams('a=1&b=2').get('b') === '2');"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

// T-URL-POLYFILL-DIVERGENCE-1 (story 10.10.2). The polyfill used to resolve URLs
// with its own regex, so it carried a bug the native `Core::resolve_url` had
// already fixed in 05efc9e. Two resolvers with diverging behaviour is the defect;
// these assert the JS side now answers whatever the engine itself would.
TEST(ScriptEngineTest, UrlResolutionMatchesTheEngineResolver) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // The regression the native resolver fixed: a bare fragment keeps the base's
    // query. The old JS path rebuilt the URL from origin+path and dropped `?id=9`,
    // so a page following such a link lost its item id.
    const std::string base = "https://news.ycombinator.com/item?id=9";
    EXPECT_EQ(Hummingbird::Core::resolve_url(base, "#frag"), "https://news.ycombinator.com/item?id=9#frag")
        << "guards the native behaviour this test pins the JS side to";

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var base = 'https://news.ycombinator.com/item?id=9';"
        "check('frag-keeps-query', new URL('#frag', base).href === base + '#frag');"
        // Components that did not exist at all. `undefined` is not a missing
        // feature — `u.origin.indexOf(...)` throws and takes the handler with it,
        // which is the shape T-JS-UNDEFINED-PROPERTY-SWEEP-1 is chasing.
        "var u = new URL('https://x.test:8443/a/b?k=1#f');"
        "check('origin', u.origin === 'https://x.test:8443');"
        "check('port', u.port === '8443');"
        "check('no-port', new URL('https://x.test/a').port === '');"
        "check('username', u.username === '');"
        "check('password', u.password === '');"
        // Without toString, String(url) is "[object Object]" — and that text is
        // what a page concatenating a URL into a request would actually send.
        "check('toString', String(u) === 'https://x.test:8443/a/b?k=1#f');"
        "check('concat', ('' + u) === u.href);"
        "check('toJSON', JSON.stringify({u: u}) === '{\"u\":\"' + u.href + '\"}');"
        // Every component must be a string, never undefined, even for garbage.
        "var g = new URL('%%% not a url @@@', base);"
        "var names = ['href','protocol','host','hostname','port','pathname','search','hash','origin'];"
        "for (var i = 0; i < names.length; i++) {"
        "  check('string-' + names[i], typeof g[names[i]] === 'string');"
        "}"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

// Story 10.0.4 — the property half of the missing-API guardrail the roadmap has
// specified since M7. The fail-soft stubs can only see a missing GLOBAL that
// gets CALLED; a missing PROPERTY reads as undefined and throws at the use site
// with nothing reported. Four separate gaps (document.body, window.console,
// location.pathname, a.href) were found by hand-reading logs because of it.
TEST(ScriptEngineTest, UnknownPropertyReadsAreReportedOnEveryWatchedObject) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://site.test/");

    auto result = engine->eval(
        "var el = document.createElement('div');"
        // The gap this instrument exists to have caught on its own: a DOM
        // property nobody implemented, read off an ordinary element.
        "var a = el.offsetWidth;"
        "var b = document.cookieJar;"
        "var c = location.notAPart;"
        "var d = navigator.webkitTemporaryStorage;"
        // Observing must not change what the read returns.
        "if (a !== undefined || b !== undefined || c !== undefined || d !== undefined)"
        "  { throw new Error('the trap altered a returned value'); }"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    const auto& missing = engine->missing_apis();
    auto reported = [&](const std::string& name) {
        return std::find(missing.begin(), missing.end(), name) != missing.end();
    };
    EXPECT_TRUE(reported("Element.offsetWidth (undefined property read)")) << "element miss not reported";
    EXPECT_TRUE(reported("document.cookieJar (undefined property read)")) << "document miss not reported";
    EXPECT_TRUE(reported("location.notAPart (undefined property read)")) << "location miss not reported";
    EXPECT_TRUE(reported("navigator.webkitTemporaryStorage (undefined property read)")) << "navigator miss";
}

// An instrument that fires on things that DO exist is worse than none: the real
// signal drowns. This is the half that keeps the telemetry readable.
TEST(ScriptEngineTest, PropertyTelemetryDoesNotFireOnPropertiesThatExist) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://site.test/a");

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var el = document.createElement('a');"
        "el.setAttribute('href', '/x');"
        // Real members, across all three prototype levels plus Object.prototype.
        "check('href', el.href === 'https://site.test/x');"
        "check('tagName', el.tagName === 'A');"
        "check('appendChild', typeof el.appendChild === 'function');"
        "check('addEventListener', typeof el.addEventListener === 'function');"
        "check('toString', typeof el.toString === 'function');"
        "check('hasOwnProperty', typeof el.hasOwnProperty === 'function');"
        "check('location', location.pathname === '/a');"
        "check('navigator', navigator.language === 'en-US');"
        // instanceof still works — including Object, whose prototype must stay
        // behind the telemetry sentinel rather than being replaced by it.
        "check('instanceof', el instanceof Element && el instanceof EventTarget && el instanceof Object);"
        "check('document-object', document instanceof Object);"
        "check('location-object', location instanceof Object);"
        "check('navigator-object', navigator instanceof Object);"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    for (const auto& name : engine->missing_apis()) {
        EXPECT_EQ(name.find("(undefined property read)"), std::string::npos) << "false positive: " << name;
    }
}

// Story 10.9.3's instrument, now served by the shared 10.0.4 mechanism.
TEST(ScriptEngineTest, ReadingAnUnknownNavigatorPropertyIsReported) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        // The properties the stub does define must still resolve normally — the
        // trap must not change anything that works today.
        "check('language', navigator.language === 'en-US');"
        "check('appName', navigator.appName === 'Netscape');"
        "check('vendor', typeof navigator.vendor === 'string');"
        // An unknown read still yields undefined (the trap observes, it does not
        // fabricate a value a page could branch on wrongly).
        "check('unknown-undefined', navigator.webkitTemporaryStorage === undefined);"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    const auto& missing = engine->missing_apis();
    const bool reported = std::find(missing.begin(), missing.end(),
                                    "navigator.webkitTemporaryStorage (undefined property read)") != missing.end();
    EXPECT_TRUE(reported) << "the unknown read should be named in the telemetry";

    // A property the stub defines must NOT be reported as missing, or the signal
    // drowns in noise the moment any page touches navigator at all.
    for (const auto& name : missing) {
        EXPECT_EQ(name.find("navigator.language"), std::string::npos) << "false positive: " << name;
    }
}

// A page that catches its own errors and logs them produced lines naming the
// failure with no way to locate it. An Error stringifies to its message alone,
// so `console.error(err)` said WHAT broke and never WHERE.
TEST(ScriptEngineTest, ConsoleErrorWithAnErrorObjectLogsItsStack) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    testing::internal::CaptureStderr();
    auto result = engine->eval(
        "function inner() { var u; return u.indexOf('x'); }"
        "function outer() { inner(); }"
        "try { outer(); } catch (e) { console.error(e); }"
        "console.error('a plain string');",
        "the-script.js");
    const std::string logged = testing::internal::GetCapturedStderr();
    ASSERT_TRUE(result.ok) << result.error;

    EXPECT_NE(logged.find("cannot read property 'indexOf' of undefined"), std::string::npos);
    // The frames are the point: they name the function and the script.
    EXPECT_NE(logged.find("inner"), std::string::npos) << "no stack frames in: " << logged;
    EXPECT_NE(logged.find("the-script.js"), std::string::npos) << "the stack must name the script: " << logged;
    // A non-Error argument must not grow a stack it never had.
    EXPECT_NE(logged.find("a plain string"), std::string::npos);
}

// Story 10.9.3, root cause. `a.href` was undefined, so Cloudflare's
// email-decode.min.js — which runs on a large share of the web — threw on
// `a.href.indexOf(...)` once per anchor.
TEST(ScriptEngineTest, ElementsReflectTheirContentAttributes) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://site.test/blog/post");

    auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var a = document.createElement('a');"
        "a.setAttribute('href', '/cdn-cgi/l/email-protection#abc');"
        "a.setAttribute('id', 'lnk');"
        // The exact call that was throwing.
        "check('indexOf-works', a.href.indexOf('/cdn-cgi/l/email-protection') >= 0);"
        // href reflects the RESOLVED absolute URL; getAttribute keeps the raw one.
        "check('href-absolute', a.href === 'https://site.test/cdn-cgi/l/email-protection#abc');"
        "check('getAttribute-raw', a.getAttribute('href') === '/cdn-cgi/l/email-protection#abc');"
        "check('id', a.id === 'lnk');"
        // An absent reflected attribute is "" — never undefined, which is the
        // whole point: undefined throws at the use site, "" degrades.
        "var p = document.createElement('p');"
        "check('absent-href', p.href === '');"
        "check('absent-id', p.id === '');"
        "check('absent-title', p.title === '');"
        "check('absent-not-undefined', typeof p.href === 'string');"
        // Writing stores the raw value; reading resolves it.
        "var i = document.createElement('img');"
        "i.src = 'pic.png';"
        "check('src-raw-stored', i.getAttribute('src') === 'pic.png');"
        "check('src-resolved', i.src === 'https://site.test/blog/pic.png');"
        // An empty href must not resolve to the document URL.
        "var e = document.createElement('a');"
        "e.setAttribute('href', '');"
        "check('empty-href', e.href === '');"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

// The engine's own uncaught-exception report had the same blind spot
// console.error did: an Error stringifies to its message, so `eval failed`
// named the failure and never its origin.
TEST(ScriptEngineTest, AnUncaughtExceptionIsReportedWithItsStack) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval("function deep() { var u; return u.length; } function shallow() { deep(); } shallow();",
                               "broken.js");
    ASSERT_FALSE(result.ok);
    EXPECT_NE(result.error.find("cannot read property 'length' of undefined"), std::string::npos) << result.error;
    EXPECT_NE(result.error.find("deep"), std::string::npos) << "no frames: " << result.error;
    EXPECT_NE(result.error.find("broken.js"), std::string::npos) << "no script name: " << result.error;

    // A thrown non-Error has no stack and must not grow a bogus one.
    auto thrown = engine->eval("throw 'just a string';", "plain.js");
    ASSERT_FALSE(thrown.ok);
    EXPECT_NE(thrown.error.find("just a string"), std::string::npos);
    // No stack at all, not merely a differently-shaped one: a thrown string has
    // nothing to report, so the message must stay a single line.
    EXPECT_EQ(thrown.error.find('\n'), std::string::npos) << "invented a stack: " << thrown.error;
}

TEST(ScriptEngineTest, RequestAnimationFrameFiresOncePerFrameWithTimestamp) {
    TimerFixture fx;
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "requestAnimationFrame(function(ts){ log(ts >= 16 ? 'A' : 'F'); });",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fx.engine->has_pending_animation_frames());

    EXPECT_TRUE(fx.engine->run_animation_frames(16.0));       // fires with the frame timestamp
    EXPECT_EQ(fx.log(), "A");                                 // ts was passed (>= 16)
    EXPECT_FALSE(fx.engine->has_pending_animation_frames());  // one-shot
    EXPECT_FALSE(fx.engine->run_animation_frames(32.0));      // nothing re-registered
    EXPECT_EQ(fx.log(), "A");
}

TEST(ScriptEngineTest, RafReRequestAnimatesWithoutQueueGrowth) {
    TimerFixture fx;
    // A callback that re-requests rAF: it must run once per frame and never let
    // the queue grow (the "animate without queue growth" contract).
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "function frame(ts){ log('x'); requestAnimationFrame(frame); }"
        "requestAnimationFrame(frame);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(fx.engine->has_pending_animation_frames());
        EXPECT_TRUE(fx.engine->run_animation_frames(i * 16.0));  // exactly one callback each frame
    }
    EXPECT_EQ(fx.log(), "xxx");
    EXPECT_TRUE(fx.engine->has_pending_animation_frames());  // still exactly one queued
}

TEST(ScriptEngineTest, CancelAnimationFrameStopsTheCallback) {
    TimerFixture fx;
    auto r = fx.engine->eval(
        "function log(c){var o=document.getElementById('out');"
        "  o.setAttribute('data-log', o.getAttribute('data-log') + c);}"
        "var id = requestAnimationFrame(function(){ log('n'); });"
        "cancelAnimationFrame(id);",
        "inline");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fx.engine->has_pending_animation_frames());
    EXPECT_FALSE(fx.engine->run_animation_frames(16.0));
    EXPECT_EQ(fx.log(), "");
}

TEST(ScriptEngineTest, AnimationFramesCanceledOnNavigationTeardown) {
    TimerFixture fx;
    ASSERT_TRUE(fx.engine
                    ->eval("requestAnimationFrame(function(){});"
                           "requestAnimationFrame(function(){});",
                           "inline")
                    .ok);
    EXPECT_TRUE(fx.engine->has_pending_animation_frames());
    fx.engine->reset_bindings();
    EXPECT_FALSE(fx.engine->has_pending_animation_frames());
    EXPECT_FALSE(fx.engine->run_animation_frames(16.0));
}

// T-JS-MISSING-API-COVERAGE-1: the widened reporting surface. Before this the
// prelude reported four names, two of which (localStorage/sessionStorage) cover
// features implemented in 8.2.2/8.2.3 and so never fire — leaving exactly two
// observable APIs to derive M12's scope from.
//
// The critical property is not that each reports, it is that each is USED the
// way a page uses it and still does not throw. A stub that reports and then
// dies on the next line is worse than no stub: the page fails anyway, and the
// telemetry claims it was handled.
TEST(ScriptEngineTest, WidenedFailSoftStubsReportAndSurviveRealisticUse) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "globalThis.ran = 0;"
        // Observers: construct, then call the methods a page calls on them.
        "var io = new IntersectionObserver(function () {});"
        "io.observe({}); io.unobserve({}); io.takeRecords(); io.disconnect();"
        "var mo = new MutationObserver(function () {}); mo.observe({}, {}); mo.disconnect();"
        "var ro = new ResizeObserver(function () {}); ro.observe({}); ro.disconnect();"
        // Custom elements: define + get, the two a page actually reaches for.
        "customElements.define('x-thing', function () {}); customElements.get('x-thing');"
        // WebSocket: construct and use, including the state a page branches on.
        "var ws = new WebSocket('wss://example.test/s'); ws.send('hi'); ws.close();"
        "globalThis.wsClosed = (ws.readyState === WebSocket.CLOSED);"
        "getComputedStyle({}).getPropertyValue('width');"
        "globalThis.ua = navigator.userAgent;"
        "alert('x'); globalThis.confirmed = confirm('y'); globalThis.prompted = prompt('z');"
        "globalThis.cloned = structuredClone({ a: [1, 2] }).a[1];"
        "globalThis.ran = 1;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_TRUE(engine->eval("if (globalThis.ran !== 1) throw new Error('script aborted');", "inline").ok);

    // The values pages branch on must be honest, not merely present.
    EXPECT_TRUE(engine->eval("if (!globalThis.wsClosed) throw new Error('socket claimed to be open');", "inline").ok)
        << "a stub socket must report CLOSED, never pretend a connection exists";
    EXPECT_TRUE(engine->eval("if (globalThis.ua !== '') throw new Error('fabricated a user agent');", "inline").ok)
        << "navigator.userAgent stays empty: M8 owns identity, and a second answer here would contradict it";
    EXPECT_TRUE(engine->eval("if (globalThis.confirmed !== false) throw new Error('confirm said yes');", "inline").ok)
        << "no dialog surface exists, so the user cannot have agreed to anything";
    EXPECT_TRUE(
        engine->eval("if (globalThis.prompted !== null) throw new Error('prompt invented input');", "inline").ok);
    EXPECT_TRUE(engine->eval("if (globalThis.cloned !== 2) throw new Error('structuredClone lost data');", "inline").ok)
        << "a JSON-shaped clone must actually deep-copy";

    const auto reported = engine->missing_apis();
    const auto reported_has = [&](const char* name) {
        return std::find(reported.begin(), reported.end(), name) != reported.end();
    };
    for (const char* name :
         {"IntersectionObserver", "MutationObserver", "ResizeObserver", "customElements", "WebSocket",
          "getComputedStyle", "navigator.userAgent", "alert", "confirm", "prompt", "structuredClone"}) {
        EXPECT_TRUE(reported_has(name)) << name << " was used but never reported";
    }
    // Deduped per document even though customElements was touched twice.
    EXPECT_EQ(std::count(reported.begin(), reported.end(), std::string("customElements")), 1);
}

// requestIdleCallback is the one stub that must actually RUN its callback.
// Pages defer real initialization into it; dropping the callback leaves the
// page half-built with no error to explain why.
TEST(ScriptEngineTest, RequestIdleCallbackStubStillRunsTheCallback) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    ASSERT_TRUE(engine
                    ->eval("globalThis.idle = 0;"
                           "requestIdleCallback(function (deadline) {"
                           "  globalThis.idle = deadline.timeRemaining() === 0 ? 2 : 1;"
                           "});",
                           "inline")
                    .ok);
    EXPECT_TRUE(engine->eval("if (globalThis.idle !== 0) throw new Error('ran synchronously');", "inline").ok)
        << "an idle callback must not run inside the call that scheduled it";

    EXPECT_TRUE(engine->run_due_timers(1000.0));
    EXPECT_TRUE(engine->eval("if (globalThis.idle !== 2) throw new Error('callback never ran');", "inline").ok);
}

// A real implementation landing later must win over its stub. The `typeof`
// guard is what makes that true, and it is the reason a stub can be added
// without scheduling its own removal.
TEST(ScriptEngineTest, FailSoftStubsNeverOverwriteARealImplementation) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // `fetch` is real since 9.1.1 and installed before the prelude runs, so it
    // is the live proof that the guard holds rather than a synthetic one.
    ASSERT_TRUE(engine->eval("globalThis.kind = typeof fetch;", "inline").ok);
    EXPECT_TRUE(engine->eval("if (globalThis.kind !== 'function') throw new Error('fetch missing');", "inline").ok);
    EXPECT_TRUE(engine->missing_apis().empty()) << "a real API must not be reported as missing";
}

// Story 9.5.2 follow-up, driven by a real log rather than a guess. A live sweep
// over wikipedia.org / hn.algolia.com produced only TWO `[missing-api]` lines
// from the 14-name stub list, while the same run showed scripts dying on
// `ReferenceError: Element is not defined`. The stub list can only report gaps
// somebody predicted; the ReferenceErrors name the ones nobody did.
TEST(ScriptEngineTest, ReferenceErrorsAreHarvestedAsMissingApis) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // This originally used `Element`, which is the exact failure wikipedia.org's
    // bundle hit — and it now EXISTS (T-JS-DOM-INTERFACES-1), so the example had
    // to move to an interface that is still genuinely absent. That is the test
    // working: it pins the harvesting MECHANISM, and the mechanism must keep
    // being demonstrated against something real rather than against a name we
    // have since implemented.
    auto threw = engine->eval("HTMLInputElement.prototype.foo = function () {};", "index.js");
    EXPECT_FALSE(threw.ok);

    const auto reported = engine->missing_apis();
    ASSERT_EQ(reported.size(), 1u);
    // The suffix matters: a stub hit means the page carried on without the
    // feature, this means the script DIED and nothing after it ran. A triage
    // that merged the two would rank a fatal gap alongside a handled one.
    EXPECT_EQ(reported[0], "HTMLInputElement (ReferenceError)");

    // Harvesting reads the MESSAGE line, which now has a stack after it. This
    // pairing is a real regression that reached the suite on 2026-08-03: adding
    // frames broke the whole-string suffix match and the telemetry went SILENT
    // rather than wrong — the harder failure to notice, and the reason this
    // assertion is spelled out rather than left implicit above.
    EXPECT_NE(threw.error.find("index.js"), std::string::npos)
        << "the stack must be present for this to be guarding anything: " << threw.error;
}

// Minified bundles throw on their own mangled locals. `aa is not defined` was
// in the same live log and says nothing about this engine, so it must not
// pollute the count the next milestone's scope is chosen from.
TEST(ScriptEngineTest, MinifiedLocalsAreNotMistakenForMissingApis) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    EXPECT_FALSE(engine->eval("aa.b = 1;", "inline").ok);
    EXPECT_FALSE(engine->eval("x();", "inline").ok);
    EXPECT_TRUE(engine->missing_apis().empty()) << "short mangled locals are noise, not findings";

    // A non-ReferenceError failure is not a missing API either — the same log
    // had `Error: Invariant failed` from a framework's own assertion.
    EXPECT_FALSE(engine->eval("throw new Error('Invariant failed');", "main.js").ok);
    EXPECT_TRUE(engine->missing_apis().empty());
}

// `navigator` existing is not enough if its shape is wrong: the live sweep
// caught Google Tag Manager doing `.indexOf` on a navigator field and dying on
// `undefined`. The string-typed fields must be strings.
TEST(ScriptEngineTest, NavigatorStubFieldsAreStringsNotUndefined) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "globalThis.probed = 0;"
        "var n = navigator;"
        "n.userAgent.indexOf('x'); n.appVersion.indexOf('x'); n.platform.indexOf('x');"
        "n.vendor.indexOf('x'); n.product.indexOf('x'); n.appName.indexOf('x');"
        "n.language.indexOf('x');"
        "globalThis.probed = 1;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_TRUE(engine->eval("if (globalThis.probed !== 1) throw new Error('died');", "inline").ok);
}

// T-JS-DOM-INTERFACES-1. `HTMLElement` and `Element` were ReferenceErrors —
// seznam.cz hit `HTMLElement` on every single load of the live sweep, and
// wikipedia.org's portal hit `Element`. A ReferenceError kills the rest of the
// script, so these were fatal rather than merely absent.
//
// The bar is not "the name resolves". It is that the answers are RIGHT: pages
// do not only call these, they ask questions of them, and a wrong `instanceof`
// sends a page silently down the wrong branch — worse than the error it
// replaced.
TEST(ScriptEngineTest, DomInterfacesExistAndInstanceofAnswersCorrectly) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var el = document.createElement('p');"
        // An element is all three, because the prototypes form a real chain.
        "check('el-is-HTMLElement', el instanceof HTMLElement);"
        "check('el-is-Element', el instanceof Element);"
        "check('el-is-Node', el instanceof Node);"
        // The chain is genuinely nested, not three aliases for one object.
        "check('chain', HTMLElement.prototype !== Element.prototype);"
        "check('chain2', Element.prototype !== Node.prototype);"
        "check('proto-of', Object.getPrototypeOf(HTMLElement.prototype) === Element.prototype);"
        "check('proto-of2', Object.getPrototypeOf(Element.prototype) === Node.prototype);"
        // Members resolve through the chain from wherever they were defined.
        "check('node-member', typeof el.appendChild === 'function');"
        "check('element-member', typeof el.setAttribute === 'function');"
        "check('html-member', typeof el.focus === 'function');"
        // Prototype patching, which is what the failing pages were doing.
        "Element.prototype.hbPatched = function () { return 'patched'; };"
        "check('patch', el.hbPatched() === 'patched');"
        // Browsers throw here; a stub returning an object would hand back
        // something that looks like an element and is not one.
        "var threw = false;"
        "try { new HTMLElement(); } catch (e) { threw = true; }"
        "check('illegal-constructor', threw);"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
}

// EventTarget was deliberately left out of the first chain, on the reasoning
// that nothing had asked for it. seznam.cz asked in the next sweep, about an
// hour later.
TEST(ScriptEngineTest, EventTargetIsTheBaseOfTheNodeChain) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var el = document.createElement('p');"
        "check('el-is-EventTarget', el instanceof EventTarget);"
        "check('chain', Object.getPrototypeOf(Node.prototype) === EventTarget.prototype);"
        // The listener methods moved down a level; they must still resolve.
        "check('addEventListener', typeof el.addEventListener === 'function');"
        "check('on-prototype', EventTarget.prototype.hasOwnProperty('addEventListener'));"
        "check('not-on-node', !Node.prototype.hasOwnProperty('addEventListener'));"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
}

// `new CustomEvent('x', { detail })` then `dispatchEvent` is how one component
// signals another. Both constructors were ReferenceErrors, so a page doing it
// died on the spot.
TEST(ScriptEngineTest, PagesCanConstructAndDispatchTheirOwnEvents) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var e = new CustomEvent('hb:ping', { detail: { n: 42 }, bubbles: true });"
        "check('type', e.type === 'hb:ping');"
        "check('detail', e.detail.n === 42);"
        "check('bubbles', e.bubbles === true);"
        "check('is-CustomEvent', e instanceof CustomEvent);"
        "check('is-Event', e instanceof Event);"
        "var plain = new Event('hb:plain');"
        "check('plain-not-custom', !(plain instanceof CustomEvent));"
        "check('plain-detail-absent', plain.detail === undefined);"
        // Browsers throw without the operator and without a type.
        "var threw = false; try { CustomEvent('x'); } catch (err) { threw = true; }"
        "check('needs-new', threw);"
        "var threw2 = false; try { new Event(); } catch (err) { threw2 = true; }"
        "check('needs-type', threw2);"
        // The round trip: a listener must receive the detail the sender put in,
        // which is the only reason CustomEvent exists.
        "var seen = null;"
        "var el = document.createElement('div');"
        "el.addEventListener('hb:ping', function (ev) { seen = ev; });"
        "el.dispatchEvent(new CustomEvent('hb:ping', { detail: { n: 7 } }));"
        "check('listener-ran', seen !== null);"
        "check('detail-survived', seen.detail && seen.detail.n === 7);"
        // An engine-dispatched event must answer instanceof the same way a
        // page-made one does, or a listener cannot trust the check at all.
        "check('dispatched-is-Event', seen instanceof Event);"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
}

// The half that makes `instanceof` worth having: it must also say NO.
TEST(ScriptEngineTest, ATextNodeIsANodeButNotAnElement) {
    Hummingbird::Core::ArenaAllocator arena(8192, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "var host = document.createElement('div');"
        "host.textContent = 'hello';"
        "var text = host.firstChild;"
        "check('have-text-node', text !== null && text.nodeType === 3);"
        "check('text-is-Node', text instanceof Node);"
        // If every wrapper shared one prototype these two would be true, and a
        // page filtering childNodes by `instanceof Element` would pick up text.
        "check('text-is-not-Element', !(text instanceof Element));"
        "check('text-is-not-HTMLElement', !(text instanceof HTMLElement));"
        // A text node still gets its own interface's members.
        "check('text-has-node-members', typeof text.textContent === 'string');"
        // And must NOT get the element-only ones.
        "check('text-has-no-setAttribute', typeof text.setAttribute === 'undefined');"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
}

// T-JS-WINDOW-IS-GLOBAL-1. `window` used to be a separate object with a
// hand-mirrored subset of globals, so anything not on that list was missing from
// it. A browser has one object: window === globalThis.
TEST(ScriptEngineTest, WindowIsTheGlobalObjectSoEveryGlobalIsReachableBothWays) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "function check(n, c) { if (!c) throw new Error('failed: ' + n); }"
        "check('window-is-global', window === globalThis);"
        "check('window.window', window.window === window);"
        // `self` names the same object. Library code that must also run in a
        // worker (where there is no `window`) writes `self`, which is most
        // bundled script — it was a ReferenceError on seznam.cz on every load
        // of the live sweep, killing the script that touched it.
        "check('self', self === globalThis);"
        "check('self-is-window', self === window);"
        "check('window.self', window.self === window);"
        // The ones that were missing, and the reason this story exists. Identity
        // rather than typeof: a mirrored copy would pass a typeof check.
        "check('console', window.console === console);"
        "check('document', window.document === document);"
        "check('location', window.location === location);"
        "check('fetch', window.fetch === fetch);"
        "check('navigator', window.navigator === navigator);"
        "check('matchMedia', window.matchMedia === matchMedia);"
        "check('setTimeout', window.setTimeout === setTimeout);"
        "check('localStorage', window.localStorage === localStorage);"
        // Everything T-JS-MISSING-API-COVERAGE-1 added comes along for free,
        // which is the point: the mirror list can no longer fall behind.
        "check('IntersectionObserver', window.IntersectionObserver === IntersectionObserver);"
        "check('MutationObserver', window.MutationObserver === MutationObserver);"
        "check('customElements', window.customElements === customElements);"
        "check('WebSocket', window.WebSocket === WebSocket);"
        "check('structuredClone', window.structuredClone === structuredClone);"
        "check('URL', window.URL === URL);"
        // A global assigned through `window` is a bare global, and the reverse.
        "window.hbViaWindow = 'w'; check('alias-out', hbViaWindow === 'w');"
        "globalThis.hbViaGlobal = 'g'; check('alias-in', window.hbViaGlobal === 'g');"
        "true;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
}

// The exact live failure this fixes: MediaWiki's startup module died with
// "TypeError: cannot read property 'warn' of undefined" on
// /w/load.php?...modules=startup, which is the shape of window.console.warn.
TEST(ScriptEngineTest, WindowConsoleIsUsableLikeAPageExpects) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    const auto result = engine->eval(
        "globalThis.ran = 0;"
        "window.console.warn('from window.console');"
        "window.console.log('and log');"
        "var con = window.console || {};"
        "if (typeof con.warn !== 'function') { throw new Error('no warn'); }"
        "globalThis.ran = 1;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_TRUE(engine->eval("if (globalThis.ran !== 1) throw new Error('script aborted');", "inline").ok);
    // And it is not reported as a missing API, because it is really there.
    EXPECT_TRUE(engine->missing_apis().empty());
}

// A bare `addEventListener` is window.addEventListener. It used to be a
// ReferenceError, because the trio lived only on the separate window object.
TEST(ScriptEngineTest, BareAddEventListenerRegistersOnWindow) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/page#one");

    ASSERT_TRUE(engine
                    ->eval("globalThis.seen = [];"
                           // Bare call — no `window.` prefix.
                           "addEventListener('hashchange', function (e) { globalThis.seen.push(e.newURL); });",
                           "inline")
                    .ok);

    EXPECT_TRUE(engine->navigate_fragment("https://example.dev/page#two"));
    const auto check = engine->eval(
        "if (globalThis.seen.length !== 1) throw new Error('listener never fired');"
        "if (globalThis.seen[0] !== 'https://example.dev/page#two') throw new Error('wrong url');"
        "true;",
        "inline");
    EXPECT_TRUE(check.ok) << check.error;
}

// window is now the isolation surface too: since it IS the global, 9.0.2's
// per-document teardown must wipe it. Worth asserting explicitly — the identity
// change would otherwise be a quiet way to reintroduce cross-document leakage.
TEST(ScriptEngineTest, WindowPropertiesDoNotSurviveIntoTheNextDocument) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    ASSERT_TRUE(engine->eval("window.hbLeak = 'from page A';", "inline").ok);
    ASSERT_TRUE(engine->eval("if (window.hbLeak !== 'from page A') throw new Error('not set');", "inline").ok);

    engine->reset_bindings();  // navigation teardown
    engine->bind_host(&host);

    const auto after = engine->eval(
        "if (typeof window.hbLeak !== 'undefined') throw new Error('leaked: ' + window.hbLeak);"
        "if (window !== globalThis) throw new Error('window lost its self-reference');"
        "true;",
        "inline");
    EXPECT_TRUE(after.ok) << after.error;
}

// `console` had exactly one method. An object existing is not the same as it
// being usable: console.warn -- which MediaWiki's startup module calls -- was
// "not a function", so fixing window.console alone would have moved the same
// page's death one line later.
TEST(ScriptEngineTest, ConsoleExposesTheMethodsPagesActuallyCall) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    // Every method is called the way a page calls it, not merely typeof-checked:
    // a missing one must fail here rather than on somebody's real page.
    const auto result = engine->eval(
        "globalThis.ran = 0;"
        "var names = ['log','info','debug','warn','error','trace','dir','table',"
        "             'group','groupCollapsed','groupEnd','time','timeEnd','timeLog','count','assert'];"
        "for (var i = 0; i < names.length; i++) {"
        "  if (typeof console[names[i]] !== 'function') { throw new Error('missing console.' + names[i]); }"
        "  console[names[i]]('probe ' + names[i]);"
        "}"
        // Multiple arguments and non-strings must not throw either.
        "console.log('a', 1, true, null, undefined, { k: 'v' }, [1, 2]);"
        "console.warn();"
        "globalThis.ran = 1;",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_TRUE(engine->eval("if (globalThis.ran !== 1) throw new Error('script aborted');", "inline").ok);
    EXPECT_TRUE(engine->missing_apis().empty()) << "console is real, so nothing should be reported missing";
}

// --- History API MVP (story 9.6.1) -----------------------------------------

// pushState is a session-history operation, not a navigation: it must move
// `location` immediately, report itself for the Tab to record, and fire NO
// hashchange even when the fragment differs.
TEST(ScriptEngineTest, PushStateMovesLocationAndReportsTheEntry) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/list");

    ASSERT_TRUE(engine
                    ->eval("globalThis.hashFired = 0;"
                           "addEventListener('hashchange', function () { globalThis.hashFired++; });"
                           "history.pushState({ id: 7, tag: 'detail' }, '', '/app/detail/7#frag');",
                           "inline")
                    .ok);

    // location is updated in place, synchronously, before the Tab hears anything.
    const auto check = engine->eval(
        "if (location.href !== 'https://example.dev/app/detail/7#frag') throw new Error('href: ' + location.href);"
        "if (history.state.id !== 7) throw new Error('state.id');"
        "if (history.state.tag !== 'detail') throw new Error('state.tag');"
        // A pushState is not a fragment navigation, so hashchange must stay quiet
        // even though the fragment went from nothing to '#frag'.
        "if (globalThis.hashFired !== 0) throw new Error('hashchange fired for a pushState');"
        "true;",
        "inline");
    EXPECT_TRUE(check.ok) << check.error;

    const auto change = engine->consume_history_change();
    ASSERT_TRUE(change.has_value());
    EXPECT_EQ(change->url, "https://example.dev/app/detail/7#frag") << "the URL must be resolved, not relative";
    EXPECT_FALSE(change->replace);
    EXPECT_NE(change->state.find("\"id\":7"), std::string::npos) << "state serialized as JSON: " << change->state;
    // Drained once, like every other consume_* on this port.
    EXPECT_FALSE(engine->consume_history_change().has_value());
}

TEST(ScriptEngineTest, ReplaceStateIsReportedAsAReplacement) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/list");

    ASSERT_TRUE(engine->eval("history.replaceState({ v: 1 }, '', '/app/list?page=2');", "inline").ok);
    const auto change = engine->consume_history_change();
    ASSERT_TRUE(change.has_value());
    EXPECT_TRUE(change->replace);
    EXPECT_EQ(change->url, "https://example.dev/app/list?page=2");
}

// A same-document history operation may change path/query/fragment, but never
// origin. Otherwise the old document keeps running while location, storage,
// cookies and fetch all start identifying it as the target origin.
TEST(ScriptEngineTest, PushStateRejectsACrossOriginUrlWithoutChangingState) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/list");

    const auto result = engine->eval(
        "var caught = null;"
        "try { history.pushState({ stolen: true }, '', 'https://victim.test/private'); }"
        "catch (error) { caught = error; }"
        "if (!caught || caught.name !== 'SecurityError') throw new Error('missing SecurityError');"
        "if (location.href !== 'https://example.dev/app/list') throw new Error('location changed');"
        "if (history.state !== null) throw new Error('history state changed');",
        "inline");

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(engine->consume_history_change().has_value()) << "a rejected URL must not reach the Tab";
}

// The document URL never carries credentials: a typed or followed
// `https://user:pass@host/` loads with them removed (README "Behaviour notes").
// Same origin is not enough for a history URL: per HTML "can have its URL
// rewritten", the username and password must match too, so any credentials
// throw SecurityError. Otherwise a page could put them back into the address
// bar and the history list with push/replaceState.
TEST(ScriptEngineTest, PushAndReplaceStateRejectAUrlWithCredentials) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/list");

    const auto result = engine->eval(
        "var urls = ['https://user:pass@example.dev/app/next', 'https://user@example.dev/',"
        "            'https://:pass@example.dev/', '//user:pass@example.dev/app/next'];"
        "for (var i = 0; i < urls.length; i++) {"
        "  for (var m = 0; m < 2; m++) {"
        "    var caught = null;"
        "    try {"
        "      if (m === 0) history.pushState({ n: i }, '', urls[i]);"
        "      else history.replaceState({ n: i }, '', urls[i]);"
        "    } catch (error) { caught = error; }"
        "    var call = (m === 0 ? 'pushState ' : 'replaceState ') + urls[i];"
        "    if (!caught || caught.name !== 'SecurityError') throw new Error('no SecurityError: ' + call);"
        "    if (location.href !== 'https://example.dev/app/list') throw new Error('location changed: ' + call);"
        "    if (history.state !== null) throw new Error('history state changed: ' + call);"
        "  }"
        "}",
        "inline");

    EXPECT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(engine->consume_history_change().has_value()) << "a rejected URL must not reach the Tab";

    // An '@' after the authority is not userinfo: such a URL is still allowed.
    ASSERT_TRUE(engine->eval("history.pushState(null, '', '/users/@me?cc=a@b#c@d');", "inline").ok);
    const auto change = engine->consume_history_change();
    ASSERT_TRUE(change.has_value());
    EXPECT_EQ(change->url, "https://example.dev/users/@me?cc=a@b#c@d");
}

TEST(ScriptEngineTest, SynchronousPushStateCallsPreserveEveryEntryInOrder) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/list");

    ASSERT_TRUE(engine
                    ->eval("history.pushState({ step: 1 }, '', 'one');"
                           "history.pushState({ step: 2 }, '', 'two');",
                           "inline")
                    .ok);

    const auto first = engine->consume_history_change();
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->url, "https://example.dev/app/one");
    EXPECT_NE(first->state.find("\"step\":1"), std::string::npos);

    const auto second = engine->consume_history_change();
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->url, "https://example.dev/app/two");
    EXPECT_NE(second->state.find("\"step\":2"), std::string::npos);
    EXPECT_FALSE(engine->consume_history_change().has_value());
}

// An omitted url means "keep the current one", and null/undefined state is null
// rather than the string "null" — a page can legitimately store that string.
TEST(ScriptEngineTest, PushStateDefaultsUrlAndDistinguishesNullState) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/list");

    ASSERT_TRUE(engine->eval("history.pushState(null, '');", "inline").ok);
    auto change = engine->consume_history_change();
    ASSERT_TRUE(change.has_value());
    EXPECT_EQ(change->url, "https://example.dev/app/list") << "an omitted url keeps the current one";
    EXPECT_TRUE(change->state.empty()) << "null state is stored as absent, not as the text null";
    EXPECT_TRUE(engine->eval("if (history.state !== null) throw new Error('state should be null');", "inline").ok);

    // A page that really stores the STRING gets it back as a string.
    ASSERT_TRUE(engine->eval("history.pushState('null', '');", "inline").ok);
    EXPECT_TRUE(engine->eval("if (history.state !== 'null') throw new Error('lost the string');", "inline").ok);
}

// popstate is the app telling the page it traversed: state comes back, location
// moves, and the listener's DOM changes are visible to the caller.
TEST(ScriptEngineTest, ApplyPopstateRestoresStateAndFiresTheEvent) {
    Hummingbird::Core::ArenaAllocator arena(8192, 8);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto out_el = Hummingbird::DOM::Element::create(arena, "div");
    out_el->set_attribute("id", "view");
    root->append_child(std::move(out_el));
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app/detail/7");

    ASSERT_TRUE(engine
                    ->eval("addEventListener('popstate', function (e) {"
                           "  document.getElementById('view').textContent ="
                           "    'route:' + (e.state ? e.state.route : 'none') + ' at ' + location.href;"
                           "});",
                           "inline")
                    .ok);

    EXPECT_TRUE(engine->apply_popstate("https://example.dev/app/list", "{\"route\":\"list\"}"));

    auto* view = host.get_element_by_id("view");
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(host.get_text_content(view), "route:list at https://example.dev/app/list")
        << "the listener must see both the restored state and the new location";
    EXPECT_TRUE(
        engine->eval("if (history.state.route !== 'list') throw new Error('state not restored');", "inline").ok);
    // A traversal is app-driven, so it must NOT report back as a script change —
    // otherwise the Tab would re-push the entry it just moved to.
    EXPECT_FALSE(engine->consume_history_change().has_value());
}

// back()/forward()/go() only record a delta; the Tab owns traversal.
TEST(ScriptEngineTest, HistoryTraversalMethodsRecordADelta) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    ASSERT_TRUE(engine->eval("history.back();", "inline").ok);
    EXPECT_EQ(engine->consume_history_delta(), -1);
    EXPECT_FALSE(engine->consume_history_delta().has_value()) << "drained once";

    ASSERT_TRUE(engine->eval("history.forward();", "inline").ok);
    EXPECT_EQ(engine->consume_history_delta(), 1);

    ASSERT_TRUE(engine->eval("history.go(-3);", "inline").ok);
    EXPECT_EQ(engine->consume_history_delta(), -3);

    // go(0) reloads in a browser; the MVP declines rather than half-implementing it.
    ASSERT_TRUE(engine->eval("history.go(0);", "inline").ok);
    EXPECT_FALSE(engine->consume_history_delta().has_value());

    engine->set_history_length(4);
    EXPECT_TRUE(engine->eval("if (history.length !== 4) throw new Error('length: ' + history.length);", "inline").ok);
}

// A state object that cannot be serialized is a DataCloneError in the spec.
// Reporting it beats silently storing something the page did not ask for.
TEST(ScriptEngineTest, PushStateRejectsUnserializableState) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/app");

    // A cycle cannot be JSON-serialized.
    const auto result = engine->eval("var a = {}; a.self = a; history.pushState(a, '', '/x');", "inline");
    EXPECT_FALSE(result.ok) << "an unserializable state must throw, not store garbage";
    EXPECT_FALSE(engine->consume_history_change().has_value()) << "and must not record an entry";
}

// `location` had only href and hash, so `location.pathname` was undefined and
// routing code calling `.split()` on it threw. Found by manual testing of the
// 9.6.1 demo: going Back onto the document's own entry fires popstate with null
// state, the page falls back to reading the route out of the URL, and that is
// where it died.
TEST(ScriptEngineTest, LocationExposesTheUrlComponentsPagesRead) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://app.test:8443/m9/detail/42?sort=new&page=2#comments");

    const auto result = engine->eval(
        "function check(n, a, b) { if (a !== b) throw new Error(n + ': got ' + a + ' want ' + b); }"
        "check('href', location.href, 'https://app.test:8443/m9/detail/42?sort=new&page=2#comments');"
        "check('protocol', location.protocol, 'https:');"
        "check('host', location.host, 'app.test:8443');"
        "check('hostname', location.hostname, 'app.test');"
        "check('port', location.port, '8443');"
        // The one the demo actually needed: no query, no fragment.
        "check('pathname', location.pathname, '/m9/detail/42');"
        "check('search', location.search, '?sort=new&page=2');"
        "check('hash', location.hash, '#comments');"
        "check('origin', location.origin, 'https://app.test:8443');"
        // The idiom that threw before this fix.
        "check('split', location.pathname.split('/detail/')[1], '42');"
        "check('toString', String(location), location.href);"
        "true;",
        "inline");
    EXPECT_TRUE(result.ok) << result.error;
}

// A default port reports empty, which is what a browser does — a page comparing
// location.port to '' must not see '443'.
TEST(ScriptEngineTest, LocationOmitsADefaultPortAndHandlesABareRoot) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/m9");

    ASSERT_TRUE(engine
                    ->eval("function check(n, a, b) { if (a !== b) throw new Error(n + ': got ' + a); }"
                           "check('port', location.port, '');"
                           "check('host', location.host, 'example.dev');"
                           "check('origin', location.origin, 'https://example.dev');"
                           "check('pathname', location.pathname, '/m9');"
                           "check('search', location.search, '');"
                           "check('hash', location.hash, '');"
                           "true;",
                           "inline")
                    .ok);

    // A URL with no path at all still reports "/" rather than an empty string,
    // so `location.pathname.split(...)` is safe on every page.
    engine->set_location("https://example.dev");
    EXPECT_TRUE(engine->eval("if (location.pathname !== '/') throw new Error(location.pathname);", "inline").ok);
}

// pathname must track pushState, since that is where routing code reads it.
TEST(ScriptEngineTest, LocationComponentsFollowPushState) {
    Hummingbird::Core::ArenaAllocator arena(4096, 4);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);
    engine->set_location("https://example.dev/m9");

    ASSERT_TRUE(engine->eval("history.pushState({ id: 42 }, '', '/m9/detail/42?from=list');", "inline").ok);
    EXPECT_TRUE(engine
                    ->eval("if (location.pathname !== '/m9/detail/42') throw new Error(location.pathname);"
                           "if (location.search !== '?from=list') throw new Error(location.search);"
                           "true;",
                           "inline")
                    .ok);

    // And after a traversal back onto an entry with no state — the exact case
    // that produced the reported TypeError.
    EXPECT_TRUE(engine->apply_popstate("https://example.dev/m9", ""));
    EXPECT_TRUE(engine
                    ->eval("if (history.state !== null) throw new Error('state should be null here');"
                           "if (location.pathname !== '/m9') throw new Error(location.pathname);"
                           "if (location.pathname.split('/detail/')[1] !== undefined) throw new Error('route');"
                           "true;",
                           "inline")
                    .ok);
}

// --- scroll geometry (story 10.2.2) -----------------------------------------
//
// These go end to end on purpose: DOM -> style -> render tree -> layout -> host
// -> binding -> JS. The numbers only mean anything if they come from a box that
// was really laid out, and a host stubbed to return fixed values would assert
// that the binding can read a struct rather than that `el.scrollTop` reports
// where the pane actually is.
namespace {
struct ScrollScriptFixture {
    Hummingbird::Core::ArenaAllocator arena{65536, 32};
    Hummingbird::Test::TestGraphicsContext context;
    Hummingbird::Core::ArenaPtr<Hummingbird::DOM::Node> dom;
    std::unique_ptr<Hummingbird::Layout::RenderObject> render_tree;
    Hummingbird::Engine::DocumentScriptHost host;
    std::unique_ptr<Hummingbird::IScriptEngine> engine;

    void build(const std::string& body_html, const std::string& css) {
        const std::string document = "<html><body>" + body_html + "</body></html>";
        Hummingbird::Html::Parser parser(arena, document);
        auto parsed = parser.parse();
        dom = std::move(parsed.dom);

        Hummingbird::Css::Parser css_parser(css);
        auto sheet = css_parser.parse();
        Hummingbird::Css::StyleEngine style_engine;
        style_engine.apply(sheet, dom.get());

        Hummingbird::Layout::TreeBuilder builder;
        render_tree = builder.build(dom.get());
        render_tree->layout(context, Hummingbird::Layout::Rect{0, 0, 800, 600});

        host.reset(dom.get(), &arena);
        host.set_render_tree(render_tree.get());
        engine = Hummingbird::create_script_engine();
        engine->bind_host(&host);
    }

    // Runs `expression` and returns what it evaluated to, as a string, by
    // routing it back through an attribute the host can read.
    std::string eval_to_string(const std::string& expression) {
        const auto result = engine->eval(
            "document.getElementById('pane').setAttribute('data-out', String(" + expression + "));", "inline");
        EXPECT_TRUE(result.ok) << result.error;
        auto* pane = host.get_element_by_id("pane");
        EXPECT_NE(pane, nullptr);
        return pane ? host.get_attribute(pane, "data-out") : std::string{};
    }
};
}  // namespace

TEST(ScriptEngineTest, ViewportScrollTargetsDocumentAndBubblesToWindowOnce) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'></div>", "");
    const auto setup = fixture.engine->eval(R"JS(
        var log = [], saved;
        function record(tag, current, phase) {
            return function(e) {
                saved = e;
                log.push(tag + ':' + (e.target === document && e.currentTarget === current &&
                    this === current && e.eventPhase === phase && e.bubbles && !e.cancelable));
                e.preventDefault();
            };
        }
        window.addEventListener('scroll', record('window-capture', window, 1), true);
        document.addEventListener('scroll', record('document-first', document, 2));
        document.addEventListener('scroll', record('document-capture', document, 2), true);
        window.addEventListener('scroll', record('window-bubble', window, 3));
    )JS",
                                            "inline");
    ASSERT_TRUE(setup.ok) << setup.error;
    ASSERT_TRUE(fixture.engine->dispatch_scroll_event(nullptr));
    EXPECT_EQ(fixture.eval_to_string("log.join(',')"),
              "window-capture:true,document-capture:true,document-first:true,window-bubble:true");
    EXPECT_EQ(fixture.eval_to_string("saved.target === document && saved.currentTarget === null && "
                                     "saved.eventPhase === 0 && !saved.defaultPrevented"),
              "true");
}

TEST(ScriptEngineTest, ElementScrollCapturesThroughWindowWithoutBubbling) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='parent'><div id='pane'></div></div>", "");
    const auto setup = fixture.engine->eval(R"JS(
        var log = [], pane = document.getElementById('pane'), parent = document.getElementById('parent');
        function record(tag, current, phase) {
            return function(e) {
                log.push(tag + ':' + (e.target === pane && e.currentTarget === current &&
                    e.eventPhase === phase && !e.bubbles && !e.cancelable));
            };
        }
        window.addEventListener('scroll', record('window-capture', window, 1), true);
        document.addEventListener('scroll', record('document-capture', document, 1), true);
        parent.addEventListener('scroll', record('parent-capture', parent, 1), true);
        pane.addEventListener('scroll', record('pane', pane, 2));
        window.addEventListener('scroll', record('window-bubble', window, 3));
        document.addEventListener('scroll', record('document-bubble', document, 3));
        parent.addEventListener('scroll', record('parent-bubble', parent, 3));
    )JS",
                                            "inline");
    ASSERT_TRUE(setup.ok) << setup.error;
    ASSERT_TRUE(fixture.engine->dispatch_scroll_event(fixture.host.get_element_by_id("pane")));
    EXPECT_EQ(fixture.eval_to_string("log.join(',')"),
              "window-capture:true,document-capture:true,parent-capture:true,pane:true");
}

TEST(ScriptEngineTest, ViewportScrollPropagationStopsAtWindowCaptureAndDocumentTarget) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'></div>", "");
    const auto setup = fixture.engine->eval(R"JS(
        var log = [], mode = '';
        window.addEventListener('scroll', function(e) {
            log.push('window-first');
            if (mode === 'capture-stop') e.stopPropagation();
            if (mode === 'capture-immediate') e.stopImmediatePropagation();
        }, true);
        window.addEventListener('scroll', function() { log.push('window-second'); }, true);
        document.addEventListener('scroll', function(e) {
            log.push('document-first');
            if (mode === 'target-stop') e.stopPropagation();
            if (mode === 'target-immediate') e.stopImmediatePropagation();
        });
        document.addEventListener('scroll', function() { log.push('document-second'); });
        document.addEventListener('scroll', function(e) {
            log.push('document-capture');
            if (mode === 'target-capture-stop') e.stopPropagation();
            if (mode === 'target-capture-immediate') e.stopImmediatePropagation();
        }, true);
        document.addEventListener('scroll', function() { log.push('document-capture-second'); }, true);
        window.addEventListener('scroll', function() { log.push('window-bubble'); });
    )JS",
                                            "inline");
    ASSERT_TRUE(setup.ok) << setup.error;
    const auto dispatch = [&](const std::string& mode, const std::string& expected) {
        ASSERT_TRUE(fixture.engine->eval("log = []; mode = '" + mode + "';", "inline").ok);
        ASSERT_TRUE(fixture.engine->dispatch_scroll_event(nullptr));
        EXPECT_EQ(fixture.eval_to_string("log.join(',')"), expected) << mode;
    };
    dispatch("capture-stop", "window-first,window-second");
    dispatch("capture-immediate", "window-first");
    dispatch("target-stop",
             "window-first,window-second,document-capture,document-capture-second,document-first,document-second");
    dispatch("target-immediate", "window-first,window-second,document-capture,document-capture-second,document-first");
    dispatch("target-capture-stop", "window-first,window-second,document-capture,document-capture-second");
    dispatch("target-capture-immediate", "window-first,window-second,document-capture");
}

TEST(ScriptEngineTest, DetachedEventPathsStayWithinTheirTreeAfterRemoval) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'></div><div id='parent'><div id='removable'></div></div>", "");
    EXPECT_TRUE(fixture.host.is_connected(fixture.dom.get()));
    EXPECT_TRUE(fixture.host.is_connected(fixture.host.get_element_by_id("pane")));
    EXPECT_FALSE(fixture.host.is_connected(nullptr));
    const auto result = fixture.engine->eval(R"JS(
        var log = [], saved, expectedTarget;
        function record(tag) {
            return function(e) {
                saved = e;
                log.push(tag + ':' + e.eventPhase + ':' + (e.target === expectedTarget && e.currentTarget === this));
            };
        }
        window.addEventListener('local', record('window-capture'), true);
        window.addEventListener('local', record('window-bubble'));
        document.addEventListener('local', record('document-capture'), true);
        document.addEventListener('local', record('document-bubble'));
        var detached = document.createElement('div'), child = document.createElement('span');
        detached.appendChild(child);
        detached.addEventListener('local', record('root-capture'), true);
        detached.addEventListener('local', record('root-bubble'));
        child.addEventListener('local', record('child'));
        expectedTarget = child;
        child.dispatchEvent({ type: 'local', bubbles: true });
        var childLog = log.join(',');
        log = []; expectedTarget = detached;
        detached.dispatchEvent({ type: 'local', bubbles: true });
        var rootLog = log.join(',');
        var pane = document.getElementById('removable');
        pane.addEventListener('local', record('pane'));
        log = []; expectedTarget = pane;
        pane.dispatchEvent({ type: 'local', bubbles: true });
        var connectedLog = log.join(',');
        document.getElementById('parent').removeChild(pane);
        log = [];
        pane.dispatchEvent({ type: 'local', bubbles: true });
    )JS",
                                             "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(fixture.eval_to_string("childLog"), "root-capture:1:true,child:2:true,root-bubble:3:true");
    EXPECT_EQ(fixture.eval_to_string("rootLog"), "root-capture:2:true,root-bubble:2:true");
    EXPECT_EQ(fixture.eval_to_string("connectedLog"),
              "window-capture:1:true,document-capture:1:true,pane:2:true,document-bubble:3:true,window-bubble:3:true");
    EXPECT_EQ(fixture.eval_to_string("log.join(',')"), "pane:2:true");
    EXPECT_EQ(fixture.eval_to_string("saved.eventPhase === 0 && saved.currentTarget === null"), "true");
}

TEST(ScriptEngineTest, DirectWindowDispatchHasNoDocumentAncestor) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'></div>", "");
    const auto result = fixture.engine->eval(R"JS(
        var log = [], saved;
        document.addEventListener('direct', function() { log.push('document-capture'); }, true);
        document.addEventListener('direct', function() { log.push('document-bubble'); });
        window.addEventListener('direct', function(e) {
            saved = e;
            log.push('window:' + (e.target === window && e.currentTarget === window && e.eventPhase === 2));
        });
        window.dispatchEvent({ type: 'direct', bubbles: true });
    )JS",
                                             "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(fixture.eval_to_string("log.join(',')"), "window:true");
    EXPECT_EQ(fixture.eval_to_string("saved.currentTarget === null && saved.eventPhase === 0"), "true");
}

TEST(ScriptEngineTest, DocumentLoadDoesNotPropagateToWindow) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'></div>", "");
    const auto result = fixture.engine->eval(R"JS(
        var log = [], pane = document.getElementById('pane'), expectedTarget;
        function record(tag) {
            return function(e) {
                log.push(tag + ':' + e.eventPhase + ':' + (e.target === expectedTarget && e.currentTarget === this));
            };
        }
        ['load', 'ordinary'].forEach(function(type) {
            window.addEventListener(type, record('window-capture'), true);
            window.addEventListener(type, record('window-bubble'));
            document.addEventListener(type, record('document-capture'), true);
            document.addEventListener(type, record('document-bubble'));
        });
        pane.addEventListener('load', record('pane'));
        expectedTarget = document;
        document.dispatchEvent({ type: 'load', bubbles: true });
        var documentLoad = log.join(',');
        log = []; expectedTarget = pane;
        pane.dispatchEvent({ type: 'load', bubbles: true });
        var elementLoad = log.join(',');
        log = []; expectedTarget = document;
        document.dispatchEvent({ type: 'ordinary', bubbles: true });
    )JS",
                                             "inline");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(fixture.eval_to_string("documentLoad"), "document-capture:2:true,document-bubble:2:true");
    EXPECT_EQ(fixture.eval_to_string("elementLoad"), "document-capture:1:true,pane:2:true,document-bubble:3:true");
    EXPECT_EQ(fixture.eval_to_string("log.join(',')"),
              "window-capture:1:true,document-capture:2:true,document-bubble:2:true,window-bubble:3:true");
}

TEST(ScriptEngineTest, ScrollMetricsReportTheLaidOutBox) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    // clientHeight is the visible content box; scrollHeight includes the
    // overflow. Their difference IS the scroll range, which is the arithmetic
    // every "am I at the bottom" check on the web is built from.
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').clientHeight"), "100");
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').scrollHeight"), "500");
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').clientWidth"), "200");
    // Nothing has scrolled yet.
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').scrollTop"), "0");
}

TEST(ScriptEngineTest, ClientAndScrollMetricsUseThePaddingBox) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { width: 100px; height: 100px; padding: 10px; border: 2px solid; overflow: auto; }"
                  "#tall { width: 200px; height: 500px; }");

    // CSSOM client dimensions include padding and exclude borders. The scroll
    // extent starts from that same padding box, then adds the overflow range.
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').clientWidth"), "120");
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').clientHeight"), "120");
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').scrollWidth"), "220");
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('pane').scrollHeight"), "520");
}

TEST(ScriptEngineTest, WritingScrollTopMovesThePaneAndReadsBack) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    EXPECT_EQ(fixture.eval_to_string("(document.getElementById('pane').scrollTop = 120, "
                                     "document.getElementById('pane').scrollTop)"),
              "120");

    // And the ENGINE moved, not just the number: the binding is only useful if
    // the pane it reports on actually scrolled.
    auto* pane = fixture.host.get_element_by_id("pane");
    ASSERT_NE(pane, nullptr);
    EXPECT_FLOAT_EQ(fixture.host.scroll_metrics(pane).scroll_top, 120.0f);
}

// `el.scrollTop = 1e9` is how a page scrolls a log or a chat pane to the
// bottom. It must land at the maximum rather than storing an impossible offset
// that later reads report back.
TEST(ScriptEngineTest, AnOversizedScrollTopClampsToTheBottom) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    // 500 of content in 100 of viewport leaves 400 of travel.
    EXPECT_EQ(fixture.eval_to_string("(document.getElementById('pane').scrollTop = 1e9, "
                                     "document.getElementById('pane').scrollTop)"),
              "400");
}

// The two axes share one host call, so writing one must not reset the other.
TEST(ScriptEngineTest, TheTwoScrollAxesAreIndependent) {
    ScrollScriptFixture fixture;
    // The horizontal overflow comes from `white-space: nowrap` text rather than
    // an explicit `width`. That began as a workaround — an explicit width wider
    // than its container used to be clamped to fit — but
    // T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1 is fixed, so this fixture is now a choice
    // rather than a constraint: long unwrapped text is how real pages get a
    // horizontal scrollbar (code blocks and URLs), and the explicit-width route
    // is covered by ClientAndScrollMetricsUseThePaddingBox above.
    fixture.build(
        "<div id='pane'><div id='wide'>aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</div>"
        "<div id='tall'></div></div>",
        "#pane { width: 100px; height: 100px; overflow: auto; }"
        "#wide { white-space: nowrap; }"
        "#tall { height: 500px; }");

    // Both axes genuinely overflow, or the case proves nothing.
    ASSERT_EQ(fixture.eval_to_string("document.getElementById('pane').scrollWidth > "
                                     "document.getElementById('pane').clientWidth"),
              "true");

    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollTop = 50;"
                                     "  p.scrollLeft = 70;"
                                     "  return p.scrollLeft + '/' + p.scrollTop;"
                                     "})()"),
              "70/50");

    // And in the other order, because "writes the field it was given" and
    // "preserves the field it was not" are different failures.
    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollLeft = 10;"
                                     "  p.scrollTop = 20;"
                                     "  return p.scrollLeft + '/' + p.scrollTop;"
                                     "})()"),
              "10/20");
}

// A non-finite assignment is 0 per CSSOM, not "ignore the write". A page that
// computes an offset from an empty measurement gets NaN, and scrolling to the
// top is a far better answer than leaving the pane where it was and pretending.
TEST(ScriptEngineTest, ANonFiniteScrollTopBecomesZero) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollTop = 200;"
                                     "  p.scrollTop = NaN;"
                                     "  return p.scrollTop;"
                                     "})()"),
              "0");
}

// An element with no box reports 0 rather than undefined. `undefined` would
// poison arithmetic into NaN, turning a missing measurement into a wrong scroll
// position instead of a harmless one.
TEST(ScriptEngineTest, AnUnlaidOutElementReportsZeroNotUndefined) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='gone'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#gone { display: none; }");

    EXPECT_EQ(fixture.eval_to_string("typeof document.getElementById('gone').scrollHeight"), "number");
    EXPECT_EQ(fixture.eval_to_string("document.getElementById('gone').scrollHeight"), "0");
}

// --- window scroll surface + scrollIntoView (10.2.2) -------------------------

// `window.scrollY` must read the same position the page is actually at, which
// is why it goes through the same host call as `el.scrollTop` rather than a
// second source of truth that can drift.
TEST(ScriptEngineTest, WindowScrollReadsThePageThroughTheSameHostCall) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>", "#tall { height: 2000px; }");

    // The root box is the viewport scroll container (story 10.2.1.1).
    fixture.render_tree->set_visible_size_override(800, 600);
    fixture.render_tree->set_scroll_offset(Hummingbird::Layout::Point{0.0f, 250.0f});

    EXPECT_EQ(fixture.eval_to_string("window.scrollY"), "250");
    // The legacy spelling is an alias, not an omission — shipped code still uses it.
    EXPECT_EQ(fixture.eval_to_string("window.pageYOffset"), "250");
    EXPECT_EQ(fixture.eval_to_string("window.scrollX"), "0");
}

// `scrollTo({top})` must not reset the axis it was not given. The dictionary
// form is what modern code writes, and an engine that only understood the
// positional form would scroll to NaN — silently, and to the top.
TEST(ScriptEngineTest, ScrollToAcceptsBothArgumentForms) {
    ScrollScriptFixture fixture;
    fixture.build(
        "<div id='pane'><div id='wide'>aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</div>"
        "<div id='tall'></div></div>",
        "#pane { width: 100px; height: 100px; overflow: auto; }"
        "#wide { white-space: nowrap; }"
        "#tall { height: 500px; }");

    // Positional form.
    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollTo(30, 40);"
                                     "  return p.scrollLeft + '/' + p.scrollTop;"
                                     "})()"),
              "30/40");

    // Dictionary form naming ONE axis: the other must hold its value.
    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollTo({ top: 90 });"
                                     "  return p.scrollLeft + '/' + p.scrollTop;"
                                     "})()"),
              "30/90");

    // scrollBy is relative to where it already is.
    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollBy({ top: 10, left: 5 });"
                                     "  return p.scrollLeft + '/' + p.scrollTop;"
                                     "})()"),
              "35/100");
}

// `behavior: 'smooth'` must not make the call fail. There is no animation clock
// here, so the jump is instant — but landing in the right place beats refusing.
TEST(ScriptEngineTest, SmoothBehaviourIsAcceptedAndJumps) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='tall'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#tall { height: 500px; }");

    EXPECT_EQ(fixture.eval_to_string("(function () {"
                                     "  var p = document.getElementById('pane');"
                                     "  p.scrollTo({ top: 200, behavior: 'smooth' });"
                                     "  return p.scrollTop;"
                                     "})()"),
              "200");
}

// scrollIntoView scrolls the element's OWN scroll container. This is the
// Wikipedia table-of-contents shape: the article sits in a pane, and scrolling
// the document instead would move nothing the reader can see.
TEST(ScriptEngineTest, ScrollIntoViewMovesTheNearestScrollContainer) {
    ScrollScriptFixture fixture;
    // Trailing content matters: without something BELOW the target there is not
    // enough travel to bring it to the top, and the pane would stop at its
    // maximum instead — which is the separate case pinned below.
    fixture.build("<div id='pane'><div id='spacer'></div><div id='target'>here</div><div id='tail'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#spacer { height: 400px; }"
                  "#target { height: 20px; }"
                  "#tail { height: 300px; }");

    auto* pane = fixture.host.get_element_by_id("pane");
    ASSERT_NE(pane, nullptr);
    ASSERT_FLOAT_EQ(fixture.host.scroll_metrics(pane).scroll_top, 0.0f);

    const auto result = fixture.engine->eval("document.getElementById('target').scrollIntoView();", "inline");
    ASSERT_TRUE(result.ok) << result.error;

    // The target starts 400px down, so the pane scrolls exactly that far to put
    // it at the start edge — `block: "start"`, scrollIntoView's default.
    EXPECT_FLOAT_EQ(fixture.host.scroll_metrics(pane).scroll_top, 400.0f);
}

// A target near the END cannot be aligned to the top: there is not enough
// content below it to scroll that far. The container stops at its maximum and
// the target is visible anyway, which is what a browser does — the alternative,
// storing an offset past the end, would show blank space.
TEST(ScriptEngineTest, ScrollIntoViewClampsWhenTheTargetCannotReachTheTop) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='spacer'></div><div id='target'>here</div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#spacer { height: 400px; }"
                  "#target { height: 20px; }");

    const auto result = fixture.engine->eval("document.getElementById('target').scrollIntoView();", "inline");
    ASSERT_TRUE(result.ok) << result.error;

    auto* pane = fixture.host.get_element_by_id("pane");
    ASSERT_NE(pane, nullptr);
    const auto metrics = fixture.host.scroll_metrics(pane);
    // 420 of content in 100 of viewport leaves 320 of travel, and that is where
    // it lands.
    EXPECT_FLOAT_EQ(metrics.scroll_top, metrics.scroll_height - metrics.client_height);
    EXPECT_FLOAT_EQ(metrics.scroll_top, 320.0f);
    // What actually matters: the target is inside the visible box afterwards.
    const float target_top = 400.0f - metrics.scroll_top;
    EXPECT_GE(target_top, 0.0f);
    EXPECT_LE(target_top + 20.0f, metrics.client_height);
}

// An element already visible must not move anything: scrollIntoView aligns to
// the start edge, and a target at the top is already there.
TEST(ScriptEngineTest, ScrollIntoViewOnAVisibleElementIsANoOp) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'><div id='target'>here</div><div id='spacer'></div></div>",
                  "#pane { width: 200px; height: 100px; overflow: auto; }"
                  "#target { height: 20px; }"
                  "#spacer { height: 400px; }");

    const auto result = fixture.engine->eval("document.getElementById('target').scrollIntoView();", "inline");
    ASSERT_TRUE(result.ok) << result.error;

    auto* pane = fixture.host.get_element_by_id("pane");
    ASSERT_NE(pane, nullptr);
    EXPECT_FLOAT_EQ(fixture.host.scroll_metrics(pane).scroll_top, 0.0f);
}

TEST(ScriptEngineTest, ScrollingElementIsReadonlyAndUsesTheM10DocumentSelectionPolicy) {
    // M10 has no parser document-mode state: all three use the live html root.
    const std::string doctypes[]{"<!doctype html>", "", "<!DOCTYPE HTML PUBLIC '-//W3C//DTD HTML 3.2 Final//EN'>"};
    for (const auto& doctype : doctypes) {
        SCOPED_TRACE(doctype);
        Hummingbird::Core::ArenaAllocator arena(16384, 4);
        const std::string html = doctype + "<html id='selected'><body><p>content</p></body></html>";
        Hummingbird::Html::Parser parser(arena, html);
        auto parsed = parser.parse();
        Hummingbird::Engine::DocumentScriptHost host;
        host.reset(parsed.dom.get(), &arena);
        auto engine = Hummingbird::create_script_engine();
        engine->bind_host(&host);
        auto result = engine->eval(R"JS(
            var original = document.scrollingElement;
            if (original !== document.documentElement || original !== document.getElementById('selected'))
                throw new Error('root wrapper identity');
            document.scrollingElement = document.body;
            if (document.scrollingElement !== original) throw new Error('writable alias');
            var descriptor = Object.getOwnPropertyDescriptor(document, 'scrollingElement');
            if (typeof descriptor.get !== 'function' || descriptor.set !== undefined)
                throw new Error('getter descriptor');
        )JS",
                                   "inline");
        EXPECT_TRUE(result.ok) << result.error;
        EXPECT_FALSE(engine->eval("'use strict'; document.scrollingElement = null;", "inline").ok);
    }
    auto engine = Hummingbird::create_script_engine();
    // Document is installed by the first non-null host bind, not construction.
    Hummingbird::Engine::DocumentScriptHost empty_host;
    engine->bind_host(&empty_host);
    EXPECT_TRUE(
        engine->eval("if (document.scrollingElement !== null) throw new Error('missing document');", "inline").ok);
    engine->bind_host(nullptr);
    EXPECT_TRUE(engine->eval("if (document.scrollingElement !== null) throw new Error('missing host');", "inline").ok);
}

TEST(ScriptEngineTest, ScrollingElementRetiresRemovedRootsAndDoesNotAliasOtherHtmlOrBodyBoxes) {
    ScrollScriptFixture fixture;
    fixture.build("<div id='pane'></div>", "body { width:1400px; height:1000px; }");
    auto* root = fixture.render_tree.get();
    root->set_visible_size_override(300.0f, 200.0f);
    int viewport_writes = 0;
    fixture.host.set_viewport_scroll_sink([&](Hummingbird::Layout::Point point) {
        ++viewport_writes;
        root->set_scroll_offset(point);
    });
    auto* selected = fixture.host.document_part(Hummingbird::IScriptHost::DocumentPart::ScrollingElement);
    ASSERT_NE(selected, nullptr);
    ASSERT_TRUE(
        fixture.engine->eval("var savedRoot = document.scrollingElement; savedRoot.scrollTo(120,80);", "inline").ok);
    ASSERT_EQ(viewport_writes, 1) << "the viewport route must be live before isolation checks";
    EXPECT_EQ(fixture.eval_to_string("document.scrollingElement.scrollLeft === window.scrollX && "
                                     "document.scrollingElement.scrollTop === window.scrollY && "
                                     "document.scrollingElement.clientWidth === 300 && "
                                     "document.scrollingElement.clientHeight === 200 && "
                                     "document.scrollingElement.scrollWidth === 1400 && "
                                     "document.scrollingElement.scrollHeight === 1000"),
              "true");
    auto* body = fixture.host.document_part(Hummingbird::IScriptHost::DocumentPart::Body);
    ASSERT_NE(body, nullptr);
    auto* nested_html = fixture.host.create_element("html");
    ASSERT_EQ(fixture.host.append_child(body, nested_html), nested_html);
    EXPECT_FALSE(fixture.host.scroll_metrics(nested_html).laid_out);
    EXPECT_FLOAT_EQ(fixture.host.scroll_metrics(body).client_width, 1400.0f);
    fixture.host.set_scroll_position(body, 20.0f, 30.0f);
    fixture.host.set_scroll_position(nested_html, 20.0f, 30.0f);
    EXPECT_EQ(viewport_writes, 1);
    EXPECT_FLOAT_EQ(root->scroll_offset().x, 120.0f);
    EXPECT_FLOAT_EQ(root->scroll_offset().y, 80.0f);

    auto* parent = fixture.host.parent_node(selected);
    ASSERT_EQ(fixture.host.remove_child(parent, selected), selected);
    EXPECT_TRUE(
        fixture.engine->eval("if (document.scrollingElement !== null) throw new Error('removed root');", "inline").ok);
    // The old render tree can still exist until the mutation pass; its html
    // box must already have ordinary metrics instead of the viewport override.
    EXPECT_NE(fixture.host.scroll_metrics(selected).client_width, 300.0f);
    EXPECT_TRUE(fixture.engine->eval("savedRoot.scrollTo(50,60);", "inline").ok);
    EXPECT_EQ(viewport_writes, 1);

    auto* replacement = fixture.host.create_element("html");
    ASSERT_EQ(fixture.host.append_child(parent, replacement), replacement);
    EXPECT_TRUE(fixture.engine
                    ->eval("if (document.scrollingElement !== document.documentElement || "
                           "document.scrollingElement === savedRoot) throw new Error('replacement root');",
                           "inline")
                    .ok);
    fixture.host.set_scroll_position(replacement, 160.0f, 90.0f);
    EXPECT_EQ(viewport_writes, 2);
    EXPECT_FLOAT_EQ(root->scroll_offset().x, 160.0f);
    EXPECT_FLOAT_EQ(root->scroll_offset().y, 90.0f);
    fixture.host.set_render_tree(nullptr);
    EXPECT_FALSE(fixture.host.scroll_metrics(selected).laid_out);
}

// A fetch body is data. Both directions went through NUL-terminated string
// calls, so a body carrying a NUL byte was cut short at it — silently, with a
// plausible-looking prefix delivered in its place.
TEST(ScriptEngineTest, FetchBodiesKeepEmbeddedNulBytesInBothDirections) {
    Hummingbird::Core::ArenaAllocator arena(1024, 1);
    auto root = Hummingbird::DOM::Element::create(arena, "div");
    auto out = Hummingbird::DOM::Element::create(arena, "div");
    out->set_attribute("id", "out");
    root->append_child(std::move(out));

    Hummingbird::Engine::DocumentScriptHost host;
    host.reset(root.get(), &arena);
    std::vector<Hummingbird::ScriptFetchRequest> requests;
    host.set_url_resolver([](std::string_view relative) { return "https://example.test" + std::string(relative); });
    host.set_fetch_sink([&](const Hummingbird::ScriptFetchRequest& request) -> std::uint64_t {
        requests.push_back(request);
        return requests.size();
    });

    auto engine = Hummingbird::create_script_engine();
    ASSERT_NE(engine, nullptr);
    engine->bind_host(&host);

    auto result = engine->eval(
        "fetch('/upload', {method: 'POST', body: 'a\\u0000b'}).then(function (r) { return r.text(); })"
        ".then(function (t) {"
        "  document.getElementById('out').setAttribute('data-len', String(t.length));"
        "  document.getElementById('out').setAttribute('data-last', t.charAt(t.length - 1));"
        "});",
        "inline");
    ASSERT_TRUE(result.ok) << result.error;

    ASSERT_EQ(requests.size(), 1u);
    EXPECT_EQ(requests[0].body, std::string("a\0b", 3)) << "the request body was cut at its NUL";

    Hummingbird::ScriptFetchResponse response;
    response.id = 1;
    response.status = 200;
    response.url = "https://example.test/upload";
    response.body = std::string("x\0yz", 4);
    ASSERT_TRUE(engine->settle_fetch(response));

    auto* found = host.get_element_by_id("out");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(host.get_attribute(found, "data-len"), "4") << "the response body was cut at its NUL";
    EXPECT_EQ(host.get_attribute(found, "data-last"), "z");
}
