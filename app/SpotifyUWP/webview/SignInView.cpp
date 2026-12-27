#include "pch.h"
#include "SignInView.h"

#include <memory>

#include "../Core.h"
#include "../Log.h"
#include "../Shell.h"
#include "../Theme.h"

#ifndef SPOTIFY_NO_GECKO
#include "EngineView.h"
#include "GeckoRuntimeHost.h"
#endif

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Foundation::Metadata;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;

namespace spotify::webview {

namespace t = theme;

bool Available() {
#ifdef SPOTIFY_NO_GECKO
  // No engine in this package: the sign-in page is shown by the Gecko
  // browser, if it is on the phone. Whether it is turns out when it is asked.
  return true;
#else
  static int available = -1;
  if (available < 0) {
    std::wstring path(
        winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path());
    path += L"\\xul.dll";
    available = ::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES ? 1 : 0;
    Log::Write(available ? L"webview: the Gecko engine is in the package"
                         : L"webview: no Gecko engine in this package");
  }
  return available == 1;
#endif
}

#ifdef SPOTIFY_NO_GECKO

// The lite package carries no engine. The Gecko browser (155.0.1.187 and
// later), installed on its own, does the sign-in for other apps: it is
// started for a result with the page's address and the address the sign-in
// ends at, shows the page, and hands back that address with the code in it
// (client/AuthBroker.h in gecko-w10m). The request for the redirect is never
// made; the core gets its URL exactly as it does from the built-in view.
void SignIn(std::wstring const& url, std::function<void(bool)> done) {
  using winrt::Windows::Foundation::Collections::ValueSet;
  using namespace winrt::Windows::System;
  auto dispatcher = Window::Current().Dispatcher();
  auto finish = [dispatcher, done](bool cancelled, std::wstring toast) {
    dispatcher.RunAsync(CoreDispatcherPriority::Normal, [done, cancelled, toast]() {
      if (!toast.empty()) Shell::Get().Toast(toast, 7000);
      if (done) done(cancelled);
    });
  };
  try {
    LauncherOptions options;
    options.TargetApplicationPackageFamilyName(L"Gecko_7p434m16tbgc6");
    ValueSet data;
    data.Insert(L"url", box_value(hstring(url)));
    data.Insert(L"stop", box_value(L"http://127.0.0.1:8898/login"));
    Log::Write(L"webview: asking the Gecko browser to show the sign-in page");
    auto asked = Launcher::LaunchUriForResultsAsync(Uri(L"gecko-auth:"), options, data);
    asked.Completed([finish, dispatcher, done](auto const& operation, AsyncStatus status) {
      if (status != AsyncStatus::Completed) {
        Log::Write(L"webview: the Gecko browser could not be started");
        finish(true, T(L"Не удалось открыть браузер Gecko."));
        return;
      }
      LaunchUriResult answer = operation.GetResults();
      if (answer.Status() != LaunchUriStatus::Success) {
        Log::Write(L"webview: no Gecko browser to sign in with, status " +
                   std::to_wstring(static_cast<int>(answer.Status())));
        finish(true, T(L"Для входа нужен браузер Gecko версии 155.0.1.187 или новее. "
                       L"Установите его или войдите с другого устройства."));
        return;
      }
      std::wstring state, address;
      if (ValueSet result = answer.Result()) {
        if (result.HasKey(L"status")) {
          state = unbox_value_or<hstring>(result.Lookup(L"status"), L"");
        }
        if (result.HasKey(L"url")) {
          address = unbox_value_or<hstring>(result.Lookup(L"url"), L"");
        }
      }
      Log::Write(L"webview: the Gecko browser answered " + state);
      if (state == L"busy") {
        finish(true, T(L"Браузер Gecko уже открыт. Закройте его и повторите вход."));
        return;
      }
      if (state != L"ok") {
        finish(true, L"");
        return;
      }
      // The core is spoken to on the UI thread, as the built-in view does.
      const std::string redirect = winrt::to_string(address);
      dispatcher.RunAsync(CoreDispatcherPriority::Normal, [done, redirect]() {
        const bool ours = Core::Get().IsOAuthRedirect(redirect);
        if (ours) Core::Get().OAuthFinish(redirect);
        if (done) done(!ours);
      });
    });
  } catch (hresult_error const& e) {
    Log::Write(L"webview: asking the Gecko browser failed: " + std::wstring(e.message()));
    if (done) done(true);
  }
}

#else

namespace {

struct State {
  std::unique_ptr<EngineView> view;
  Grid overlay{nullptr};
  Grid splash{nullptr};
  TextBlock splashText{nullptr};
  std::function<void(bool)> done;
  CoreDispatcher dispatcher{nullptr};
  DispatcherTimer idle{nullptr};
  bool engineStarted = false;
  bool shown = false;
  // Shut down after a sign-in; Gecko cannot start twice in one process.
  bool retired = false;
};

State& S() {
  static State state;
  return state;
}

// The sign-in is done: the engine has nothing left to do in this run, and
// what it holds -- windows, JS heaps, caches, textures, tens of megabytes of a
// 390 MB allowance -- is given back. The view stops first (after shutdown the
// engine's exports touch freed objects), then chrome is asked to quit. xul.dll
// itself stays mapped: unloading it is not something Gecko survives, and its
// code is shared, not the app's private memory.
void RetireEngine() {
  auto& s = S();
  if (s.retired || !s.view || !s.engineStarted) return;
  s.retired = true;
  if (s.idle) s.idle.Stop();
  s.view->SendToChrome("{\"op\":\"quit\"}");
  s.view->Retire();
  Log::Write(L"webview: signed in, the engine is shutting down to free its memory");
}

void Hide(bool cancelled) {
  auto& s = S();
  if (!s.shown) return;
  s.shown = false;
  // Collapsed, never taken out of the tree: gecko-w10m's browser died, twice,
  // when the panel Gecko presents to left the visual tree under it.
  s.overlay.Visibility(Visibility::Collapsed);
  if (s.view && !cancelled) {
    RetireEngine();
  } else if (s.view) {
    // Closed without signing in: the engine stays, for the next attempt, but
    // nothing of the sign-in page should stay alive in memory.
    s.view->OpenUrl(L"about:blank");
    // The view polls the engine on every XAML frame, which keeps the phone
    // rendering at 60 Hz. A few seconds to hand over about:blank, then it
    // stops until the next sign-in.
    if (!s.idle) {
      s.idle = DispatcherTimer();
      s.idle.Interval(std::chrono::seconds(5));
      s.idle.Tick([](auto const&, auto const&) {
        auto& st = S();
        st.idle.Stop();
        if (!st.shown && st.view) st.view->Stop();
      });
    }
    s.idle.Stop();
    s.idle.Start();
  }
  if (auto done = std::move(s.done)) {
    s.done = nullptr;
    done(cancelled);
  }
}

// Chrome's messages, on the engine's main thread.
void OnBridgeMessage(const char* json) {
  std::wstring text = Widen(json ? json : "");
  auto& s = S();
  if (!s.dispatcher) return;
  s.dispatcher.RunAsync(CoreDispatcherPriority::Normal, [text]() {
    auto obj = json::Parse(text);
    if (!obj) return;
    auto op = json::Str(obj, L"op");
    if (op == L"oauth.redirect") {
      auto url = Narrow(json::Str(obj, L"url"));
      Log::Write(L"webview: the sign-in page redirected back to the app");
      if (Core::Get().IsOAuthRedirect(url)) {
        Core::Get().OAuthFinish(url);
        Hide(false);
      }
    } else if (op == L"page.title") {
      // The page's own title, for the bar: the user can see which site this is.
    } else if (op == L"ready") {
      Log::Write(L"webview: the sign-in chrome script is running");
      // The browser window exists: the sign-in page can be opened in it.
      if (S().view) S().view->SetBrowserReady();
    }
  });
}

void Build() {
  auto& s = S();
  s.dispatcher = Window::Current().Dispatcher();

  s.overlay = Grid();
  s.overlay.Background(t::BackgroundBrush());
  RowDefinition r0, r1;
  r0.Height(GridLengthHelper::Auto());
  r1.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  s.overlay.RowDefinitions().Append(r0);
  s.overlay.RowDefinitions().Append(r1);

  Grid bar;
  bar.Height(48);
  bar.Background(t::SurfaceBrush());
  ColumnDefinition c0, c1;
  c0.Width(GridLengthHelper::Auto());
  c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
  bar.ColumnDefinitions().Append(c0);
  bar.ColumnDefinitions().Append(c1);
  auto close = t::IconButton(t::glyph::Close, 16, [] { Hide(true); });
  bar.Children().Append(close);
  StackPanel title;
  title.Orientation(Orientation::Horizontal);
  title.VerticalAlignment(VerticalAlignment::Center);
  auto lock = t::Glyph(L"", 12, true);
  lock.Margin(ThicknessHelper::FromLengths(0, 0, 8, 0));
  title.Children().Append(lock);
  title.Children().Append(t::Label(L"accounts.spotify.com", 14, true));
  Grid::SetColumn(title, 1);
  bar.Children().Append(title);
  s.overlay.Children().Append(bar);

  // The same measurement gecko-w10m's MainPage makes: Gecko is headless
  // and has to be told the size of the phone in physical pixels.
  double raw = 1.0;
  if (ApiInformation::IsPropertyPresent(L"Windows.Graphics.Display.DisplayInformation",
                                        L"RawPixelsPerViewPixel")) {
    raw = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView()
              .RawPixelsPerViewPixel();
  }
  // The part of the screen the bars leave, as the shell pads to.
  auto bounds = winrt::Windows::UI::ViewManagement::ApplicationView::GetForCurrentView().VisibleBounds();
  const int pixelWidth = static_cast<int>(bounds.Width * raw + 0.5);
  const int pixelHeight = static_cast<int>((bounds.Height - 48) * raw + 0.5);

  s.view = std::make_unique<EngineView>(pixelWidth, pixelHeight, raw, /*withPanel*/ true);
  EngineView::SetBridgeHandler(&OnBridgeMessage);

  Grid content;
  content.Background(t::Brush(winrt::Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255)));
  // Order as in gecko-w10m: the text sink under the picture, or every tap lands
  // on a text control and raises the keyboard.
  content.Children().Append(s.view->TextSink());
  if (s.view->Panel()) content.Children().Append(s.view->Panel());
  content.Children().Append(s.view->Surface());

