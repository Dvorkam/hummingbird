#include "platform/graphics/SDLInputTranslation.h"

#include <SDL_events.h>
#include <SDL_keycode.h>
#include <SDL_scancode.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <utility>

#include "core/platform_api/InputEvent.h"

namespace {

// Only the event subsystem: SDL's queue works without a display, so this runs
// on a headless CI runner as it does on a desktop.
class SdlEventQueue : public testing::Test {
protected:
    void SetUp() override {
        ASSERT_EQ(SDL_InitSubSystem(SDL_INIT_EVENTS), 0) << SDL_GetError();
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    }
    void TearDown() override {
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }

    static void push_mouse_motion() {
        SDL_Event motion{};
        motion.type = SDL_MOUSEMOTION;
        ASSERT_EQ(SDL_PushEvent(&motion), 1) << SDL_GetError();
    }
    static void push_key_down(SDL_Keycode key) {
        SDL_Event down{};
        down.type = SDL_KEYDOWN;
        down.key.keysym.sym = key;
        ASSERT_EQ(SDL_PushEvent(&down), 1) << SDL_GetError();
    }
};

}  // namespace

// Mouse motion is the event SDL queues most and the port models not at all.
// A poll that reported "no event" on meeting one ended the browser's drain
// loop, so a key press queued behind the pointer moving waited for a later
// frame, one untranslatable event per frame.
TEST_F(SdlEventQueue, PollSkipsUntranslatableEventsToReachTheNextRealOne) {
    push_mouse_motion();
    push_mouse_motion();
    push_key_down(SDLK_a);

    Hummingbird::InputEvent out;
    ASSERT_TRUE(Hummingbird::Platform::SDLInput::poll_translated_event(out));
    EXPECT_EQ(out.type, Hummingbird::EventType::KeyDown);
    EXPECT_EQ(out.key.key, Hummingbird::Key::A);
}

// Up and Shift have no name in `Key`; the scancode is what tells them apart.
TEST_F(SdlEventQueue, KeysWithoutANameKeepTheirScancodeOnPressAndRelease) {
    const std::initializer_list<std::pair<SDL_Keycode, SDL_Scancode>> keys = {{SDLK_UP, SDL_SCANCODE_UP},
                                                                              {SDLK_LSHIFT, SDL_SCANCODE_LSHIFT}};
    for (const auto& [sym, scancode] : keys) {
        for (const auto type : {SDL_KEYDOWN, SDL_KEYUP}) {
            SDL_Event event{};
            event.type = type;
            event.key.keysym.sym = sym;
            event.key.keysym.scancode = scancode;
            ASSERT_EQ(SDL_PushEvent(&event), 1) << SDL_GetError();
        }
    }
    for (const auto& [sym, scancode] : keys) {
        for (const auto type : {Hummingbird::EventType::KeyDown, Hummingbird::EventType::KeyUp}) {
            Hummingbird::InputEvent out;
            ASSERT_TRUE(Hummingbird::Platform::SDLInput::poll_translated_event(out));
            EXPECT_EQ(out.type, type);
            EXPECT_EQ(out.key.key, Hummingbird::Key::Unknown);
            EXPECT_EQ(out.key.scancode, static_cast<std::uint16_t>(scancode)) << "sym " << sym;
        }
    }
}

TEST_F(SdlEventQueue, PollReportsNothingOnlyOnceTheQueueIsEmpty) {
    push_mouse_motion();

    Hummingbird::InputEvent out;
    EXPECT_FALSE(Hummingbird::Platform::SDLInput::poll_translated_event(out));
    EXPECT_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT), 0)
        << "the untranslatable event was consumed, not left to block the queue";
}
