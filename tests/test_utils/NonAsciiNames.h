#pragma once

#include <string>

// File and folder names for tests of non-ASCII paths, as UTF-8 and spelled
// with escapes so the source stays ASCII (a literal's bytes otherwise depend on
// how the compiler reads the file). The three cover the three ways a Windows
// narrow conversion goes wrong:
//   - e-acute is in the Western code page (1252): `path.string()` returns the
//     single byte 0xE9, which is not UTF-8;
//   - r-caron is not in 1252: `path.string()` throws and `getenv` best-fits
//     it to a plain "r";
//   - the emoji is outside the BMP: two UTF-16 units, four UTF-8 bytes.
namespace Hummingbird::Test {

inline const std::string kLatin1Name = "caf\xC3\xA9";                   // "cafe" with e-acute, U+00E9
inline const std::string kCzechName = std::string("\xC5\x99") + "epa";  // "repa" with r-caron, U+0159
inline const std::string kNonBmpName = "\xF0\x9F\x98\x80";              // U+1F600

// One name holding all three.
inline const std::string kNonAsciiName = kLatin1Name + "-" + kCzechName + "-" + kNonBmpName;

}  // namespace Hummingbird::Test
