// LoginPage.cpp -- signing in.
//
// Spotify accepts only OAuth from clients like this one (librespot's
// password login is refused by the servers), so there are two ways in:
//
//  * "Войти через Spotify": accounts.spotify.com in the built-in Gecko view
//    (webview/SignInView), with the PKCE flow in the core. Needs the Gecko
//    engine in the package.
//  * "Войти с другого устройства": the device-code flow. The phone shows a
//    code; the user enters it at spotify.com/pair on a computer or another
//    phone. Needs nothing on this phone but the network.
#include "pch.h"

#include "../Core.h"
#include "../Log.h"
#include "../Pages.h"
#include "../Theme.h"
#include "../webview/SignInView.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;

namespace spotify {

namespace t = theme;
using namespace json;

namespace {

class LoginPage : public Page, public std::enable_shared_from_this<LoginPage> {
 public:
  explicit LoginPage(std::wstring const& message) {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());

    ScrollViewer scroll;
    StackPanel p;
    p.Padding(ThicknessHelper::FromLengths(28, 48, 28, 28));
    p.VerticalAlignment(VerticalAlignment::Center);
    scroll.Content(p);
    root_.Children().Append(scroll);

    Image logo;
    logo.Source(Media::Imaging::BitmapImage(Uri(L"ms-appx:///Assets/Square150x150Logo.png")));
    logo.Width(96);
    logo.Height(96);
    logo.HorizontalAlignment(HorizontalAlignment::Center);
    p.Children().Append(logo);

    auto title = t::Label(L"Spotify", 34, true);
    title.HorizontalAlignment(HorizontalAlignment::Center);
    title.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
    p.Children().Append(title);
    auto subtitle = t::Label(T(L"для Windows 10 Mobile"), 15, false, true);
    subtitle.HorizontalAlignment(HorizontalAlignment::Center);
    p.Children().Append(subtitle);

    buttons_ = StackPanel();
    buttons_.Margin(ThicknessHelper::FromLengths(0, 36, 0, 0));
    p.Children().Append(buttons_);

    const bool gecko = webview::Available();
    auto browser = t::PillButton(T(L"Войти через Spotify"), [this] { SignInWithBrowser(); });
    browser.IsEnabled(gecko);
    buttons_.Children().Append(browser);
    if (!gecko) {
      auto note = t::Label(T(L"Встроенный браузер не входит в эту сборку."), 12,
                           false, true);
      note.TextWrapping(TextWrapping::Wrap);
      note.Margin(ThicknessHelper::FromLengths(0, 6, 0, 0));
      buttons_.Children().Append(note);
    }
    auto device = t::PillButton(T(L"Войти с другого устройства"),
                                [this] { SignInWithDevice(); }, !gecko);
    device.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
    buttons_.Children().Append(device);

    // The device-code panel, hidden until a code is issued.
    codePanel_ = StackPanel();
    codePanel_.Margin(ThicknessHelper::FromLengths(0, 32, 0, 0));
    codePanel_.Visibility(Visibility::Collapsed);
    auto step = t::Label(T(L"На компьютере или другом телефоне откройте"), 14, false, true);
    step.TextWrapping(TextWrapping::Wrap);
    step.HorizontalAlignment(HorizontalAlignment::Center);
    codePanel_.Children().Append(step);
    uri_ = t::Label(L"spotify.com/pair", 20, true);
    uri_.Foreground(t::AccentBrush());
    uri_.HorizontalAlignment(HorizontalAlignment::Center);
    uri_.Margin(ThicknessHelper::FromLengths(0, 4, 0, 12));
    codePanel_.Children().Append(uri_);
    auto enter = t::Label(T(L"и введите код"), 14, false, true);
    enter.HorizontalAlignment(HorizontalAlignment::Center);
    codePanel_.Children().Append(enter);
    code_ = t::Label(L"", 40, true);
    code_.HorizontalAlignment(HorizontalAlignment::Center);
    code_.FontFamily(Media::FontFamily(L"Consolas"));
    code_.Margin(ThicknessHelper::FromLengths(0, 4, 0, 12));
    code_.IsTextSelectionEnabled(true);
    codePanel_.Children().Append(code_);
    auto wait = t::Label(T(L"Ожидание подтверждения…"), 13, false, true);
    wait.HorizontalAlignment(HorizontalAlignment::Center);
    codePanel_.Children().Append(wait);
    auto cancel = t::PillButton(T(L"Отмена"), [this] {
      Core::Get().LoginCancel();
      Reset();
    }, false);
    cancel.Margin(ThicknessHelper::FromLengths(0, 16, 0, 0));
    codePanel_.Children().Append(cancel);
    p.Children().Append(codePanel_);

