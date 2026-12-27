#pragma once

namespace Hummingbird::App {

// Turns a silent process death into a logged line.
//
// This exists because the project has now lost two long debugging sessions to
// the same thing: the browser vanishing with no message, no stack and no last
// log line that meant anything. `T-CRASH-IMAGE-HEAVY-PAGE-1` was eventually
// traced to a use-after-free by decoding garbage integers as ASCII, and the
// Wikipedia crash of 2026-08-06 could not be located from its log at all —
// three runs died at the same point and the log simply stopped.
//
// A fault address and an exception code would have started both investigations
// instead of ending them. Installed by the application only, never by a library
// or a test binary, so it cannot interfere with the test runner's own crash
// reporting.
void install_crash_handler();

}  // namespace Hummingbird::App
