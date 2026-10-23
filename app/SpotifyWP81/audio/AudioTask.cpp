// AudioTask.cpp -- SpotifyAudio.dll: the app's background audio task.
//
// Windows Phone 8.1 starts it, in Windows.Media.BackgroundPlayback.exe, the
// first time the app touches BackgroundMediaPlayer, and keeps it while it
// plays -- with the screen off, and after the app is closed. The package
// manifest names the class (windows.backgroundTasks, Task Type="audio") and
// this DLL as its in-process server; the system activates it through
// DllGetActivationFactory like any Windows Runtime class. No metadata is
// needed for that: nothing but the system ever activates it.
#include "pch.h"

#include <winstring.h>

#include <winrt/Windows.ApplicationModel.Background.h>

#include "../Log.h"
#include "AudioHost.h"

using namespace winrt;
using namespace winrt::Windows::ApplicationModel::Background;
using namespace winrt::Windows::Foundation;

namespace spotify {
namespace {

constexpr wchar_t kClassName[] = L"SpotifyWP81.AudioTask";

std::wstring Reason(BackgroundTaskCancellationReason reason) {
  switch (reason) {
    case BackgroundTaskCancellationReason::Abort: return L"abort";
    case BackgroundTaskCancellationReason::Terminating: return L"terminating";
    case BackgroundTaskCancellationReason::LoggingOff: return L"logging off";
    case BackgroundTaskCancellationReason::ServicingUpdate: return L"servicing update";
    case BackgroundTaskCancellationReason::IdleTask: return L"idle";
    case BackgroundTaskCancellationReason::Uninstall: return L"uninstall";
    case BackgroundTaskCancellationReason::ConditionLoss: return L"condition loss";
    case BackgroundTaskCancellationReason::SystemPolicy: return L"system policy";
    case BackgroundTaskCancellationReason::QuietHoursEntered: return L"quiet hours";
    default: return L"reason " + std::to_wstring(static_cast<int>(reason));
  }
}

struct AudioTask : implements<AudioTask, IBackgroundTask> {
  void Run(IBackgroundTaskInstance const& task) {
    // The task lives until it is cancelled: the deferral is never completed
    // before that.
    deferral_ = task.GetDeferral();
    task.Canceled([this](IBackgroundTaskInstance const&, BackgroundTaskCancellationReason reason) {
      AudioHost::Get().Stop(Reason(reason));
      if (deferral_) deferral_.Complete();
    });
    AudioHost::Get().Start();
  }

  hstring GetRuntimeClassName() const { return kClassName; }

 private:
  BackgroundTaskDeferral deferral_{nullptr};
};

struct AudioTaskFactory : implements<AudioTaskFactory, IActivationFactory> {
  IInspectable ActivateInstance() const { return make<AudioTask>(); }
};

}  // namespace
}  // namespace spotify

// The system's way into a Windows Runtime class in a DLL.
extern "C" HRESULT __stdcall DllGetActivationFactory(HSTRING classId, void** factory) {
  try {
    *factory = nullptr;
    uint32_t length = 0;
    const wchar_t* name = ::WindowsGetStringRawBuffer(classId, &length);
    if (std::wstring_view(name, length) != spotify::kClassName) return CLASS_E_CLASSNOTAVAILABLE;
    *factory = detach_abi(make<spotify::AudioTaskFactory>().as<IActivationFactory>());
    return S_OK;
  } catch (...) {
    return to_hresult();
  }
}

// The task's process ends with the task; the DLL is never unloaded before.
STDAPI DllCanUnloadNow() { return S_FALSE; }
