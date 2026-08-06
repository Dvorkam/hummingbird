#include "app/CrashHandler.h"

#include <cstdlib>
#include <exception>

#include "core/utils/Log.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace Hummingbird::App {

namespace {

#ifdef _WIN32
// Names for the codes that actually show up. Anything else is printed as hex,
// which is still infinitely better than the nothing we had.
const char* exception_name(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
            return "ACCESS_VIOLATION";
        case EXCEPTION_STACK_OVERFLOW:
            return "STACK_OVERFLOW";
        case EXCEPTION_ILLEGAL_INSTRUCTION:
            return "ILLEGAL_INSTRUCTION";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
            return "INT_DIVIDE_BY_ZERO";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            return "ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_DATATYPE_MISALIGNMENT:
            return "DATATYPE_MISALIGNMENT";
        default:
            return "UNKNOWN";
    }
}

LONG WINAPI on_unhandled_exception(EXCEPTION_POINTERS* info) {
    if (!info || !info->ExceptionRecord) {
        HB_LOG_ERROR("[crash] terminated with no exception record");
    } else {
        const auto* record = info->ExceptionRecord;
        HB_LOG_ERROR("[crash] " << exception_name(record->ExceptionCode) << " (0x" << std::hex << record->ExceptionCode
                                << std::dec << ") at " << record->ExceptionAddress);
        // For an access violation the first two parameters say whether it was a
        // read or a write and which address — the single most useful fact about
        // a use-after-free, and the one that took a whole session to recover by
        // hand last time.
        if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
            const auto operation = record->ExceptionInformation[0];
            const char* kind = operation == 0 ? "read" : (operation == 1 ? "write" : "execute");
            HB_LOG_ERROR("[crash] invalid " << kind << " of address 0x" << std::hex << record->ExceptionInformation[1]
                                            << std::dec);
        }
        if (record->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
            HB_LOG_ERROR("[crash] stack exhausted - suspect unbounded recursion (document depth, or a var() cycle)");
        }
    }
    // Flush before dying: the whole point is that the last line survives.
    Core::Log::stop_file_logging();
    return EXCEPTION_EXECUTE_HANDLER;  // die, but having said why
}
#endif

void on_terminate() {
    if (auto current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        } catch (const std::exception& error) {
            HB_LOG_ERROR("[crash] std::terminate after uncaught exception: " << error.what());
        } catch (...) {
            HB_LOG_ERROR("[crash] std::terminate after a non-standard exception");
        }
    } else {
        HB_LOG_ERROR("[crash] std::terminate with no active exception");
    }
    Core::Log::stop_file_logging();
    std::abort();
}

}  // namespace

void install_crash_handler() {
#ifdef _WIN32
    SetUnhandledExceptionFilter(on_unhandled_exception);
#endif
    std::set_terminate(on_terminate);
}

}  // namespace Hummingbird::App
