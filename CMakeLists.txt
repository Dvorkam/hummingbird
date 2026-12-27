cmake_minimum_required(VERSION 3.20)
project(Hummingbird VERSION 0.9.0)

# Single source of truth for the version: generate a header from PROJECT_VERSION
# so the User-Agent (and anything else) tracks the real version automatically
# instead of drifting. Change the version above and everything follows.
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core/Version.h.in
    ${CMAKE_BINARY_DIR}/generated/core/Version.h
    @ONLY)

# Set C++ standard to C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Treat source and execution charset as UTF-8 on MSVC (matches Clang/GCC behavior),
# so \uXXXX narrow literals do not get re-encoded into the local codepage.
if(MSVC)
    add_compile_options(/utf-8)
endif()

set(HB_LOG_LEVEL "ERROR" CACHE STRING "Log level: OFF, ERROR, WARN, INFO, DEBUG")
set_property(CACHE HB_LOG_LEVEL PROPERTY STRINGS OFF ERROR WARN INFO DEBUG)

# Parser fuzzing (story 7.5.3). When ON (clang only), instrument the whole build
# with coverage + AddressSanitizer so bugs inside the parsers themselves are
# caught; the libFuzzer targets in tests/ then link the fuzzer driver. Kept
# project-wide (not just the fuzz target) via -fsanitize=fuzzer-no-link so the
# parser libraries are instrumented too.
option(HB_ENABLE_FUZZING "Build libFuzzer parser fuzz targets (requires clang -fsanitize=fuzzer)" OFF)
if(HB_ENABLE_FUZZING)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "HB_ENABLE_FUZZING requires Clang (got ${CMAKE_CXX_COMPILER_ID}); -fsanitize=fuzzer is Clang-only.")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link,address -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address)
endif()

# AddressSanitizer (T-CI-ASAN-LEG-1). Separate from HB_ENABLE_FUZZING, which
# turns ASan on as a side effect of instrumenting the parsers for libFuzzer and
# is Clang-only; this one runs the ordinary test suite under ASan on whatever
# compiler is to hand, which on Windows is MSVC.
#
# **Why this exists at all.** The DOM lives in an arena, and an arena reset only
# rewinds an offset — freed storage stays mapped and reads back plausible data.
# So a use-after-free here is silently benign in a normal build and becomes a
# real fault only under a different allocator, a different platform, or memory
# pressure. The motivating case: `DocumentPipeline::reset` must tear down
# scripting BEFORE the DOM arena, and reversing those two lines was verified to
# make **no test fail out of 1121**. That is the worst shape a bug can have.
option(HB_ENABLE_ASAN "Build and run the test suite under AddressSanitizer" OFF)
if(HB_ENABLE_ASAN)
    if(HB_ENABLE_FUZZING)
        message(FATAL_ERROR "HB_ENABLE_ASAN and HB_ENABLE_FUZZING both add -fsanitize=address; enable one.")
    endif()
    if(MSVC)
        # /Zi so a report carries symbols rather than raw addresses. MSVC's ASan
        # cannot coexist with incremental linking or with Debug's /RTC checks.
        add_compile_options(/fsanitize=address /Zi)
        add_link_options(/INCREMENTAL:NO /DEBUG)
        string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    else()
        # UBSan rides along on the compilers that have it: it is nearly free once
        # a sanitized build exists, and it catches a different class entirely.
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

string(TOUPPER "${HB_LOG_LEVEL}" HB_LOG_LEVEL_UPPER)
set(HB_LOG_LEVEL_NUM 1)
if(HB_LOG_LEVEL_UPPER STREQUAL "OFF")
    set(HB_LOG_LEVEL_NUM 0)
elseif(HB_LOG_LEVEL_UPPER STREQUAL "ERROR")
    set(HB_LOG_LEVEL_NUM 1)
elseif(HB_LOG_LEVEL_UPPER STREQUAL "WARN")
    set(HB_LOG_LEVEL_NUM 2)
elseif(HB_LOG_LEVEL_UPPER STREQUAL "INFO")
    set(HB_LOG_LEVEL_NUM 3)
elseif(HB_LOG_LEVEL_UPPER STREQUAL "DEBUG")
    set(HB_LOG_LEVEL_NUM 4)
else()
    message(FATAL_ERROR "Unknown HB_LOG_LEVEL: ${HB_LOG_LEVEL}")
endif()
add_compile_definitions(HB_LOG_LEVEL=${HB_LOG_LEVEL_NUM})

find_package(SDL2 REQUIRED)
find_package(SDL2_image CONFIG REQUIRED)
find_package(blend2d REQUIRED)
find_package(CURL REQUIRED)
find_package(qjs CONFIG REQUIRED)
find_package(lunasvg CONFIG REQUIRED)

