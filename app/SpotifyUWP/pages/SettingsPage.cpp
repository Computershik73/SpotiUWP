// SettingsPage.cpp -- account, sound quality, the Connect device name, and
// signing out.
#include "pch.h"

#include "../Core.h"
#include "../Log.h"
#include "../Pages.h"
#include "../Settings.h"
#include "../Theme.h"
#include "Rows.h"

#include <thread>

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;

namespace spotify {

namespace t = theme;
using namespace json;

namespace {

TextBlock Section(std::wstring const& text) {
  auto s = t::Label(text, 13, true);
  s.Foreground(t::AccentBrush());
  s.Margin(ThicknessHelper::FromLengths(0, 24, 0, 8));
  return s;
}

// A link that opens in the phone's browser.
HyperlinkButton Link(std::wstring const& text, wchar_t const* url) {
  HyperlinkButton link;
  link.Content(box_value(text));
  link.NavigateUri(winrt::Windows::Foundation::Uri(url));
  link.Foreground(t::AccentBrush());
  link.Padding(ThicknessHelper::FromLengths(0, 6, 0, 6));
  return link;
}

TextBlock Note(std::wstring const& text) {
  auto n = t::Label(text, 12, false, true);
  n.TextWrapping(TextWrapping::Wrap);
  n.Margin(ThicknessHelper::FromLengths(0, 4, 0, 0));
  return n;
}

class SettingsPage : public Page, public std::enable_shared_from_this<SettingsPage> {
 public:
  SettingsPage() : settings_(Settings::Load()) {
    root_ = Grid();
    root_.Background(t::BackgroundBrush());
    RowDefinition r0, r1;
    r0.Height(GridLengthHelper::Auto());
    r1.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    root_.RowDefinitions().Append(r0);
    root_.RowDefinitions().Append(r1);
    root_.Children().Append(PageHeader(T(L"Настройки"), false));

    ScrollViewer scroll;
    Grid::SetRow(scroll, 1);
    StackPanel p;
    p.Padding(ThicknessHelper::FromLengths(16, 0, 16, 24));
    scroll.Content(p);
    root_.Children().Append(scroll);

    // --- language: the phone's unless another is chosen
    p.Children().Append(Section(T(L"ЯЗЫК")));
    language_ = ComboBox();
    language_.HorizontalAlignment(HorizontalAlignment::Stretch);
    {
      std::wstring system;
      for (auto const& l : i18n::Languages()) {
        if (i18n::SystemLanguage() == l.code) system = l.name;
      }
      language_.Items().Append(box_value(hstring(F(L"Как в системе ({0})", {system}))));
      int selected = 0;
      int index = 1;
      for (auto const& l : i18n::Languages()) {
        language_.Items().Append(box_value(hstring(l.name)));
        if (settings_.language == l.code) selected = index;
        ++index;
      }
      language_.SelectedIndex(selected);
    }
    language_.SelectionChanged([this](auto const&, auto const&) {
      const int i = language_.SelectedIndex();
      const auto& all = i18n::Languages();
      settings_.language = i <= 0 || i > static_cast<int>(all.size()) ? L"" : all[i - 1].code;
      settings_.Save();
      Shell::Get().Toast(T(L"Язык сменится после перезапуска приложения"), 5000);
    });
    p.Children().Append(language_);
    p.Children().Append(Note(T(L"По умолчанию — язык интерфейса телефона. Названия плейлистов и "
                               L"подборок присылает Spotify: часть из них может остаться на языке "
                               L"аккаунта.")));

    // --- account
    p.Children().Append(Section(T(L"АККАУНТ")));
    // The account name the session signed in with, until the profile says
    // more.
    account_ = t::Label(Shell::Get().Username().empty() ? L"…" : Shell::Get().Username(), 17, true);
    p.Children().Append(account_);
    plan_ = t::Label(L"", 13, false, true);
    p.Children().Append(plan_);

    // --- quality
    p.Children().Append(Section(T(L"КАЧЕСТВО ЗВУКА")));
    quality_ = ComboBox();
    quality_.HorizontalAlignment(HorizontalAlignment::Stretch);
    for (auto const& label : {T(L"Низкое — 96 кбит/с"), T(L"Обычное — 160 кбит/с"),
                              T(L"Высокое — 320 кбит/с (Premium)")}) {
      quality_.Items().Append(box_value(hstring(label)));
    }
    quality_.SelectedIndex(settings_.bitrate == 96 ? 0 : settings_.bitrate == 320 ? 2 : 1);
    p.Children().Append(quality_);

    normalisation_ = ToggleSwitch();
    normalisation_.Header(box_value(T(L"Выравнивать громкость")));
    normalisation_.IsOn(settings_.normalisation);
    normalisation_.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
    p.Children().Append(normalisation_);

    gapless_ = ToggleSwitch();
    gapless_.Header(box_value(T(L"Воспроизведение без пауз")));
    gapless_.IsOn(settings_.gapless);
    p.Children().Append(gapless_);
    p.Children().Append(Note(T(L"Lossless (FLAC) недоступен: Spotify перечисляет FLAC-файлы "
                             L"треков, но отказывает сторонним клиентам в ключах к ним и "
                             L"в самих файлах — они отдаются только официальным приложениям "
                             L"под DRM. 320 кбит/с — максимум, доступный через librespot.")));

    // --- the DJ
    p.Children().Append(Section(L"DJ"));
    djVoice_ = ToggleSwitch();
    djVoice_.Header(box_value(T(L"Озвучивать реплики DJ")));
    djVoice_.IsOn(settings_.djVoice);
    djVoice_.Toggled([this](auto const&, auto const&) {
      settings_.djVoice = djVoice_.IsOn();
      settings_.Save();
    });
    p.Children().Append(djVoice_);
    p.Children().Append(Note(T(L"Реплики DJ приходят с сервера текстом (SSML), а голос «DJ X» "
                             L"официальные приложения синтезируют сами. Здесь их читает "
                             L"синтезатор речи телефона — только английским голосом; без него "
                             L"реплики показываются текстом. Установить: Параметры → Время и "
                             L"язык → Речь.")));

    // --- storage
    p.Children().Append(Section(T(L"КЭШ И БЕЗ ИНТЕРНЕТА")));
    offline_ = ToggleSwitch();
    {
      // Too long for one line on a 320 px wide phone.
      auto header = t::Label(T(L"Сохранять треки для прослушивания без интернета"), 15);
      header.TextWrapping(TextWrapping::Wrap);
      header.TextTrimming(TextTrimming::None);
      offline_.Header(header);
    }
    offline_.IsOn(settings_.offline);
    offline_.Toggled([this](auto const&, auto const&) {
      settings_.offline = offline_.IsOn();
      // Tracks are kept in the cache: none without it.
      if (settings_.offline && cache_.SelectedIndex() == 0) {
        cache_.SelectedIndex(kCacheDefaultOffline);
        Shell::Get().Toast(T(L"Кэш включён: нажмите «Сохранить» и перезапустите приложение"), 6000);
      }
      settings_.Save();
      Core::Get().UpdateSettings(settings_.ToJson());
    });
    p.Children().Append(offline_);
    p.Children().Append(Note(T(L"Прослушанные треки остаются в кэше вместе с ключом к ним и "
                             L"появляются в Медиатеке → «Без интернета»: оттуда они играют "
                             L"и без сети. Когда кэш заполнен, старые треки вытесняются.")));

    cache_ = ComboBox();
    cache_.Header(box_value(T(L"Размер кэша")));
    cache_.HorizontalAlignment(HorizontalAlignment::Stretch);
    cache_.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
    for (auto const& label :
         {T(L"Не кэшировать"), T(L"128 МБ"), T(L"256 МБ"), T(L"512 МБ"), T(L"1 ГБ"), T(L"2 ГБ"), T(L"4 ГБ")}) {
      cache_.Items().Append(box_value(hstring(label)));
    }
    int cacheIndex = 2;
    for (int i = 0; i < kCacheCount; ++i) {
      if (kCache[i] == settings_.cacheMb) cacheIndex = i;
    }
    cache_.SelectedIndex(cacheIndex);
    p.Children().Append(cache_);
    p.Children().Append(Note(T(L"Прослушанные треки сохраняются, чтобы повторно не "
                             L"загружать их из сети. Размер применяется после перезапуска.")));

    cacheInfo_ = Note(L"");
    p.Children().Append(cacheInfo_);
    auto clear = t::PillButton(T(L"Очистить кэш"), [this] { ClearCache(); }, false);
    clear.Margin(ThicknessHelper::FromLengths(0, 8, 0, 0));
    p.Children().Append(clear);
    p.Children().Append(Note(T(L"Удаляет сохранённые треки, список «Без интернета» и "
                             L"загруженные приложением картинки. Вход в аккаунт остаётся.")));
    auto clearHistory = t::PillButton(T(L"Очистить историю прослушиваний"), [] {
      Core::Get().View(L"clear_history", L"", [](JsonObject const&) {
        Shell::Get().Toast(T(L"История прослушиваний очищена"));
      });
    }, false);
    clearHistory.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
    p.Children().Append(clearHistory);
    p.Children().Append(Note(T(L"Spotify не записывает прослушанное через это приложение, поэтому "
                             L"история хранится на телефоне и показывается в «Недавно "
                             L"прослушанных» вместе с историей аккаунта. Трек попадает в неё "
                             L"после 30 секунд прослушивания; на сервер ничего не отправляется.")));
    RefreshCacheInfo();

    // --- connect
    p.Children().Append(Section(L"SPOTIFY CONNECT"));
    deviceName_ = TextBox();
    deviceName_.Header(box_value(T(L"Имя этого устройства")));
    deviceName_.Text(settings_.deviceName);
    p.Children().Append(deviceName_);
    p.Children().Append(Note(T(L"Под этим именем телефон виден в других приложениях "
                             L"Spotify, и на него можно переключить воспроизведение.")));

    // --- network
    p.Children().Append(Section(T(L"СЕТЬ")));
    proxy_ = TextBox();
    proxy_.Header(box_value(T(L"HTTP-прокси")));
    proxy_.PlaceholderText(T(L"как в системе"));
    proxy_.Text(settings_.proxy);
    proxy_.IsSpellCheckEnabled(false);
    p.Children().Append(proxy_);
    p.Children().Append(Note(T(L"Адрес вида 192.168.1.10:8080 для всего трафика "
                             L"приложения, «direct» — без прокси, пусто — как в "
                             L"системе. Применяется после перезапуска.")));

    // --- diagnostics
    p.Children().Append(Section(T(L"ДИАГНОСТИКА")));
    verbose_ = ToggleSwitch();
    verbose_.Header(box_value(T(L"Подробный журнал librespot")));
    verbose_.IsOn(settings_.verboseLog);
    p.Children().Append(verbose_);
    auto mirror = t::PillButton(T(L"Скопировать журналы в «Изображения»"), [] {
      std::thread([] { Log::Mirror(); }).detach();
      Shell::Get().Toast(T(L"Журналы копируются в Изображения\\Spotify logs"));
    }, false);
    mirror.Margin(ThicknessHelper::FromLengths(0, 8, 0, 0));
    p.Children().Append(mirror);

    auto save = t::PillButton(T(L"Сохранить"), [this] { Save(); });
    save.Margin(ThicknessHelper::FromLengths(0, 24, 0, 0));
    p.Children().Append(save);
    p.Children().Append(Note(T(L"Качество, выравнивание и имя устройства применяются "
                             L"при следующем подключении; размер кэша — после "
                             L"перезапуска приложения.")));

    auto logout = t::PillButton(T(L"Выйти из аккаунта"), [] {
      Core::Get().Logout();
    }, false);
    logout.Margin(ThicknessHelper::FromLengths(0, 32, 0, 0));
    p.Children().Append(logout);

    // --- the developer
    p.Children().Append(Section(T(L"О ПРИЛОЖЕНИИ")));
    auto v = Package::Current().Id().Version();
    const std::wstring version = std::to_wstring(v.Major) + L"." + std::to_wstring(v.Minor) + L"." +
                                 std::to_wstring(v.Build) + L"." + std::to_wstring(v.Revision);
    p.Children().Append(Note(F(L"SpotiUWP — клиент Spotify для Windows 10 Mobile, версия {0}", {version})));
    auto author = t::Label(T(L"Разработчик — Computershik"), 17, true);
    author.Margin(ThicknessHelper::FromLengths(0, 12, 0, 0));
    p.Children().Append(author);
    p.Children().Append(Note(T(L"Разработка, сборка librespot под Windows 10 Mobile и отладка "
                             L"на устройстве.")));
    p.Children().Append(Link(T(L"Профиль на 4PDA"), L"https://4pda.to/forum/index.php?showuser=4458524"));
    p.Children().Append(Link(T(L"Telegram-канал @cmplog"), L"https://t.me/cmplog"));
    p.Children().Append(Link(T(L"Поддержать разработку (пока в пределах СНГ)"),
                             L"https://pay.cloudtips.ru/p/83821e32"));
    p.Children().Append(Note(T(L"Не в СНГ и хотите помочь? Напишите в Telegram-канал.")));
    p.Children().Append(Note(T(L"Воспроизведение: librespot (librespot-org). "
                             L"Неофициальный клиент; для воспроизведения нужен Spotify Premium.")));
  }

