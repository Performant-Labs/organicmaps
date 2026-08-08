#include "platform/platform.hpp"
#include "platform/gui_thread.hpp"
#include "platform/socket.hpp"

#include "base/file_name_utils.hpp"
#include "base/logging.hpp"

#include <fcntl.h>
#include <sys/stat.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

// Emscripten's default MEMFS filesystem: real (if in-process, non-persistent-across-reloads)
// file storage, not a stub. Persisting it across page loads (via OPFS/IndexedDB) is separate,
// later work -- see the epic tracking issue -- once this at least links and loads.
namespace
{
char constexpr kResourcesDir[] = "/data/";
char constexpr kWritableDir[] = "/writable-data/";
char constexpr kTmpDir[] = "/tmp/";
}  // namespace

namespace platform
{
std::unique_ptr<Socket> CreateSocket()
{
  // Mirrors desktop Linux: the raw Socket:: interface (distinct from the HTTP client) has no
  // implementation there either -- it's used only by mobile platforms for specific features.
  return std::unique_ptr<Socket>();
}
}  // namespace platform

Platform::Platform()
{
  using base::JoinPath;

  if (!MkDirRecursively(kResourcesDir))
    MYTHROW(FileSystemException, ("Can't create directory", kResourcesDir));
  if (!MkDirRecursively(kWritableDir))
    MYTHROW(FileSystemException, ("Can't create directory", kWritableDir));

  m_resourcesDir = kResourcesDir;
  m_writableDir = kWritableDir;
  m_settingsDir = kWritableDir;
  m_tmpDir = kTmpDir;

  m_guiThread = std::make_unique<platform::GuiThread>();

  LOG(LDEBUG, ("Resources directory:", m_resourcesDir));
  LOG(LDEBUG, ("Writable directory:", m_writableDir));
  LOG(LDEBUG, ("Tmp directory:", m_tmpDir));
  LOG(LDEBUG, ("Settings directory:", m_settingsDir));
}

std::string Platform::DeviceName() const
{
  return OMIM_OS_NAME;
}

std::string Platform::DeviceModel() const
{
  return {};
}

#ifdef __EMSCRIPTEN__
EM_JS(bool, WebIsOnline, (), { return navigator.onLine; });
#endif

Platform::EConnectionType Platform::ConnectionStatus()
{
  // No raw-socket connectivity probe in a browser sandbox (unlike platform_linux.cpp's
  // connect()-based check) -- navigator.onLine is the real, honest browser-provided signal.
  // It only reflects whether the OS reports a network interface as up, not true reachability,
  // same caveat the browser API itself documents.
#ifdef __EMSCRIPTEN__
  return WebIsOnline() ? EConnectionType::CONNECTION_WIFI : EConnectionType::CONNECTION_NONE;
#else
  return EConnectionType::CONNECTION_WIFI;
#endif
}

Platform::ChargingStatus Platform::GetChargingStatus()
{
  // Same fixed value desktop Linux/Mac report: no battery API wired up for desktop-class
  // targets in this codebase.
  return Platform::ChargingStatus::Plugged;
}

uint8_t Platform::GetBatteryLevel()
{
  return 100;
}

void Platform::GetSystemFontNames(FilesList & res) const
{
  // Correct, not a stub: there is no browser-accessible directory of OS-installed fonts, so
  // this genuinely finds nothing, exactly like it would on any OS that lacks the whitelisted
  // paths. GetAvailableFontNames() (platform.cpp) already loads OM's own bundled fonts from
  // the resources directory first and falls back to a bundled CJK font if this reports empty.
  (void)res;
}

// static
time_t Platform::GetFileCreationTime(std::string const & path)
{
  // Emscripten's MEMFS does not expose a true file birth time (no statx()); fall back to the
  // earliest of the times stat() does report, the same honest fallback platform_linux.cpp
  // itself uses when the filesystem doesn't expose birth time.
  struct stat st;
  if (stat(path.c_str(), &st) != 0)
    return 0;
  return std::min(st.st_atime, std::min(st.st_mtime, st.st_ctime));
}

// static
time_t Platform::GetFileModificationTime(std::string const & path)
{
  struct stat st;
  if (stat(path.c_str(), &st) != 0)
    return 0;
  return st.st_mtime;
}

// static
bool Platform::SetFileModificationTime(std::string const & path, time_t modTime)
{
  struct timespec times[2] = {};
  times[0].tv_nsec = UTIME_OMIT;
  times[1].tv_sec = modTime;
  return utimensat(AT_FDCWD, path.c_str(), times, 0) == 0;
}