# --- Style Library ---
add_library(Style STATIC
    src/style/parser/CssTokenizer.cpp
    src/style/parser/CssParser.cpp
    src/style/parser/CssValueUtils.cpp
    src/style/parser/StylesheetUrls.cpp
    src/style/registry/CssPropertyRegistry.cpp
    src/style/selector/NthPattern.cpp
    src/style/selector/SelectorMatcher.cpp
    src/style/compute/StyleDefaults.cpp
    src/style/compute/StyleEngine.cpp
    src/style/compute/StyleValueUtils.cpp
    src/style/compute/StylesheetSource.cpp
    src/style/compute/apply/ApplyBackground.cpp
    src/style/compute/apply/ApplyColorUtils.cpp
    src/style/compute/apply/ApplyLayout.cpp
    src/style/compute/apply/ApplyText.cpp
    src/style/compute/apply/PropertyApplier.cpp
)
target_include_directories(Style
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# --- Core Library ---
# This library will contain the abstract interfaces and platform-independent logic.
add_library(Core STATIC
    src/core/ArenaAllocator.cpp
    src/core/BookmarkStore.cpp
    src/core/dom/DomFactory.cpp
    src/core/net/BrowserIdentity.cpp
    src/core/net/FetchMetadata.cpp
    src/core/net/CacheControl.cpp
    src/core/net/Cookie.cpp
    src/core/net/Cors.cpp
    src/core/net/CookieJar.cpp
    src/core/net/HttpCache.cpp
    src/core/net/HttpHeaders.cpp
    src/core/net/IdentityPolicyStore.cpp
    src/core/net/Origin.cpp
    src/core/net/PublicSuffix.cpp
    src/core/net/Referrer.cpp
    src/core/net/RequestFilter.cpp
    src/core/net/StorageArea.cpp
    src/core/net/StorageManager.cpp
    src/core/utils/AssetLoader.cpp
    src/core/utils/AssetPath.cpp
    src/core/utils/DataUrl.cpp
    src/core/utils/Log.cpp
    src/core/utils/PathEncoding.cpp
    src/core/utils/ProfilePath.cpp
    src/core/utils/TextEditBuffer.cpp
    src/core/utils/UnicodeCase.cpp
    src/core/utils/Url.cpp
)
target_include_directories(Core
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated
)

# --- Platform Library ---
# This library will contain the platform-specific implementations (e.g., SDL2, Blend2D).
add_library(Platform STATIC
    src/platform/graphics/SDLWindow.cpp
    src/platform/graphics/SDLGraphicsContext.cpp
    src/platform/graphics/SDLOffscreenGraphicsContext.cpp
    src/platform/graphics/Blend2DFontCache.cpp
    src/platform/graphics/SDLInputTranslation.cpp
    src/platform/net/CurlNetwork.cpp
    src/platform/net/CurlTlsConfig.cpp
    src/platform/net/StubNetwork.cpp
    src/platform/net/NetworkFactory.cpp
    src/platform/decoders/SDLImageDecoder.cpp
    src/platform/decoders/SvgImageDecoder.cpp
    src/platform/decoders/ImageDecodeUtils.cpp
    src/platform/decoders/CompositeImageDecoder.cpp
    src/platform/decoders/ImageDecoderFactory.cpp
    src/platform/resources/FileResourceProvider.cpp
    src/platform/resources/ResourceProviderFactory.cpp
    src/platform/graphics/SDLWindowFactory.cpp
    src/platform/net/NetworkThreadPool.cpp
    src/platform/script/NullScriptEngine.cpp
    src/platform/script/QuickJSScriptEngine.cpp
    src/platform/script/ScriptEngineFactory.cpp
)
target_include_directories(Platform
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(Platform PUBLIC Core SDL2::SDL2
    $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,SDL2_image::SDL2_image-static>
    blend2d::blend2d CURL::libcurl qjs lunasvg::lunasvg)

# --- HTML Parser Library ---
add_library(Html STATIC
    src/html/HtmlTokenizer.cpp
    src/html/HtmlParser.cpp
    src/html/HtmlEntityDecoder.cpp
)
target_include_directories(Html
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(Html PUBLIC Core)

# --- Layout Library ---
add_library(Layout STATIC
    src/layout/RenderObject.cpp
    src/layout/debug/LayoutInvariants.cpp
    src/layout/geometry/PositioningUtils.cpp
    src/layout/paint/StackingContext.cpp
    src/layout/RenderFactory.cpp
    src/layout/TreeBuilder.cpp
    src/layout/block/BlockBox.cpp
    src/layout/block/FloatLayoutUtils.cpp
    src/layout/flex/FlexBox.cpp
    src/layout/grid/GridBox.cpp
    src/layout/flow/InlineBox.cpp
    src/layout/flow/TextBox.cpp
    src/layout/flow/TextMeasurer.cpp
    src/layout/flow/TextOverflowUtils.cpp
    src/layout/flow/TextDecorationUtils.cpp
    src/layout/flow/InlineLineBuilder.cpp
    src/layout/flow/FlowLayoutUtils.cpp
    src/layout/flow/inline/InlineLayoutUtils.cpp
    src/layout/geometry/metrics/IntrinsicProbe.cpp
    src/layout/formatting/RenderListItem.cpp
    src/layout/controls/RenderBreak.cpp
    src/layout/controls/RenderRule.cpp
    src/layout/controls/RenderSelect.cpp
    src/layout/replaced/RenderImage.cpp
    src/layout/replaced/RenderSvg.cpp
    src/layout/replaced/ReplacedSizingUtils.cpp
    src/layout/table/RenderTable.cpp
    src/layout/table/TableColumnLayout.cpp
    src/layout/table/TableBorderPainter.cpp
    src/layout/table/TableDebug.cpp
)
target_include_directories(Layout
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(Layout PUBLIC Core Style)

# --- Renderer Library ---
add_library(Renderer STATIC
    src/renderer/DisplayList.cpp
    src/renderer/Painter.cpp
    src/renderer/RenderCommandUtils.cpp
)
target_include_directories(Renderer
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(Renderer PUBLIC Layout)

# --- Engine Library ---
# This library owns document lifecycle and orchestration (parsing/style/layout/paint) without platform headers.
add_library(Engine STATIC
    src/engine/document/DocumentPipeline.cpp
    src/engine/document/DocumentInputController.cpp
    src/engine/document/DocumentInteraction.cpp
    src/engine/document/DocumentRenderer.cpp
    src/engine/document/DocumentStyleCoordinator.cpp
    src/engine/document/DocumentScripting.cpp
    src/engine/document/DocumentModel.cpp
    src/engine/document/DocumentLinkDiscovery.cpp
    src/engine/document/FormSubmissionBuilder.cpp
    src/engine/document/DocumentInputPainter.cpp
    src/engine/document/DocumentDebugDump.cpp
    src/engine/forms/FormActivation.cpp
    src/engine/forms/FormControls.cpp
    src/engine/document/DocumentInputUtils.cpp
    src/engine/document/DocumentNavigation.cpp
    src/engine/document/DocumentResources.cpp
    src/engine/document/DocumentPainter.cpp
    src/engine/extensions/ExtensionManifest.cpp
    src/engine/extensions/ExtensionLoader.cpp
    src/engine/extensions/ExtensionHost.cpp
    src/engine/extensions/ExtensionSettings.cpp
    src/engine/extensions/FilterRuleSet.cpp
    src/engine/script/DocumentScriptController.cpp
    src/engine/script/DocumentScriptHost.cpp
    src/engine/resources/NetworkErrorPage.cpp
    src/engine/resources/RedirectPolicy.cpp
    src/engine/resources/ResourceLoader.cpp
    src/engine/resources/ResourceRequestPlanner.cpp
    src/engine/resources/ResourceSecurityPolicy.cpp
    src/engine/tab/TabAnimationTicker.cpp
    src/engine/tab/Tab.cpp
    src/engine/tab/TabDocumentReadyPolicy.cpp
    src/engine/tab/TabManager.cpp
    src/engine/tab/NavigationLifecycle.cpp
    src/engine/tab/TabNavigationState.cpp
    src/engine/resources/ResourceStore.cpp
    src/engine/resources/ResourceUpdateProcessor.cpp
)
target_include_directories(Engine
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(Engine PUBLIC Core Html Layout Renderer Style)

# --- App Library ---
add_library(App
    src/app/BrowserApp.cpp
    src/app/CrashHandler.cpp
    src/app/BrowserApp.h
    src/app/BrowserChrome.cpp
    src/app/BrowserChrome.h
    src/app/BrowserEventRouter.cpp
    src/app/BrowserEventRouter.h
    src/app/ChromeEventRouter.cpp
    src/app/ChromeEventRouter.h
    src/app/DocumentEventRouter.cpp
    src/app/DocumentEventRouter.h
    src/app/ExtensionBootstrap.cpp
    src/app/ExtensionBootstrap.h
    src/app/HeadlessOptions.cpp
    src/app/HeadlessOptions.h
    src/app/HeadlessScreenshot.cpp
    src/app/HeadlessScreenshot.h
    src/app/RenderCoordinator.cpp
    src/app/RenderCoordinator.h
    src/app/TabController.cpp
    src/app/TabController.h
    src/app/TabStrip.cpp
    src/app/TabStrip.h
    src/app/UrlBar.cpp
    src/app/UrlBar.h
)
target_include_directories(App PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(App PUBLIC Platform Engine)
if(WIN32)
    # dbghelp symbolises the crash handler's stack trace. A fault address alone
    # was enough to find one bug (a var() cycle, by its STACK_OVERFLOW type);
    # a fault inside teardown needs the frames to be locatable at all.
    target_link_libraries(App PRIVATE dbghelp)
endif()

# --- App Executable ---
# This is the main application that brings everything together.
add_executable(Hummingbird
    src/app/main.cpp
)
if(WIN32)
    target_sources(Hummingbird PRIVATE src/app/hummingbird.rc)
endif()

target_link_libraries(Hummingbird PRIVATE App SDL2::SDL2main)

# --- Unit Testing ---
enable_testing()
add_subdirectory(tests)