  UIElement Root() override { return root_; }

  void OnShown() override {
    if (loadedAccount_) return;
    std::weak_ptr<SettingsPage> weak = shared_from_this();
    Core::Get().View(L"me", L"", [weak](JsonObject const& me) {
      auto self = weak.lock();
      if (!self) return;
      if (me.HasKey(L"error")) {
        auto user = Shell::Get().Username();
        self->account_.Text(user.empty() ? T(L"Нет связи со Spotify") : user);
        Log::Write(L"settings: the account could not be read", Str(me, L"message"));
        return;
      }
      self->loadedAccount_ = true;
      auto name = Str(me, L"name");
      self->account_.Text(name.empty() ? Str(me, L"id") : name);
      auto product = Str(me, L"product");
      self->plan_.Text(product == L"premium"
                           ? L"Spotify Premium"
                           : T(L"Spotify Free — воспроизведение через librespot "
                             L"требует Premium"));
    });
  }

 private:
  static constexpr int kCache[] = {0, 128, 256, 512, 1024, 2048, 4096};
  static constexpr int kCacheCount = 7;
  static constexpr int kCacheDefaultOffline = 4;  // 1 GB

  static std::wstring Megabytes(double bytes) {
    wchar_t buf[32];
    swprintf_s(buf, L"%.0f", bytes / (1024.0 * 1024.0));
    return F(L"{0} МБ", {buf});
  }

