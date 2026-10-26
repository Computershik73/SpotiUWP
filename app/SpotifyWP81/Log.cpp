#include "pch.h"
#include "Log.h"

#include <mutex>
#include <vector>

namespace spotify {
namespace {

std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE;
std::wstring g_path;
std::wstring g_dir;
bool g_lastRunCrashed = false;
unsigned g_writes = 0;

constexpr unsigned long long kMaxBytes = 1024 * 1024;

HANDLE OpenLog(std::wstring const& path) {
  // CreateFile2 is the app-container form of CreateFile.
  CREATEFILE2_EXTENDED_PARAMETERS params{};
  params.dwSize = sizeof(params);
  params.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
  return ::CreateFile2(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, OPEN_ALWAYS, &params);
}

// The app can play for days behind the lock screen without a restart, so the
// size is looked at now and then, not only at start. Called with the lock.
void RotateIfBig() {
  if (++g_writes % 256 != 0 || g_file == INVALID_HANDLE_VALUE) return;
  LARGE_INTEGER size{};
  if (!::GetFileSizeEx(g_file, &size) || static_cast<unsigned long long>(size.QuadPart) <= kMaxBytes)
    return;
  ::CloseHandle(g_file);
  ::MoveFileExW(g_path.c_str(), (g_path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
  g_file = OpenLog(g_path);
}

std::wstring Timestamp() {
  SYSTEMTIME st{};
  ::GetLocalTime(&st);
  wchar_t buf[32];
  swprintf_s(buf, L"%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond,
             st.wMilliseconds);
  return buf;
}

}  // namespace

std::wstring Widen(std::string_view s) {
  if (s.empty()) return {};
  int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring out(n, L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

std::string Narrow(std::wstring_view s) {
  if (s.empty()) return {};
  int n = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0,
                                nullptr, nullptr);
  std::string out(n, '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n,
                        nullptr, nullptr);
  return out;
}

void Log::Init(std::wstring_view localStatePath, std::wstring_view fileName) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file != INVALID_HANDLE_VALUE) return;
  g_dir.assign(localStatePath);
  if (!g_dir.empty() && g_dir.back() != L'\\') g_dir += L'\\';
  g_path = g_dir + std::wstring(fileName);
  g_lastRunCrashed =
      ::GetFileAttributesW((g_dir + L"running").c_str()) != INVALID_FILE_ATTRIBUTES;

  // Started afresh past a megabyte, the previous one kept as .old.
  WIN32_FILE_ATTRIBUTE_DATA info{};
  if (::GetFileAttributesExW(g_path.c_str(), GetFileExInfoStandard, &info) &&
      (info.nFileSizeHigh > 0 || info.nFileSizeLow > kMaxBytes)) {
    ::MoveFileExW(g_path.c_str(), (g_path + L".old").c_str(),
                  MOVEFILE_REPLACE_EXISTING);
  }

  g_file = OpenLog(g_path);
  if (g_file == INVALID_HANDLE_VALUE) {
    g_path.clear();
    return;
  }
  const char* banner = "\r\n==== Spotify session start ====\r\n";
  DWORD written = 0;
  ::WriteFile(g_file, banner, (DWORD)strlen(banner), &written, nullptr);
}

void Log::Write(std::wstring_view line) {
  std::wstring stamped = Timestamp() + L"  " + std::wstring(line);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file != INVALID_HANDLE_VALUE) {
      std::string utf8 = Narrow(stamped) + "\r\n";
      DWORD written = 0;
      ::WriteFile(g_file, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
      ::FlushFileBuffers(g_file);
      RotateIfBig();
    }
  }
  ::OutputDebugStringW((stamped + L"\r\n").c_str());
}

void Log::Write(std::wstring_view label, std::wstring_view value) {
  Write(std::wstring(label) + L": " + std::wstring(value));
}

void Log::WriteNum(std::wstring_view label, long long value) {
  Write(std::wstring(label) + L": " + std::to_wstring(value));
}

void Log::WriteFromFault(std::wstring_view line) {
  std::wstring stamped = Timestamp() + L"  " + std::wstring(line);
  // try_lock: if the fault happened while this thread held the mutex, taking
  // it again would hang the phone. A missing line is better.
  if (g_mutex.try_lock()) {
    if (g_file != INVALID_HANDLE_VALUE) {
      std::string utf8 = Narrow(stamped) + "\r\n";
      DWORD written = 0;
      ::WriteFile(g_file, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    }
    g_mutex.unlock();
  }
  ::OutputDebugStringW((stamped + L"\r\n").c_str());
}

void Log::FlushFromFault() {
  if (g_mutex.try_lock()) {
    if (g_file != INVALID_HANDLE_VALUE) ::FlushFileBuffers(g_file);
    g_mutex.unlock();
  }
}

void Log::Flush() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file != INVALID_HANDLE_VALUE) ::FlushFileBuffers(g_file);
}

bool Log::LastRunCrashed() { return g_lastRunCrashed; }

void Log::MarkRunning(bool running) {
  if (g_dir.empty()) return;
  const std::wstring marker = g_dir + L"running";
  if (!running) {
    ::DeleteFileW(marker.c_str());
    return;
  }
  CREATEFILE2_EXTENDED_PARAMETERS params{};
  params.dwSize = sizeof(params);
  params.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
  HANDLE h = ::CreateFile2(marker.c_str(), GENERIC_WRITE, 0, OPEN_ALWAYS, &params);
  if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
}

std::wstring Log::Path() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_path;
}

namespace {

// The whole of a log, read while its writer still has it open: the app
// itself (spotify.log), and the audio task's process (audio.log and the
// core's spotifycore.log). A plain copy asks for the file to itself and can
// fail on those; this read shares it.
bool ReadShared(std::wstring const& path, std::vector<uint8_t>& out) {
  CREATEFILE2_EXTENDED_PARAMETERS params{};
  params.dwSize = sizeof(params);
  params.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
  HANDLE h = ::CreateFile2(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           OPEN_EXISTING, &params);
  if (h == INVALID_HANDLE_VALUE) return false;
  out.clear();
  uint8_t buf[65536];
  DWORD read = 0;
  while (::ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) out.insert(out.end(), buf, buf + read);
  ::CloseHandle(h);
  return true;
}

}  // namespace

int Log::Mirror(std::wstring* error) {
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
  } catch (...) {
  }
  try {
    using namespace winrt::Windows::Storage;
    auto folder = KnownFolders::PicturesLibrary()
                      .CreateFolderAsync(L"Spotify logs",
                                         CreationCollisionOption::OpenIfExists)
                      .get();
    const wchar_t* names[] = {L"spotify.log",   L"spotify.log.old", L"audio.log",
                              L"audio.log.old", L"spotifycore.log", L"spotifycore.log.1"};
    int copied = 0;
    std::vector<uint8_t> bytes;
    for (const wchar_t* name : names) {
      if (!ReadShared(g_dir + name, bytes)) continue;
      auto file = folder.CreateFileAsync(name, CreationCollisionOption::ReplaceExisting).get();
      FileIO::WriteBytesAsync(file, winrt::array_view<uint8_t const>(bytes)).get();
      ++copied;
    }
    Write(L"mirror: " + std::to_wstring(copied) +
          L" logs copied to Pictures\\Spotify logs");
    return copied;
  } catch (winrt::hresult_error const& e) {
    Write(L"mirror: failed", std::wstring(e.message()));
    if (error) *error = std::wstring(e.message());
  } catch (...) {
    Write(L"mirror: failed");
  }
  return -1;
}

}  // namespace spotify