  s.splash = Grid();
  s.splash.Background(t::BackgroundBrush());
  StackPanel wait;
  wait.VerticalAlignment(VerticalAlignment::Center);
  ProgressRing ring;
  ring.IsActive(true);
  ring.Width(40);
  ring.Height(40);
  ring.Foreground(t::AccentBrush());
  wait.Children().Append(ring);
  s.splashText = t::Label(T(L"Запуск встроенного браузера…"), 14, false, true);
  s.splashText.HorizontalAlignment(HorizontalAlignment::Center);
  s.splashText.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
  wait.Children().Append(s.splashText);
  auto note = t::Label(T(L"Первый запуск Gecko на телефоне занимает до минуты."), 12,
                       false, true);
  note.HorizontalAlignment(HorizontalAlignment::Center);
  note.TextWrapping(TextWrapping::Wrap);
  note.TextAlignment(TextAlignment::Center);
  note.Margin(ThicknessHelper::FromLengths(24, 6, 24, 0));
  wait.Children().Append(note);
  s.splash.Children().Append(wait);
  content.Children().Append(s.splash);

  Grid::SetRow(content, 1);
  s.overlay.Children().Append(content);
  s.view->WatchRoom(content);

  try {
    auto display = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView();
    double dpi = display.RawDpiX();
    if (!(dpi > 0)) dpi = display.LogicalDpi();
    s.view->SetDpi(dpi);
  } catch (hresult_error const&) {
  }
  s.view->SetScreen(bounds.Width, bounds.Height - 48);