  void RefreshCacheInfo() {
    std::weak_ptr<bool> alive = alive_;
    Core::Get().View(L"cache_info", L"", [this, alive](JsonObject const& v) {
      if (alive.expired() || v.HasKey(L"error")) return;
      cacheInfo_.Text(F(L"Занято: треки — {0}, картинки — {1}.",
                        {Megabytes(Num(v, L"audio_bytes")), Megabytes(Num(v, L"image_bytes"))}));
    });
  }

  void ClearCache() {
    std::weak_ptr<bool> alive = alive_;
    Core::Get().View(L"clear_cache", L"", [this, alive](JsonObject const& v) {
      Shell::Get().Toast(F(L"Кэш очищен: освобождено {0}", {Megabytes(Num(v, L"freed_bytes"))}));
      if (alive.expired()) return;
      RefreshCacheInfo();
    });
  }

  void Save() {
    static const int kBitrate[] = {96, 160, 320};
    settings_.bitrate = kBitrate[std::max(0, quality_.SelectedIndex())];
    settings_.normalisation = normalisation_.IsOn();
    settings_.gapless = gapless_.IsOn();
    settings_.cacheMb = kCache[std::clamp(cache_.SelectedIndex(), 0, kCacheCount - 1)];
    settings_.offline = offline_.IsOn();
    settings_.verboseLog = verbose_.IsOn();
    settings_.proxy = std::wstring(proxy_.Text());
    std::wstring name(deviceName_.Text());
    if (!name.empty()) settings_.deviceName = name;
    settings_.Save();
    Core::Get().UpdateSettings(settings_.ToJson());
    Shell::Get().Toast(T(L"Настройки сохранены"));
  }

  Settings settings_;
  Grid root_{nullptr};
  TextBlock account_{nullptr};
  TextBlock plan_{nullptr};
  ComboBox quality_{nullptr};
  ToggleSwitch normalisation_{nullptr};
  ToggleSwitch gapless_{nullptr};
  ComboBox cache_{nullptr};
  TextBox deviceName_{nullptr};
  ToggleSwitch verbose_{nullptr};
  ToggleSwitch djVoice_{nullptr};
  ToggleSwitch offline_{nullptr};
  ComboBox language_{nullptr};
  TextBlock cacheInfo_{nullptr};
  // Replies from the core may come after the page is gone.
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  TextBox proxy_{nullptr};
  bool loadedAccount_ = false;
};

}  // namespace

std::shared_ptr<Page> MakeSettingsPage() { return std::make_shared<SettingsPage>(); }

}  // namespace spotify
