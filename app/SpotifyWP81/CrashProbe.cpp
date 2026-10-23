#include "pch.h"
#include "CrashProbe.h"

#include <cstdint>

#include "Log.h"

// The phone partition of errhandlingapi.h hides this one, though the phone's
// kernelbase exports it and an app may call it (tools/wp81-surface.json.gz).
extern "C" {
using SpotifyVectoredHandler = LONG(CALLBACK*)(PEXCEPTION_POINTERS);
__declspec(dllimport) PVOID WINAPI AddVectoredExceptionHandler(ULONG First, SpotifyVectoredHandler Handler);
}

namespace spotify::probe {
namespace {

std::wstring Hex(uintptr_t v) {
  wchar_t buf[16];
  swprintf_s(buf, L"%08IX", v);
  return buf;
}

std::wstring DescribeAddress(const void* addr) {
  HMODULE mod = nullptr;
  if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(addr), &mod) ||
      !mod) {
    return Hex(reinterpret_cast<uintptr_t>(addr)) + L" (no module)";
  }
  wchar_t path[MAX_PATH] = {};
  const DWORD n = ::GetModuleFileNameW(mod, path, MAX_PATH);
  std::wstring name(path, n);
  const auto slash = name.find_last_of(L'\\');
  if (slash != std::wstring::npos) name = name.substr(slash + 1);
  return name + L"+" + Hex(reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod));
}

#if defined(_M_ARM)
// 32-bit ARM Windows unwinds from tables, not a frame-pointer chain:
// RtlCaptureStackBackTrace stops after one frame, so the tables are walked
// here, from the faulting thread's own context.
using LookupFunctionEntryFn = PVOID(WINAPI*)(DWORD, PDWORD, PVOID);
using VirtualUnwindFn = PVOID(WINAPI*)(DWORD, DWORD, DWORD, PVOID, PCONTEXT, PVOID*, PDWORD, PVOID);
LookupFunctionEntryFn gLookupFunctionEntry = nullptr;
VirtualUnwindFn gVirtualUnwind = nullptr;

void LogStack(CONTEXT context) {
  if (!gLookupFunctionEntry || !gVirtualUnwind) return;
  for (int depth = 0; depth < 32 && context.Pc; ++depth) {
    Log::WriteFromFault(L"    " + DescribeAddress(reinterpret_cast<void*>(context.Pc)));
    DWORD imageBase = 0;
    PVOID entry = gLookupFunctionEntry(context.Pc, &imageBase, nullptr);
    if (!entry) return;
    PVOID handlerData = nullptr;
    DWORD establisher = 0;
    const DWORD previous = context.Pc;
    gVirtualUnwind(0 /*UNW_FLAG_NHANDLER*/, imageBase, context.Pc, entry, &context, &handlerData, &establisher,
                   nullptr);
    // A frame that does not move is a frame that will not move again.
    if (context.Pc == previous) return;
  }
}
#else
void LogStack(CONTEXT const&) {}
#endif

void Report(const wchar_t* what, PEXCEPTION_POINTERS info) {
  const auto* record = info->ExceptionRecord;
  std::wstring line = std::wstring(what) + L": exception " + Hex(record->ExceptionCode) + L" at " +
                      DescribeAddress(record->ExceptionAddress);
  if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
    line += (record->ExceptionInformation[0] == 8   ? L", executing "
             : record->ExceptionInformation[0] == 1 ? L", writing "
                                                    : L", reading ") +
            Hex(record->ExceptionInformation[1]);
  }
  Log::WriteFromFault(line);
  LogStack(*info->ContextRecord);
  Log::FlushFromFault();
}

// The faults that end a process, first chance: a fault the process then
// survives is reported too, but one that kills it would otherwise leave no
// trace at all when something below swallows the unhandled filter. C++
// exceptions and debugger notices are ordinary and not reported.
bool Severe(DWORD code) {
  switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case 0xC0000409:  // STATUS_STACK_BUFFER_OVERRUN (fail-fast)
    case 0xC06D007E:  // a delay-loaded DLL is missing
    case 0xC06D007F:  // a delay-loaded function is missing
      return true;
    default:
      return false;
  }
}

LONG CALLBACK OnException(PEXCEPTION_POINTERS info) {
  static volatile LONG reported = 0;
  // A handful per run: a fault in a loop must not fill the log.
  if (Severe(info->ExceptionRecord->ExceptionCode) && ::InterlockedIncrement(&reported) <= 8) {
    Report(L"FAULT (first chance)", info);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI OnUnhandledException(PEXCEPTION_POINTERS info) {
  Report(L"FATAL: unhandled", info);
  return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void InstallProcessProbes() {
#if defined(_M_ARM)
  if (HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll")) {
    gLookupFunctionEntry =
        reinterpret_cast<LookupFunctionEntryFn>(::GetProcAddress(ntdll, "RtlLookupFunctionEntry"));
    gVirtualUnwind = reinterpret_cast<VirtualUnwindFn>(::GetProcAddress(ntdll, "RtlVirtualUnwind"));
  }
#endif
  ::AddVectoredExceptionHandler(1, &OnException);
  ::SetUnhandledExceptionFilter(&OnUnhandledException);
}

}  // namespace spotify::probe
