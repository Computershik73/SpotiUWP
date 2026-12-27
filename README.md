# SpotiWP — клиент Spotify для Windows Phone 8.1

Неофициальный клиент Spotify для **Windows Phone 8.1**, ARM32: порт
[SpotiUWP](https://github.com/Computershik73/SpotiUWP/tree/w10m) (клиента для Windows 10 Mobile) на телефоны, которые так и
остались на 8.1. Пакет ставится и на Windows 10 Mobile — рядом с SpotiUWP, у него своё
имя и свой PhoneProductId. Воспроизведение и Spotify Connect —
[librespot](https://github.com/librespot-org/librespot), то же ядро на Rust, что и в
SpotiUWP. Нужен Spotify Premium (librespot играет только на нём).

**Готовые пакеты — в [Releases](https://github.com/Computershik73/SpotiUWP/releases).** Это ветка `wp8.1`;
приложение для Windows 10 Mobile — в ветке [`w10m`](https://github.com/Computershik73/SpotiUWP/tree/w10m).

**На настоящем телефоне приложение ещё не проверялось**: всё проверено на ПК и сверено с
прошивкой 8.1. Если запустите — пришлите журналы (кнопка внизу экрана входа и в настройках).

## Что умеет

Всё, что SpotiUWP (лента главной, поиск, медиатека, страницы плейлиста, альбома,
исполнителя и подкаста, AI DJ, текст песни, Spotify Connect, «Без интернета», локальная
история, 12 языков интерфейса — подробно в README SpotiUWP), со следующими отличиями:

- **Вход только по коду с другого устройства** (spotify.com/pair). Встроенный браузер на
  Gecko, через который SpotiUWP открывает accounts.spotify.com, требует Windows 10, а
  страница входа Spotify в браузерном движке Windows Phone 8.1 уже не работает.
- **Фоновое воспроизведение — через фоновую аудиозадачу**, как положено на 8.1: музыка
  играет с выключенным экраном и после закрытия приложения, кнопки на экране блокировки и
  в меню громкости работают (см. «Как устроено»).
- **Голос DJ** подмешивается в тот же звуковой поток, а не играется вторым плеером: у
  аудиозадачи 8.1 плеер один.
- **Живая плитка** — шаблонами Windows 8.1 (маленькая: обложка; средняя: обложка, которая
  переворачивается на название и исполнителя; широкая: обложка рядом с текстом).
  Адаптивные плитки Windows 10 на 8.1 не отображаются. Плитку обновляет аудиозадача, так
  что она следует за музыкой и при закрытом приложении.
- На экране блокировки нет названия альбома: у 8.1 его нет в системных свойствах музыки.
- **TLS — rustls**, а не SChannel, как в SpotiUWP (см. «TLS» ниже).
- Значки — из шрифта Segoe UI Symbol (Segoe MDL2 Assets появился в Windows 10); глифы
  сверены с самим шрифтом из прошивки 8.1.

## Как устроено

### Две половины: экраны и аудиозадача

На Windows Phone 8.1 музыка продолжает играть с выключенным экраном только из фоновой
аудиозадачи, и система запускает её **в отдельном процессе**
(`Windows.Media.BackgroundPlayback.exe`), а не в процессе приложения. Поэтому librespot
живёт там:

```
SpotifyWP81.exe  — экраны (C++/WinRT, XAML без markup-компилятора)
 ├─ Shell, pages/   вкладки, стек страниц, мини-плеер, экраны — как в SpotiUWP
 └─ Core            клиент: вызовы ядра → сообщения задаче, события ← сообщения от неё
        │  BackgroundMediaPlayer.SendMessageToBackground / MessageReceivedFromBackground
        ▼  (ValueSet: {op, id, a, b, n} туда, {ev, id, json} обратно; Protocol.h)
SpotifyAudio.dll — фоновая аудиозадача (IBackgroundTask, класс SpotifyWP81.AudioTask)
 ├─ AudioHost       сообщения приложения и события ядра — в одном рабочем потоке
 ├─ AudioOutput     BackgroundMediaPlayer ← MediaStreamSource (PCM 44,1 кГц/16 бит) ← ядро;
 │                  SystemMediaTransportControls, голос DJ, громкость Connect
 ├─ LiveTile        плитка «сейчас играет»
 └─ CoreDll         spotifycore.dll по полному пути в пакете (LoadLibraryExW)
spotifycore.dll  — Rust: librespot, тот же C ABI, что в SpotiUWP (core/include/spotifycore.h)
```

Задача стартует, когда приложение впервые обращается к `BackgroundMediaPlayer`; приложение
говорит ей `hello` с настройками, задача запускает ядро (и сама входит по сохранённым
учётным данным) и отвечает `ready`. Последние события воспроизведения (сессия, трек,
режимы, громкость, состояние, позиция) задача запоминает и повторяет приложению при каждом
`hello` — так экран, открытый во время игры музыки, сразу показывает, что играет. После
возвращения из приостановки приложение снова говорит `hello`; если процесс задачи умер,
приложение замечает это по ошибке RPC, закрывает старую задачу и поднимает новую. То, что
приложение просит до ответа задачи, копится и отправляется после `ready`. Позицию, которую
реально слышно (часы плеера, а не позиция librespot, убегающая вперёд на буфер), задача
присылает дважды в секунду, пока играет.

Класс задачи активируется системой через `DllGetActivationFactory`; манифест объявляет
задачу (`windows.backgroundTasks`, `Task Type="audio"`) и DLL как её in-process server.
Метаданные (winmd) для этого не нужны: класс никто, кроме системы, не создаёт.

Журналы: `spotify.log` (приложение), `audio.log` (задача), `spotifycore.log` (ядро) в
LocalState; «Скопировать журналы» в настройках кладёт все в «Изображения\Spotify logs».

### Тулчейн: всё против того, что есть на телефоне

Компиляторы те же, что у SpotiUWP: VS2022 (ARM32 cl.exe 14.44), clang-cl/lld-link,
Rust nightly с целью `thumbv7a-uwp-windows-msvchf` из gecko-w10m. Отличается то, с чем
всё линкуется:

- **C/C++-рантайм статический** (libcmt, libcpmt, libvcruntime, libucrt). На 8.1 нет ни
  UCRT, ни vcruntime140 — только msvcr120_app, а им компилятор C++20 пользоваться не может.
  Пакету не нужен и фреймворк VCLibs.
- **Импорты — только то, что есть на телефоне.** `build/phonelib` (`tools/make-phonelib.py`)
  содержит `mincore.lib` = `WindowsPhoneCore.lib` из SDK Windows Phone 8.1 (под этим
  именем его подхватывает Rust-цель) и `kernel32.lib`, привязывающий остальное, что нужно
  CRT и std, к API-сетам. Функции windows-rs, привязанные к DLL, которых на 8.1 нет
  (`kernel32.dll`, `advapi32.dll`, `secur32.dll`), перепривязываются
  (`tools/patch-windows-rs-arm32.py --phone`, `tools/phoneapi.py`).
- **Что «есть на телефоне», взято из самого телефона.** `tools/wp81-surface.py` прочитал
  схему API-сетов и экспорты всех DLL System32 из прошивки Lumia 920 на 8.1
  (RM-821 3051.50009.1424.0008, Windows Phone 8.10.14xxx) в `tools/wp81-surface.json.gz`.
  `tools/audit-imports.py` проверяет по нему каждый импорт каждого бинарника — сборка
  падает, если телефон его не разрешит. Так выяснилось, например, что на 8.1 нет
  `kernel32.dll`, `advapi32.dll` и `secur32.dll` (есть `kernel32legacy`, `advapi32legacy`,
  `sspicli`), что `ProcessPrng` в `bcryptprimitives` есть, а `LoadPackagedLibrary` живёт в
  `PhoneAppModelHost.dll`.
- **WinRT — проекция Windows.winmd самого 8.1** (cppwinrt; `tools/fix-projection.py`
  убирает два помощника cppwinrt, рассчитанных на типы Windows 10). API Windows 10,
  использованный по ошибке, ломает сборку, а не запуск на телефоне. Активация классов —
  через статически импортированный `RoGetActivationFactory` (`WinRtActivation.cpp`).
- **Пакет** — манифест 8.1 (appx 2010 + m3 + phone, `OSMinVersion` 6.3.1), картинки в
  масштабах телефона 100/140/240 (`tools/assets/make-wp81-assets.py`), `resources.pri` из
  `makepri` с расширением для телефона, блок-карта 2010 года (`tools/pack2010.py` из
  butterscotch-wp81: `makeappx` на Windows 11 пишет пространство имён b4, которого 8.1 не
  знает), подпись сертификатом `CN=Computershik` (Gecko.pfx из gecko-w10m).

### TLS: rustls вместо SChannel

SChannel Windows Phone 8.1 до серверов Spotify не дотягивается:

- `accounts.spotify.com` (вход по коду) в TLS 1.2 принимает только ECDHE-RSA с AES-GCM
  или ChaCha20 — проверено клиентом, ограниченным наборами Windows 8.1: рукопожатие
  отклоняется. Таких наборов в Windows 8.1 нет (их добавили в Windows 10), поэтому IE11 на
  8.1 тоже не открывает сайты с «современной» конфигурацией TLS.
- Корневые сертификаты 8.1 зашиты в `crypt32.dll` (по состоянию на 2014 год): DigiCert
  Global Root CA, Starfield G2, GlobalSign R3 там есть, а **DigiCert Global Root G2 и G3 —
  нет**. К G2 ведут spclient, login5, clienttoken, apresolve; к G3 — `i.scdn.co` и
  аудио-CDN Akamai.

Поэтому ядро ходит в сеть через **rustls** с корнями Mozilla (`webpki-roots`): у librespot
и reqwest включены их rustls-варианты. Криптография rustls — ring, а у ring ассемблер для
32-битного ARM только в формате ELF, при этом его Rust-код зовёт этот ассемблер на любом
ARM. `tools/patch-ring.py` (через `prepare-third-party.sh`) делает копию ring, которая
считает Windows ARM32 архитектурой без ассемблера: переносимый код на Rust и C, как на
RISC-V или wasm, `OPENSSL_NO_ASM`, без ARM-only исходников. Для трафика приложения (API,
картинки, аудио на 96–320 кбит/с) этой скорости хватает. `spotifycore.dll` больше не
импортирует ни `crypt32`, ни `sspicli`. Проверка на ПК:
`cargo +nightly run --release --example probe_tls --target x86_64-pc-windows-msvc`.

Картинки на экранах грузит сама система (её HTTP-стек — тот же SChannel); недостающие
корни G2 и G3 для неё ставит манифест (`windows.certificates`, `Certificates\`) в
хранилище приложения, а то, что система всё же не загрузила, догружает ядро.

### Что отличается в коде от SpotiUWP

- Нет `Grid.Padding`/`StackPanel.Padding` (появились в Windows 10) — отступы полями или
  внешним `Border`.
- «Назад» — `HardwareButtons.BackPressed`; окно занимает весь экран
  (`UseCoreWindow`), отступы под статус-бар и экранные кнопки — по `VisibleBounds`.
- Стили 8.1: кнопка минимум 109×57,5 и с внутренним отступом 9,5 сверху и снизу — у своих
  кнопок размеры заданы явно, `PhoneTouchTargetOverhang` обнулён; акцент — через
  `PhoneAccentBrush`; тема приложения всегда тёмная.
- Перехват сбоев — только обработчики исключений с раскруткой стека; всё, что в
  CrashProbe SpotiUWP относилось к Gecko, убрано.

## Сборка

Нужно то же, что для SpotiUWP (VS2022 с ARM32-инструментами 14.44, LLVM, Windows SDK
22621 и 15063, Rust nightly с целью `thumbv7a-uwp-windows-msvchf`, librespot в
`C:/librespot`), плюс SDK Windows Phone 8.1 (`Windows Phone Kits\8.1`), Windows 8.1 SDK
(`makepri`, `makeappx`), Python 3 с Pillow и gecko-w10m рядом (сертификат).

```bash
bash tools/build.sh
```

Результат — `build/SpotiWP_<версия>_ARM.appx` (~3,3 МБ) и `build/SpotiWP.cer`. Каждый
запуск берёт новый номер версии. `bash tools/build.sh unsigned` — без подписи.

Шаги: `build/phonelib` и проекция WinRT (один раз) → ядро → приложение и аудиозадача →
исправления PE из gecko-w10m (`strip-cfg.py`, `fix-thumb-pointers.py`) → аудит импортов
→ манифест, `resources.pri`, проверка манифеста `makeappx` → упаковка → подпись.

### Проверка на ПК без телефона

`tools/desktop-preview.sh` собирает тот же код (та же проекция 8.1, те же две половины)
под x64 и регистрирует его на ПК как пакет `SpotiWP-Preview` (нужен режим разработчика);
Windows 10/11 тоже запускает объявленную аудиозадачу в отдельном процессе, так что обмен
сообщениями проверяется по-настоящему. `tools/desktop-preview.sh remove` удаляет. Если на
ПК трафик идёт через локальный прокси, контейнер приложения до него не достучится —
нужен системный VPN.

## Установка на телефон

1. Установить сертификат `build/SpotiWP.cer`, если телефону ещё не знаком `CN=Computershik`.
2. **Windows Phone 8.1**: телефон с developer unlock; пакет — через Application Deployment
   из SDK 8.1 (`AppDeployCmd.exe /installlaunch build\SpotiWP_<версия>_ARM.appx /targetdevice:de`)
   или установщиком пакетов.
   **Windows 10 Mobile**: через Device Portal или установщик пакетов, как SpotiUWP.

## Разработчик

Computershik — [профиль на 4PDA](https://4pda.to/forum/index.php?showuser=4458524),
[Telegram-канал @cmplog](https://t.me/cmplog),
[поддержать разработку](https://pay.cloudtips.ru/p/83821e32) (пока в пределах СНГ; из-за его
пределов — напишите в канал). То же есть в настройках приложения.

## Что проверено, а что нет

Проверено на ПК (двойник `tools/desktop-preview.sh`, тот же код под x64): приложение
поднимает аудиозадачу в отдельном процессе, задача загружает ядро и входит по сохранённым
данным, экраны получают ленту главной, плейлисты и картинки через ядро, трек загружается и
играет через `BackgroundMediaPlayer` задачи; TLS через rustls доходит до всех хостов
Spotify (`probe_tls`).

Проверено при сборке: все три бинарника (`SpotifyWP81.exe`, `SpotifyAudio.dll`,
`spotifycore.dll`) импортируют только то, что есть в System32 и схеме API-сетов
Windows Phone 8.1 из прошивки; манифест проходит проверку `makeappx` из SDK 8.1; пакет
подписывается.

**На телефоне пакет ещё не запускался** — ни на 8.1, ни на Windows 10 Mobile. Не проверены
в первую очередь: активация аудиозадачи из манифеста и её лимит памяти на 8.1 (задача
пишет его в `audio.log`), переносимый код ring на настоящем ARM32, установка корневых
сертификатов из манифеста, подмешивание голоса DJ, плитка 8.1.

## Лицензия и правовое

Код — под [GNU GPL версии 3](LICENSE): его можно использовать, менять и распространять, но
производные работы нужно выпускать под той же лицензией и с открытым исходным кодом.
Сторонние части — под своими лицензиями, совместимыми с GPLv3:
[librespot](https://github.com/librespot-org/librespot) (MIT) и другие крейты из
`core/Cargo.lock`.

Это неофициальный проект, он не связан со Spotify AB и не одобрен ей. Spotify — товарный
знак Spotify AB. Пользовательское соглашение Spotify не предусматривает сторонних клиентов:
вы пользуетесь приложением на свой риск.
