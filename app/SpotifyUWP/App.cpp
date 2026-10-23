// App.cpp -- the UWP entry point (C++/WinRT, no XAML markup compiler), in
// the shape gecko-w10m's shell proved on Windows 10 Mobile.
#include "pch.h"

#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Windows.System.h>

#include <exception>
#include <thread>

#include "Core.h"
#include "CrashProbe.h"
#include "Log.h"
#include "Settings.h"
#include "Shell.h"
#include "Theme.h"

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::ApplicationModel::Activation;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::UI::Xaml;

namespace spotify {

// A code-only XAML app must still implement IXamlMetadataProvider: the
// framework asks the Application for it. No custom XAML types exist here.
struct App : ApplicationT<App, winrt::Windows::UI::Xaml::Markup::IXamlMetadataProvider> {
  App() {
    try {
      const std::wstring localState(
          winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
      Log::Init(localState);
      // Faults are written to the log before the process goes; the rest of
      // what gecko-w10m's probes do is for the sign-in view's engine.
      probe::InstallProcessProbes(localState);
      auto v = Package::Current().Id().Version();
      Log::Write(L"app: starting, version " + std::to_wstring(v.Major) + L"." +
                 std::to_wstring(v.Minor) + L"." + std::to_wstring(v.Build) + L"." +
                 std::to_wstring(v.Revision));
      // A user whose app dies at start cannot reach the button that copies
      // the logs out, so after a crash they are copied without asking.
      if (Log::LastRunCrashed()) {
        Log::Write(L"app: the last run ended in a crash, copying the logs to Pictures");
        std::thread([] { Log::Mirror(); }).detach();
      }
      Log::MarkRunning(true);
    } catch (...) {
    }
    // An exception out of a noexcept function or a coroutine ends up here and
    // then in abort(), which no fault handler sees.
    std::set_terminate([] {
      std::wstring what = L"unknown";
      try {
        if (auto e = std::current_exception()) std::rethrow_exception(e);
      } catch (hresult_error const& e) {
        what = std::wstring(e.message());
      } catch (std::exception const& e) {
        what = Widen(e.what());
      } catch (...) {
      }
      Log::WriteFromFault(L"FATAL: std::terminate: " + what);
      Log::FlushFromFault();
      std::abort();
    });
    // The language, before any text is made and before the core starts.
    try {
      i18n::Init(Settings::Load().language);
    } catch (...) {
    }
    try {
      using winrt::Windows::System::MemoryManager;
      Log::Write(L"app: memory limit " +
                 std::to_wstring(MemoryManager::AppMemoryUsageLimit() / (1024 * 1024)) +
                 L" MB");
    } catch (...) {
    }
    // Each optional API in its own try: an event an older OS does not have
    // throws, and nothing is there to catch it (gecko-w10m found this on 1511).
    try {
      UnhandledException([](auto const&, UnhandledExceptionEventArgs const& e) {
        Log::Write(L"FATAL: XAML unhandled exception", std::wstring(e.Message()));
        Core::Get().FlushLog();
      });
    } catch (hresult_error const&) {
    }
    try {
      Suspending([](auto const&, SuspendingEventArgs const& args) {
        Log::Write(L"app: suspending");
        auto deferral = args.SuspendingOperation().GetDeferral();
        Core::Get().FlushLog();
        Log::Flush();
        Log::MarkRunning(false);
        deferral.Complete();
      });
      Resuming([](auto const&, auto const&) {
        Log::Write(L"app: resuming");
        Log::MarkRunning(true);
      });
    } catch (hresult_error const&) {
    }
    try {
      // With backgroundMediaPlayback the app keeps running behind the lock
      // screen while it plays; these say when that happens.
      CoreApplication::EnteredBackground([](auto const&, auto const&) {
        Log::Write(L"app: in the background");
        Core::Get().FlushLog();
      });
      CoreApplication::LeavingBackground([](auto const&, auto const&) {
        Log::Write(L"app: back in the foreground");
      });
    } catch (hresult_error const&) {
    }
  }

  void OnLaunched(LaunchActivatedEventArgs const&) {
    EnsureContent();
    Window::Current().Activate();
  }

  void OnActivated(IActivatedEventArgs const&) {
    EnsureContent();
    Window::Current().Activate();
  }

  void EnsureContent() {
    if (Window::Current().Content()) return;
    theme::ApplyAccent();
    auto& shell = Shell::Get();
    shell.Build();
    Window::Current().Content(shell.Root());
    shell.Start();
  }

  winrt::Windows::UI::Xaml::Markup::IXamlType GetXamlType(
      winrt::Windows::UI::Xaml::Interop::TypeName const&) {
    return nullptr;
  }
  winrt::Windows::UI::Xaml::Markup::IXamlType GetXamlType(hstring const&) {
    return nullptr;
  }
  com_array<winrt::Windows::UI::Xaml::Markup::XmlnsDefinition> GetXmlnsDefinitions() {
    return {};
  }
};

}  // namespace spotify

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  // The entry thread must be MTA; Application::Start makes the UI thread.
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  Application::Start([](auto&&) { winrt::make<spotify::App>(); });
  return 0;
}
