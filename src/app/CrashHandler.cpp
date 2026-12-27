#include "app/CrashHandler.h"

#include <cstdlib>
#include <exception>

#include "core/utils/Log.h"

#ifdef _WIN32
#include <windows.h>
// dbghelp must follow windows.h.
#include <dbghelp.h>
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

// Names the frames that led here. An address alone told us the FAULT TYPE last
// time, which was enough to find a var() cycle; a shutdown fault inside SDL or
// the resource teardown needs the call stack to be locatable at all, because the
// interesting frame is several levels above the one that faulted.
//
// Best-effort by design: if symbols are unavailable the addresses still print,
// and a module+offset can be resolved later against the matching build.
void log_stack_trace() {
    void* frames[32] = {};
    const USHORT captured = CaptureStackBackTrace(0, 32, frames, nullptr);
    if (captured == 0) {
        return;
    }
    const HANDLE process = GetCurrentProcess();
    const bool symbols = SymInitialize(process, nullptr, TRUE) != FALSE;

    // SYMBOL_INFO is variable-length: the name is written past the struct.
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;

    for (USHORT i = 0; i < captured; ++i) {
        const auto address = reinterpret_cast<DWORD64>(frames[i]);
        if (symbols && SymFromAddr(process, address, nullptr, symbol)) {
            IMAGEHLP_LINE64 line = {};
            line.SizeOfStruct = sizeof(line);
            DWORD displacement = 0;
            if (SymGetLineFromAddr64(process, address, &displacement, &line) && line.FileName) {
                HB_LOG_ERROR("[crash]   #" << i << " " << symbol->Name << " (" << line.FileName << ":"
                                           << line.LineNumber << ")");
            } else {
                HB_LOG_ERROR("[crash]   #" << i << " " << symbol->Name);
            }
        } else {
            HB_LOG_ERROR("[crash]   #" << i << " " << frames[i]);
        }
    }
    if (symbols) {
        SymCleanup(process);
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
    log_stack_trace();
    // Flush before dying: the whole point is that the last line survives.
    Core::Log::stop_file_logging();
    // And say where it survived TO. A crash is when someone most needs to open
    // the log, and least wants to hunt for which one it was.
    Core::Log::announce_file_on_exit();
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
    Core::Log::announce_file_on_exit();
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
