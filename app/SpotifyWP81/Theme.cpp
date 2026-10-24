#include "pch.h"
#include "Theme.h"

#include <winrt/Windows.UI.Xaml.Shapes.h>

#include "Core.h"
#include "Log.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::UI;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Media;
using namespace winrt::Windows::UI::Xaml::Media::Imaging;

namespace spotify::theme {

Color Background() { return ColorHelper::FromArgb(255, 18, 18, 18); }
Color Surface() { return ColorHelper::FromArgb(255, 24, 24, 24); }
Color Elevated() { return ColorHelper::FromArgb(255, 40, 40, 40); }
Color Accent() { return ColorHelper::FromArgb(255, 29, 185, 84); }

void ApplyAccent() {
  try {
    auto resources = Application::Current().Resources();
    const auto green = Accent();
    // Windows Phone 8.1's controls take their accent from these.
    resources.Insert(box_value(hstring(L"PhoneAccentColor")), box_value(green));
    resources.Insert(box_value(hstring(L"PhoneAccentBrush")), Brush(green));
    // Every 8.1 button template keeps 9.5 view pixels clear above and below
    // its border, inside the button (a touch target that overhangs). The
    // icon buttons and the tab bar here are sized by hand, as on Windows 10.
    resources.Insert(box_value(hstring(L"PhoneTouchTargetOverhang")),
                     box_value(ThicknessHelper::FromUniformLength(0)));
    // Windows 10's names for the same, for when this runs there.
    // The colour the system brushes are made of, and the brushes themselves:
    // the built-in styles look up either, depending on the control.
    for (auto const* key : {L"SystemAccentColor", L"SystemAccentColorLight1", L"SystemAccentColorLight2",
                            L"SystemAccentColorDark1", L"SystemAccentColorDark2"}) {
      resources.Insert(box_value(hstring(key)), box_value(green));
    }
    for (auto const* key :
         {L"SystemControlHighlightAccentBrush", L"SystemControlForegroundAccentBrush",
          L"SystemControlBackgroundAccentBrush", L"SystemControlHighlightAltAccentBrush",
          L"SystemControlHighlightListAccentLowBrush", L"SystemControlHighlightListAccentMediumBrush",
          L"SystemControlHighlightListAccentHighBrush", L"SystemControlDisabledAccentBrush",
          // The slider, by name (lightweight styling keys of 1607 and later).
          L"SliderThumbBackground", L"SliderThumbBackgroundPointerOver",
          L"SliderThumbBackgroundPressed", L"SliderTrackValueFill",
          L"SliderTrackValueFillPointerOver", L"SliderTrackValueFillPressed",
          // The toggle switch when on.
          L"ToggleSwitchFillOn", L"ToggleSwitchFillOnPointerOver", L"ToggleSwitchFillOnPressed"}) {
      resources.Insert(box_value(hstring(key)), Brush(green));
    }
  } catch (hresult_error const&) {
  }
}
Color Text() { return ColorHelper::FromArgb(255, 255, 255, 255); }
Color TextDim() { return ColorHelper::FromArgb(255, 179, 179, 179); }

SolidColorBrush Brush(Color c) {
  SolidColorBrush b;
  b.Color(c);
  return b;
}

// One brush of each, shared: a list of a hundred rows would otherwise make
// three hundred identical brushes.
SolidColorBrush BackgroundBrush() {
  static SolidColorBrush b = Brush(Background());
  return b;
}
SolidColorBrush SurfaceBrush() {
  static SolidColorBrush b = Brush(Surface());
  return b;
}
SolidColorBrush ElevatedBrush() {
  static SolidColorBrush b = Brush(Elevated());
  return b;
}
SolidColorBrush AccentBrush() {
  static SolidColorBrush b = Brush(Accent());
  return b;
}
SolidColorBrush TextBrush() {
  static SolidColorBrush b = Brush(Text());
  return b;
}
SolidColorBrush TextDimBrush() {
  static SolidColorBrush b = Brush(TextDim());
  return b;
}

FontFamily Icons() {
  static FontFamily f(L"Segoe UI Symbol");
  return f;
}

TextBlock Label(std::wstring const& text, double size, bool bold, bool dim) {
  TextBlock t;
  t.Text(text);
  t.FontSize(size);
  if (bold) t.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
  t.Foreground(dim ? TextDimBrush() : TextBrush());
  t.TextTrimming(TextTrimming::CharacterEllipsis);
  t.TextWrapping(TextWrapping::NoWrap);
  return t;
}

TextBlock Glyph(wchar_t const* glyph, double size, bool dim) {
  TextBlock t;
  t.Text(glyph);
  t.FontFamily(Icons());
  t.FontSize(size);
  t.Foreground(dim ? TextDimBrush() : TextBrush());
  t.HorizontalAlignment(HorizontalAlignment::Center);
  t.VerticalAlignment(VerticalAlignment::Center);
  return t;
}

Button IconButton(wchar_t const* glyph, double size, std::function<void()> onClick,
                  bool accent) {
  Button b;
  auto g = Glyph(glyph, size);
  if (accent) g.Foreground(AccentBrush());
  b.Content(g);
  b.Background(Brush(ColorHelper::FromArgb(0, 0, 0, 0)));
  b.BorderThickness(ThicknessHelper::FromUniformLength(0));
  b.Padding(ThicknessHelper::FromUniformLength(10));
  b.MinWidth(44);
  b.MinHeight(44);
  // Not the phone's own button margins and sizes (8.1: at least 109 x 57.5).
  b.Margin(ThicknessHelper::FromUniformLength(0));
  b.Click([onClick = std::move(onClick)](auto const&, auto const&) {
    if (onClick) onClick();
  });
  return b;
}

Button PillButton(std::wstring const& text, std::function<void()> onClick,
                  bool primary) {
  Button b;
  auto label = Label(text, 15, true);
  label.Foreground(primary ? Brush(ColorHelper::FromArgb(255, 0, 0, 0)) : TextBrush());
  label.HorizontalAlignment(HorizontalAlignment::Center);
  b.Content(label);
  b.Background(primary ? AccentBrush() : ElevatedBrush());
  b.BorderThickness(ThicknessHelper::FromUniformLength(primary ? 0 : 1));
  b.BorderBrush(TextDimBrush());
  b.Padding(ThicknessHelper::FromLengths(12, 12, 12, 12));
  b.HorizontalAlignment(HorizontalAlignment::Stretch);
  b.HorizontalContentAlignment(HorizontalAlignment::Center);
  b.Margin(ThicknessHelper::FromUniformLength(0));
  b.MinHeight(0);
  b.Click([onClick = std::move(onClick)](auto const&, auto const&) {
    if (onClick) onClick();
  });
  return b;
}

namespace {

// i.scdn.co serves an album cover at three sizes, the size being part of the
// file id: 64, 300 and 640 px. The core hands out 300; a 1440p phone (four
// physical pixels to a view pixel) shows a tile at 600 px and more, and a
// 480p one shows a list row's cover at 64.
std::wstring SizedCover(std::wstring url, int physicalWidth) {
  static const wchar_t kSmall[] = L"ab67616d00004851";
  static const wchar_t kMedium[] = L"ab67616d00001e02";
  static const wchar_t kLarge[] = L"ab67616d0000b273";
  if (url.rfind(L"https://i.scdn.co/image/", 0) != 0 || physicalWidth <= 0) return url;
  auto swap = [&](wchar_t const* from, wchar_t const* to) {
    auto at = url.find(from);
    if (at != std::wstring::npos) url.replace(at, 16, to);
  };
  if (physicalWidth > 320) {
    swap(kMedium, kLarge);
    swap(kSmall, kLarge);
  } else if (physicalWidth <= 64) {
    swap(kMedium, kSmall);
  } else {
    swap(kSmall, kMedium);
  }
  return url;
}

}  // namespace

void LoadImage(BitmapImage const& bmp, std::wstring const& original, std::wstring const& fallback) {
  // Every caller has set the width to decode to by now.
  const std::wstring url = SizedCover(original, bmp.DecodePixelWidth());
  // Once per picture: a picture the core fetched and that still fails is
  // not a network problem any more.
  auto retried = std::make_shared<bool>(false);
  winrt::weak_ref<BitmapImage> weak = bmp;
  bmp.ImageFailed([weak, url, fallback, retried](auto const&, ExceptionRoutedEventArgs const& e) {
    const std::wstring reason(e.ErrorMessage());
    if (*retried) {
      Log::Write(L"image: not shown even from the core's copy: " + url, reason);
      return;
    }
    *retried = true;
    Log::Write(L"image: the system could not load " + url, reason);
    Core::Get().View(L"image", url, [weak, url, fallback](json::JsonObject const& v) {
      auto bmp = weak.get();
      if (!bmp) return;
      auto path = json::Str(v, L"path");
      if (path.empty()) {
        Log::Write(L"image: the core could not fetch it either: " + url,
                   json::Str(v, L"message"));
        if (!fallback.empty() && fallback != url) {
          try {
            bmp.UriSource(Uri(fallback));
          } catch (hresult_error const&) {
          }
        }
        return;
      }
      try {
        bmp.UriSource(Uri(L"ms-appdata:///local/" + path));
      } catch (hresult_error const&) {
      }
    });
  });

  // The DJ's picture comes with "do not cache". The core keeps it on disk
  // (LocalState/images, renewed weekly) and it is shown from there; the
  // system is asked only if the core cannot get it. The genre mixes' covers
  // say the same and are left to the system, uncached, on purpose.
  const bool uncacheable = url.rfind(L"https://lexicon-assets.spotifycdn.com/", 0) == 0;
  if (!uncacheable) {
    bmp.UriSource(Uri(url));
    return;
  }
  Core::Get().View(L"image", url, [weak, url](json::JsonObject const& v) {
    auto bmp = weak.get();
    if (!bmp) return;
    auto path = json::Str(v, L"path");
    try {
      bmp.UriSource(Uri(path.empty() ? url : L"ms-appdata:///local/" + path));
    } catch (hresult_error const&) {
    }
  });
}

FrameworkElement Cover(std::wstring const& url, double size, bool round,
                       std::wstring const& fallback) {
  if (round) {
    // The picture on a grey circle: a picture that never loads leaves its
    // brush empty, and the circle would vanish.
    Grid g;
    g.Width(size);
    g.Height(size);
    Windows::UI::Xaml::Shapes::Ellipse back;
    back.Fill(ElevatedBrush());
    g.Children().Append(back);
    if (!url.empty()) {
      try {
        BitmapImage bmp;
        bmp.DecodePixelWidth(static_cast<int>(size * 3));
        bmp.DecodePixelType(DecodePixelType::Physical);
        LoadImage(bmp, url, fallback);
        ImageBrush brush;
        brush.ImageSource(bmp);
        brush.Stretch(Stretch::UniformToFill);
        Windows::UI::Xaml::Shapes::Ellipse picture;
        picture.Fill(brush);
        g.Children().Append(picture);
      } catch (hresult_error const&) {
      }
    }
    return g;
  }
  Grid g;
  g.Width(size);
  g.Height(size);
  g.Background(ElevatedBrush());
  auto note = Glyph(glyph::Music, size * 0.4, true);
  g.Children().Append(note);
  if (!url.empty()) {
    try {
      Image img;
      img.Stretch(Stretch::UniformToFill);
      BitmapImage bmp;
      // Decoding to the size shown, not the size served, is most of the
      // memory a long list of covers costs.
      double scale = 1.0;
      try {
        scale = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView()
                    .RawPixelsPerViewPixel();
      } catch (...) {
      }
      bmp.DecodePixelWidth(static_cast<int>(size * scale + 0.5));
      bmp.DecodePixelType(DecodePixelType::Physical);
      LoadImage(bmp, url, fallback);
      img.Source(bmp);
      g.Children().Append(img);
    } catch (hresult_error const&) {
    }
  }
  return g;
}

std::wstring FormatTime(double ms) {
  if (ms < 0) ms = 0;
  long long total = static_cast<long long>(ms / 1000);
  wchar_t buf[32];
  if (total >= 3600) {
    swprintf_s(buf, L"%lld:%02lld:%02lld", total / 3600, (total / 60) % 60, total % 60);
  } else {
    swprintf_s(buf, L"%lld:%02lld", total / 60, total % 60);
  }
  return buf;
}

}  // namespace spotify::theme