  std::wstring localState(
      winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path());
  s.view->OnFirstFrame([localState]() {
    auto& st = S();
    if (st.splash) st.splash.Visibility(Visibility::Collapsed);
    MarkGeckoHealthy(localState);
  });
  // In the tree before the engine starts: the panel it will present to has
  // to be part of the window from the first frame.
  Shell::Get().ShowOverlay(s.overlay);
  s.view->Start();

  // gecko-w10m's rule for the CSS scale: the desktop chrome refuses to be
  // narrower than ~504 CSS pixels, so the scale is capped to keep the window
  // as wide as the screen.
  constexpr double kNarrowestChromeCss = 540.0;
  double cssScale = raw;
  if (pixelWidth > 0 && cssScale > pixelWidth / kNarrowestChromeCss) {
    cssScale = pixelWidth / kNarrowestChromeCss;
  }
  s.engineStarted = StartGeckoRuntime(localState, pixelWidth, pixelHeight, cssScale);
  if (!s.engineStarted) {
    s.splashText.Text(T(L"Встроенный браузер не запустился. Войдите с другого устройства."));
  }
}

}  // namespace

void SignIn(std::wstring const& url, std::function<void(bool cancelled)> done) {
  if (!Available()) {
    if (done) done(true);
    return;
  }
  auto& s = S();
  if (s.retired) {
    // Gecko cannot be started a second time in one process.
    Log::Write(L"webview: the engine was shut down after the last sign-in");
    Shell::Get().Toast(T(L"Встроенный браузер уже закрыт, чтобы освободить память. "
                       L"Перезапустите приложение или войдите с другого устройства."),
                       7000);
    if (done) done(true);
    return;
  }
  if (!s.overlay) Build();
  s.done = std::move(done);
  s.shown = true;
  s.overlay.Visibility(Visibility::Visible);
  Shell::Get().ShowOverlay(s.overlay);
  s.view->Start();
  // Queued by the view until the engine has a browser window to open it in.
  s.view->OpenUrl(url);
}

#endif  // SPOTIFY_NO_GECKO

}  // namespace spotify::webview
