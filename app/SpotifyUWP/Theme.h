// Theme.h -- colours and the small control factories every page uses.
//
// There is no XAML markup in this app (the shell is built with cl.exe and no
// XAML compiler, as gecko-w10m's is), so controls are made in code and
// these keep that from turning into walls of setters.
#pragma once

#include <functional>
#include <string>

namespace spotify::theme {

using winrt::Windows::UI::Color;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Media;

// Makes the system controls (sliders, toggle switches, focus marks) use
// Spotify's green instead of the phone's accent colour. Before any control
// is created.
void ApplyAccent();

Color Background();   // #121212
Color Surface();      // #181818
Color Elevated();     // #282828
Color Accent();       // #1DB954
Color Text();         // white
Color TextDim();      // #B3B3B3

SolidColorBrush Brush(Color c);
SolidColorBrush BackgroundBrush();
SolidColorBrush SurfaceBrush();
SolidColorBrush ElevatedBrush();
SolidColorBrush AccentBrush();
SolidColorBrush TextBrush();
SolidColorBrush TextDimBrush();

FontFamily Icons();  // Segoe MDL2 Assets

// Glyphs from Segoe MDL2 Assets.
namespace glyph {
inline constexpr wchar_t Home[] = L"";
inline constexpr wchar_t Search[] = L"";
inline constexpr wchar_t Library[] = L"";
inline constexpr wchar_t Settings[] = L"";
inline constexpr wchar_t Play[] = L"";
inline constexpr wchar_t Pause[] = L"";
inline constexpr wchar_t Next[] = L"";
inline constexpr wchar_t Previous[] = L"";
inline constexpr wchar_t Shuffle[] = L"";
inline constexpr wchar_t Repeat[] = L"";
inline constexpr wchar_t RepeatOne[] = L"";
inline constexpr wchar_t Back[] = L"";
inline constexpr wchar_t Close[] = L"";
inline constexpr wchar_t Volume[] = L"";
inline constexpr wchar_t Heart[] = L"";
inline constexpr wchar_t HeartFill[] = L"";
inline constexpr wchar_t More[] = L"";
inline constexpr wchar_t Music[] = L"";
inline constexpr wchar_t Down[] = L"";
inline constexpr wchar_t Devices[] = L"";
inline constexpr wchar_t Globe[] = L"";
inline constexpr wchar_t Phone[] = L"";
}  // namespace glyph

TextBlock Label(std::wstring const& text, double size = 15,
                bool bold = false, bool dim = false);
TextBlock Glyph(wchar_t const* glyph, double size = 20, bool dim = false);

// A borderless button showing an icon glyph.
Button IconButton(wchar_t const* glyph, double size,
                  std::function<void()> onClick, bool accent = false);
// A filled, rounded-looking button with text.
Button PillButton(std::wstring const& text, std::function<void()> onClick,
                  bool primary = true);

// An image from a URL, decoded at `pixels` view pixels across to keep the
// memory of a long list down. Falls back to a music-note placeholder.
// round: a circle, for artists (an ellipse filled with the picture, since
// Border's corner radius does not clip on 1703).
FrameworkElement Cover(std::wstring const& url, double size, bool round = false,
                       std::wstring const& fallback = L"");

// Points a picture at a web address. When the system cannot fetch it (it
// does not retry, and ignores the proxy set in the app), the core fetches
// it into LocalState and the picture is loaded from there. Failures go to
// the journal with the address, the system's reason and the core's.
// fallback: a picture to show instead when neither can get this one.
void LoadImage(Imaging::BitmapImage const& bmp, std::wstring const& url,
               std::wstring const& fallback = L"");

std::wstring FormatTime(double ms);

}  // namespace spotify::theme
