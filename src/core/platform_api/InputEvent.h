#pragma once

#include <cstdint>
#include <string>

namespace Hummingbird {

enum class EventType : uint8_t {
    None,
    Quit,
    TextInput,
    KeyDown,
    KeyUp,
    MouseDown,
    MouseUp,
    MouseWheel,
    Resize,
};

enum class Key : uint8_t {
    Unknown,

    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,

    // Digit row (unshifted). Kept contiguous so translation/key mapping can index
    // arithmetically, like the A..Z block above.
    Num0,
    Num1,
    Num2,
    Num3,
    Num4,
    Num5,
    Num6,
    Num7,
    Num8,
    Num9,

    // Space and the printable US punctuation keys (unshifted). `key`/`code` for
    // these is filled in by DocumentPipeline::key_fields (T-KEY-FIELDS-COVERAGE-1).
    Space,
    Minus,         // -
    Equals,        // =
    LeftBracket,   // [
    RightBracket,  // ]
    Backslash,     // backslash
    Semicolon,     // ;
    Quote,         // '
    Backquote,     // `
    Comma,         // ,
    Period,        // .
    Slash,         // /
    Tab,

    Backspace,
    Delete,
    Insert,
    Home,
    End,
    PageUp,
    PageDown,
    Left,
    Right,
    Enter,
    Escape,
    F1,
    F5,
};

enum class MouseButton : uint8_t {
    Unknown,
    Left,
    Middle,
    Right,
    X1,
    X2,
};

struct Modifiers {
    bool ctrl{false};
    bool shift{false};
    bool alt{false};
    bool meta{false};  // Windows key / Command key
};

struct InputEvent {
    EventType type{EventType::None};

    // Common modifier state for key-related events
    Modifiers mods{};

    struct {
        Key key{Key::Unknown};
        bool repeat{false};
        // Which physical key, as the platform numbers them; 0 when it does not say.
        // Tells apart the many keys that `key` has no name for (Shift, Up, a letter
        // with an accent): match a release to its press by this, never read meaning
        // into the number.
        std::uint16_t scancode{0};
    } key{};

    struct {
        std::string text;  // UTF-8 (like SDL_TEXTINPUT)
    } text{};

    struct {
        int x{0};
        int y{0};
        MouseButton button{MouseButton::Unknown};
        int clicks{1};  // 1 = single, 2 = double (SDL button.clicks)
    } mouse_button{};

    struct {
        float dx{0.0f};
        float dy{0.0f};
        // Where the pointer was. SDL2's wheel event carries only a delta, so
        // this is filled from the current mouse state at translation time — a
        // wheel turn belongs to whatever is UNDER the pointer (story 10.2.1.4),
        // and without a position it can only ever scroll the document.
        int x{0};
        int y{0};
    } wheel{};

    struct {
        int width{0};
        int height{0};
    } resize{};
};

}  // namespace Hummingbird
