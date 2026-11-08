#pragma once

#include <SDL.h>
#include <SDL_events.h>

#include "core/platform_api/InputEvent.h"

namespace Hummingbird {
struct InputEvent;
}  // namespace Hummingbird

namespace Hummingbird::Platform::SDLInput {

bool translate_event(const SDL_Event& e, InputEvent& out);

// Takes events off SDL's queue until one translates, and returns it; false
// only once the queue is empty. SDL queues far more kinds of event than the
// port models -- mouse motion above all -- and a poll that answered "nothing"
// for the first untranslatable one ended the caller's drain loop there,
// leaving every key, click and wheel notch behind it for a later frame.
bool poll_translated_event(InputEvent& out);

}  // namespace Hummingbird::Platform::SDLInput
