// WinRtActivation.cpp -- Windows Runtime activation through a static import.
//
// This version of C++/WinRT finds RoGetActivationFactory at run time
// (LoadLibraryW("combase.dll") + GetProcAddress) and, failing that, quietly
// reports every class as unavailable. On Windows Phone 8.1 LoadLibraryW is a
// legacy function of kernel32legacy.dll, and nothing about the phone
// guarantees that path. RoGetActivationFactory itself is in the phone's
// api-set surface (api-ms-win-core-winrt-l1-1-0), so it is imported here and
// handed to C++/WinRT before anything is activated. Linked into the app and
// into its audio task.
#include "pch.h"

#include <roapi.h>

namespace {

int32_t __stdcall Activate(void* classId, winrt::guid const& iid, void** factory) noexcept {
  return ::RoGetActivationFactory(static_cast<HSTRING>(classId), reinterpret_cast<IID const&>(iid), factory);
}

// A dynamic initializer: it runs as the module loads, before WinMain or
// DllGetActivationFactory, so before any class is activated.
const bool kInstalled = [] {
  winrt_activation_handler = &Activate;
  return true;
}();

}  // namespace