    ring_ = ProgressRing();
    ring_.Foreground(t::AccentBrush());
    ring_.Width(36);
    ring_.Height(36);
    ring_.Margin(ThicknessHelper::FromLengths(0, 24, 0, 0));
    ring_.Visibility(Visibility::Collapsed);
    p.Children().Append(ring_);

    status_ = t::Label(message, 13, false, true);
    status_.TextWrapping(TextWrapping::Wrap);
    status_.TextAlignment(TextAlignment::Center);
    status_.Margin(ThicknessHelper::FromLengths(0, 20, 0, 0));
    p.Children().Append(status_);

    auto legal = t::Label(T(L"Неофициальный клиент на основе librespot. "
                          L"Для воспроизведения нужен Spotify Premium."),
                          11, false, true);
    legal.TextWrapping(TextWrapping::Wrap);
    legal.TextAlignment(TextAlignment::Center);
    legal.Margin(ThicknessHelper::FromLengths(0, 32, 0, 0));
    p.Children().Append(legal);
  }

  void Wire() {
    std::weak_ptr<LoginPage> weak = shared_from_this();
    token_ = Core::Get().Subscribe([weak](std::wstring const& kind, JsonObject const& p) {
      auto self = weak.lock();
      if (!self || kind != L"auth") return;
      self->OnAuth(p);
    });
  }

  ~LoginPage() override { Core::Get().Unsubscribe(token_); }

  UIElement Root() override { return root_; }

 private:
  void Busy(std::wstring const& text) {
    ring_.IsActive(true);
    ring_.Visibility(Visibility::Visible);
    status_.Text(text);
  }

  void Reset() {
    ring_.IsActive(false);
    ring_.Visibility(Visibility::Collapsed);
    codePanel_.Visibility(Visibility::Collapsed);
    buttons_.Visibility(Visibility::Visible);
  }

  void SignInWithBrowser() {
    if (!Core::Get().Loaded()) return;
    auto url = Core::Get().OAuthBegin();
    if (url.empty()) return;
    Log::Write(L"login: opening accounts.spotify.com in the Gecko view");
    Busy(T(L"Вход через accounts.spotify.com…"));
    webview::SignIn(url, [weak = weak_from_this()](bool cancelled) {
      auto self = weak.lock();
      if (!self || !cancelled) return;
      Core::Get().LoginCancel();
      self->Reset();
      self->status_.Text(T(L"Вход отменён."));
    });
  }

  void SignInWithDevice() {
    if (!Core::Get().Loaded()) return;
    buttons_.Visibility(Visibility::Collapsed);
    Busy(T(L"Запрашиваем код у Spotify…"));
    Core::Get().DeviceAuthBegin();
  }

  void OnAuth(JsonObject const& p) {
    auto state = Str(p, L"state");
    Log::Write(L"login: auth " + state);
    if (state == L"device_code") {
      ring_.IsActive(false);
      ring_.Visibility(Visibility::Collapsed);
      status_.Text(L"");
      code_.Text(Str(p, L"code"));
      auto uri = Str(p, L"uri");
      if (!uri.empty()) {
        // "https://spotify.com/pair" reads better without the scheme.
        auto shown = uri;
        for (auto prefix : {L"https://", L"http://", L"www."}) {
          if (shown.rfind(prefix, 0) == 0) shown = shown.substr(wcslen(prefix));
        }
        uri_.Text(shown);
      }
      codePanel_.Visibility(Visibility::Visible);
    } else if (state == L"exchanging" || state == L"authorized") {
      buttons_.Visibility(Visibility::Collapsed);
      codePanel_.Visibility(Visibility::Collapsed);
      Busy(T(L"Подключение к Spotify…"));
    } else if (state == L"error") {
      Reset();
      auto message = Str(p, L"message");
      status_.Text(message == L"access_denied" ? T(L"Вход отменён.")
                                               : T(L"Не удалось войти: ") + message);
    } else if (state == L"cancelled") {
      Reset();
    }
  }

  Grid root_{nullptr};
  StackPanel buttons_{nullptr};
  StackPanel codePanel_{nullptr};
  TextBlock uri_{nullptr};
  TextBlock code_{nullptr};
  TextBlock status_{nullptr};
  ProgressRing ring_{nullptr};
  int token_ = 0;
};

}  // namespace

std::shared_ptr<Page> MakeLoginPage(std::wstring const& message) {
  auto page = std::make_shared<LoginPage>(message);
  page->Wire();
  return page;
}

}  // namespace spotify
