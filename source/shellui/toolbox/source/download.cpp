/*
Copyright (C) 2026 ItsJokerZz

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.
*/

// Both consoles use the same control layout. Only the backing store and
// the PS5 legacy JSON fallback differ. All job execution stays in Ludora.

#include "globals.h"
#include "json.h"
#include "log.h"
#include "system.h"
#include "system_includes.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "i18n.h"
#include "toolbox_internal.h"

#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace {

// Mirror of Ludora client/include/ld_bg_control.h. Field order and sizes must
// match the C service exactly; the plain types plus __atomic_*_n builtins keep
// the same layout as the service's C _Atomic fields. The control channel name
// is stable across UI versions (the frame channel is version-isolated).
#ifdef __ORBIS__
constexpr const char *kControlFile = "/data/ludora/download-service/ps4-panel-v1.ctl";
constexpr const char *kUserControlFile = "/user/data/ludora/download-service/ps4-panel-v1.ctl";
#else
constexpr const char *kControlShm = "/ldps5bg248ctl";
constexpr const char *kHudFile = "/data/ludora/ps5/background-hud.json";
constexpr const char *kHudPosition = "/data/ludora/ps5/hud-position.json";
#endif
constexpr int kHudPresetCount = LudoraDownloadHud::custom_position;
constexpr uint64_t kHudPreviewPending = UINT64_MAX;

enum { BG_AUTO, BG_FULL, BG_BALANCED, BG_GAME_FIRST, BG_ONLINE, BG_MODE_COUNT };
enum { BG_PAUSE = BG_MODE_COUNT, BG_RESUME, BG_RESTORE };
enum { BG_UNKNOWN = -1, BG_DESKTOP, BG_GAME };
// Timed modes follow BG_RESTORE; duration 1=15m, 2=30m, 3=60m.
enum { BG_TIMED_FIRST = BG_RESTORE + 1 };
enum { BG_TIMED_END = BG_TIMED_FIRST + 3 * (BG_MODE_COUNT - 1) };
enum {
  BG_HUD_POSITION = BG_TIMED_END, BG_HUD_SHOW, BG_HUD_HIDE, BG_HUD_TOGGLE,
  BG_HUD_LEFT, BG_HUD_RIGHT, BG_HUD_UP, BG_HUD_DOWN, BG_HUD_END
};
constexpr unsigned kHudSettingsValid = 1u << 31;
constexpr unsigned kHudProgressSupported = 1u << 30;
constexpr unsigned kHudStagesSupported = 1u << 29;
constexpr unsigned kDurationSupported = 1u << 28;
enum : unsigned {
  LD_HUD_TRANSFER = 0, LD_HUD_VERIFY = 1, LD_HUD_INSPECT = 2,
  LD_HUD_LINK = 3, LD_HUD_RETRY = 4, LD_HUD_EXTRACT = 5,
  LD_HUD_INSTALL = 6, LD_HUD_FINISH = 7, LD_HUD_STORAGE = 8, LD_HUD_REPLAY = 9,
  LD_HUD_EXTRACT_CHECK = 10
};

// Only an unsubmitted selection is local. The applied duration belongs to Ludora.
static int g_duration = -1;
static int g_duration_origin = -1;
static uint64_t g_hud_preview_until;

struct PendingCommand {
  unsigned request;
  uint64_t expires;
  uint64_t next_poll;
  int command;
  bool reset_duration_on_success;
};
static PendingCommand g_pending;

struct ld_bg_controls {
  uint64_t heartbeat, target, expected, issued;
  unsigned request, reply;
  int mode, action, command, result, cap, scene;
};

struct ld_bg_controls_with_hud {
  ld_bg_controls base;
  unsigned hud_settings;
  unsigned hud_progress_seq;
};

struct ld_bg_controls_with_progress {
  ld_bg_controls_with_hud hud;
  uint64_t hud_at, hud_done, hud_total, hud_bps;
};
struct ld_bg_controls_with_stages {
  ld_bg_controls_with_progress progress;
  unsigned hud_stage, hud_volume, hud_volumes;
};
static_assert(offsetof(ld_bg_controls_with_hud, hud_settings) == 64);
static_assert(offsetof(ld_bg_controls_with_progress, hud_at) == 72);
static_assert(offsetof(ld_bg_controls_with_stages, hud_stage) == 104);

uint64_t now_ms() {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts))
    return 0;
  return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool fresh(uint64_t stamp, uint64_t age_ms) {
  uint64_t now = now_ms();
  return stamp && now >= stamp && now - stamp <= age_ms;
}

#ifdef __ORBIS__
static_assert(sizeof(ld_bg_controls_with_stages) == 120);
static_assert(offsetof(ld_bg_controls, request) == 32 && offsetof(ld_bg_controls, command) == 48);

// Avoid per-frame log traffic when the service is stopped or still starting.
void panel_error(const char *step, int error, uint64_t stamp = 0) {
  // Keep a mapping fallback notice from suppressing the following write error.
  static const char *last_step;
  static uint64_t next_log;
  const auto now = now_ms();
  if (__atomic_exchange_n(&last_step, step, __ATOMIC_RELAXED) != step)
    __atomic_store_n(&next_log, 0, __ATOMIC_RELAXED);
  auto next = __atomic_load_n(&next_log, __ATOMIC_RELAXED);
  if (now < next || !__atomic_compare_exchange_n(&next_log, &next, now + 10000,
                                                 false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
    return;
  hen_log(WARN, "[Ludora Download] Panel %s failed (errno %d, now=%llu, stamp=%llu)",
          step, error, (unsigned long long)now, (unsigned long long)stamp);
}

int open_panel_file(const char *path, int flags, int &retry_error) {
  retry_error = 0;
  int fd = open(path, flags | O_CLOEXEC);
  if (fd >= 0 || (errno != EINVAL && errno != ENOENT))
    return fd;
  // An open error alone doesn't tell us whether the name is missing.
  // Check the same name without the optional flag before changing paths.
  // O_NOFOLLOW, O_NONBLOCK and the access mode stay unchanged.
  retry_error = errno;
  return open(path, flags);
}

// Read the same descriptor twice. Reject a partial frame, a changing request
// or a concurrent progress update. Never keep a snapshot across UI polls.
bool read_panel(int fd, ld_bg_controls_with_stages &out) {
  ld_bg_controls_with_stages check{};
  for (int attempt = 0; attempt < 3; ++attempt) {
    for (auto *frame : {&out, &check}) {
      const auto bytes = pread(fd, frame, sizeof(*frame), 0);
      if (bytes != sizeof(*frame)) {
        panel_error("read", bytes < 0 ? errno : EIO);
        return false;
      }
    }
    if (!(out.progress.hud.hud_progress_seq & 1) && !memcmp(&out, &check, sizeof(out)))
      return true;
  }
  panel_error("unstable snapshot", EAGAIN);
  return false;
}
#else
ld_bg_controls *open_controls(size_t *mapping_size = nullptr) {
  int fd = shm_open(kControlShm, O_RDWR, 0600);
  if (fd < 0)
    return nullptr;

  struct stat st;
  void *v = MAP_FAILED;
  size_t size = sizeof(ld_bg_controls);
  if (!fstat(fd, &st) && st.st_size >= (off_t)size) {
    if (mapping_size) {
      if (st.st_size >= (off_t)sizeof(ld_bg_controls_with_stages))
        size = sizeof(ld_bg_controls_with_stages);
      else if (st.st_size >= (off_t)sizeof(ld_bg_controls_with_progress))
        size = sizeof(ld_bg_controls_with_progress);
      else if (st.st_size >= (off_t)sizeof(ld_bg_controls_with_hud))
        size = sizeof(ld_bg_controls_with_hud);
    }
    v = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  }
  close(fd);
  if (mapping_size && v != MAP_FAILED)
    *mapping_size = size;
  return v == MAP_FAILED ? nullptr : static_cast<ld_bg_controls *>(v);
}

#endif

// Keep the descriptor for the lifetime of one operation. A daemon restart
// replaces the inode, so a pending write can never reach its successor.
struct PanelAccess {
  ld_bg_controls *data = nullptr;
  size_t size = 0;
#ifdef __ORBIS__
  int fd = -1;
  ld_bg_controls_with_stages copy{};
#endif
  PanelAccess(const PanelAccess &) = delete;
  PanelAccess &operator=(const PanelAccess &) = delete;
  explicit PanelAccess(bool writing = false) {
#ifdef __ORBIS__
    const int flags = (writing ? O_RDWR : O_RDONLY) | O_NOFOLLOW | O_NONBLOCK;
    // The same daemon-owned file also has a user-data name on PS4. Resolve
    // it anew on each poll, only when the short name is missing. Never retry
    // permission errors, invalid files or a command that has begun writing.
    int retry_error = 0;
    fd = open_panel_file(kControlFile, flags, retry_error);
    const bool user_data = fd < 0 && errno == ENOENT;
    if (user_data)
      fd = open_panel_file(kUserControlFile, flags, retry_error);
    if (fd < 0) {
      panel_error(user_data ? (writing ? "user-data open-write" : "user-data open-read")
                            : (writing ? "open-write" : "open-read"), errno);
      return;
    }
    if (retry_error && fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
      panel_error("close-on-exec", errno);
      return;
    }
    struct stat st{};
    if (fstat(fd, &st)) {
      panel_error("stat", errno);
      return;
    }
    if (!S_ISREG(st.st_mode) || (st.st_mode & 0077) || st.st_size != (off_t)sizeof(copy)) {
      panel_error("type/permissions/size", EINVAL);
      return;
    }
    size = sizeof(copy);
    static unsigned reported;
    const unsigned bit = 1u << ((retry_error ? 4 : 0) | (user_data ? 2 : 0) | (writing ? 1 : 0));
    if (!(__atomic_fetch_or(&reported, bit, __ATOMIC_RELAXED) & bit))
      hen_log(INFO, "[Ludora Download] Panel validated (%s, %s, retry errno %d)",
              user_data ? "user-data" : "data", writing ? "read-write" : "read", retry_error);
    if (writing) {
      void *v = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
      if (v != MAP_FAILED) {
        data = static_cast<ld_bg_controls *>(v);
        return;
      }
      panel_error("map (using file I/O)", errno);
    }
    if (read_panel(fd, copy)) data = &copy.progress.hud.base;
#else
    (void)writing;
    data = open_controls(&size);
#endif
  }
  ~PanelAccess() {
#ifdef __ORBIS__
    if (fd >= 0) close(fd);
    if (data == &copy.progress.hud.base) return;
#endif
    if (data) munmap(data, size);
  }

  bool publish() {
#ifdef __ORBIS__
    if (data != &copy.progress.hud.base) return true;
    // send_command prepared a private copy. Write only the three client
    // fields and publish the serial last. Never copy service-owned bytes back.
    const auto put = [&](off_t offset, const auto &field) {
      const auto n = pwrite(fd, &field, sizeof(field), offset);
      if (n == sizeof(field)) return true;
      panel_error("write", n < 0 ? errno : EIO);
      return false;
    };
    ld_bg_controls_with_stages current{};
    const auto valid = [&] {
      if (!read_panel(fd, current)) return false;
      const auto &live = current.progress.hud.base;
      return live.request == live.reply && live.request + 1 == data->request &&
             live.heartbeat >= data->heartbeat && fresh(live.heartbeat, 5000) &&
             fresh(data->issued, 2000) &&
             ((data->command != BG_PAUSE && data->command != BG_RESUME) ||
              (live.action == data->command && live.target == data->expected));
    };
    if (!valid() || !put(offsetof(ld_bg_controls, expected), data->expected) ||
        !put(offsetof(ld_bg_controls, command), data->command) ||
        !put(offsetof(ld_bg_controls, issued), data->issued) || !valid())
      return false;
    const auto &live = current.progress.hud.base;
    return live.command == data->command && live.issued == data->issued &&
           live.expected == data->expected && put(offsetof(ld_bg_controls, request), data->request);
#else
    return true;
#endif
  }
};

unsigned read_owner_hud_settings(ld_bg_controls *c, size_t size) {
  if (size < sizeof(ld_bg_controls_with_hud))
    return 0;
  auto *extended = reinterpret_cast<ld_bg_controls_with_hud *>(c);
  return __atomic_load_n(&extended->hud_settings, __ATOMIC_ACQUIRE);
}

// Map a non-auto mode + duration to the service's timed command, mirroring
// Ludora's ld_bg_timed_command(): auto or no duration stays a plain mode.
int timed_command(int mode, int duration) {
  if (mode < BG_AUTO || mode >= BG_MODE_COUNT || duration < 0 || duration > 3)
    return -1;
  if (mode == BG_AUTO || !duration)
    return mode;
  return BG_TIMED_FIRST + (duration - 1) * (BG_MODE_COUNT - 1) + mode - 1;
}

// Send a speed/pause/resume/restore command. Returns false when the channel is
// not fresh or the service is busy, so the caller can refresh and retry.
bool send_command(ld_bg_controls *c, int cmd, uint64_t target, uint64_t now) {
  if (!c || !fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000) ||
      cmd < 0 || cmd >= BG_HUD_END)
    return false;
  if (__atomic_load_n(&c->request, __ATOMIC_ACQUIRE) !=
      __atomic_load_n(&c->reply, __ATOMIC_ACQUIRE))
    return false;
  if ((cmd == BG_PAUSE || cmd == BG_RESUME) &&
      (!target || target != __atomic_load_n(&c->target, __ATOMIC_ACQUIRE) ||
       cmd != __atomic_load_n(&c->action, __ATOMIC_ACQUIRE)))
    return false;
  __atomic_store_n(&c->expected, target, __ATOMIC_RELEASE);
  __atomic_store_n(&c->command, cmd, __ATOMIC_RELEASE);
  __atomic_store_n(&c->issued, now, __ATOMIC_RELEASE);
  __atomic_fetch_add(&c->request, 1, __ATOMIC_ACQ_REL);
  return true;
}

bool queue_command(PanelAccess &panel, int cmd, uint64_t argument) {
  auto *c = panel.data;
  const uint64_t now = now_ms();
  if (!send_command(c, cmd, argument, now)) {
#ifdef __ORBIS__
    const auto beat = __atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE);
    panel_error(fresh(beat, 5000) ? "busy or changed task" : "command heartbeat", 0, beat);
#endif
    return false;
  }
  if (!panel.publish())
    return false;
  uint64_t timeout = 2300;
#ifdef __ORBIS__
  // The daemon checks resume eligibility asynchronously before acknowledging.
  if (cmd == BG_RESUME)
    timeout = 20000;
#endif
  g_pending = {__atomic_load_n(&c->request, __ATOMIC_ACQUIRE), now + timeout,
               now + 100, cmd, cmd == BG_RESTORE || cmd < BG_MODE_COUNT ||
                                   (cmd >= BG_TIMED_FIRST && cmd < BG_TIMED_END)};
  return true;
}

std::string format_progress(uint64_t done, uint64_t total, uint64_t bps,
                            unsigned stage = LD_HUD_TRANSFER, unsigned volume = 0,
                            unsigned volumes = 0) {
  if (total && done > total)
    return "";

  char text[128];
  // Never display transfer throughput for local processing or system installs.
  if (stage == LD_HUD_FINISH)
    return tr("Finalizing downloaded files");
  if (stage == LD_HUD_EXTRACT_CHECK)
    return tr("Checking extraction checkpoint");
  if (stage == LD_HUD_REPLAY)
    return tr("Resuming extraction");
  if (stage == LD_HUD_EXTRACT || stage == LD_HUD_INSTALL || stage == LD_HUD_STORAGE) {
    if (stage == LD_HUD_EXTRACT && !total)
      return tr("Preparing to extract");
    if (total && done == total && stage != LD_HUD_STORAGE)
      return stage == LD_HUD_EXTRACT ? tr("Verifying extracted files") : tr("Finishing installation");
    const char *label = stage == LD_HUD_EXTRACT ? tr("Extracting") :
                        stage == LD_HUD_INSTALL ? tr("Installing") : tr("Writing and verifying");
    if (!total || done == total)
      return label;
    int percent = std::min(99, (int)(100.0L * done / total));
    snprintf(text, sizeof(text), "%s %d%%", label, percent);
    return text;
  }
  const bool multi = volumes > 1 && volume > 0 && volume <= volumes;
  const char *part = nullptr;
  switch (stage) {
  case LD_HUD_VERIFY:
    if (!multi)
      return tr("Verifying download");
    part = tr("Verifying part %u of %u");
    break;
  case LD_HUD_INSPECT:
    if (!multi)
      return tr("Checking downloaded files");
    part = tr("Checking part %u of %u");
    break;
  case LD_HUD_LINK:
    if (!multi)
      return tr("Getting download link");
    part = tr("Preparing part %u of %u");
    break;
  case LD_HUD_RETRY:
    return tr("Waiting to retry download");
  }
  if (part) {
    snprintf(text, sizeof(text), part, volume, volumes);
    return text;
  }

  char amount[48];
  if (total) {
    int percent = std::min(999, (int)(1000.0 * done / total));
    if (percent % 10)
      snprintf(amount, sizeof(amount), "%d.%d%%", percent / 10, percent % 10);
    else
      snprintf(amount, sizeof(amount), "%d%%", percent / 10);
    snprintf(text, sizeof(text), "%s %s", tr("Download progress"), amount);
  } else if (done) {
    if (done >= 1000000000)
      snprintf(amount, sizeof(amount), "%.2f GB", done / 1e9);
    else if (done >= 1000000)
      snprintf(amount, sizeof(amount), "%.1f MB", done / 1e6);
    else if (done >= 1000)
      snprintf(amount, sizeof(amount), "%llu KB", (unsigned long long)(done / 1000));
    else
      snprintf(amount, sizeof(amount), "%u B", (unsigned)done);
    snprintf(text, sizeof(text), "%s %s", tr("Downloaded"), amount);
  } else {
    snprintf(text, sizeof(text), "%s", tr("Preparing download"));
  }
  if (!bps)
    return text;
  char rate[48];
  if (bps < 1000)
    snprintf(rate, sizeof(rate), " · %u B/s", (unsigned)bps);
  else if (bps < 1000000)
    snprintf(rate, sizeof(rate), " · %u KB/s", (unsigned)((bps + 500) / 1000));
  else
    snprintf(rate, sizeof(rate), " · %.1f MB/s", bps / 1e6);
  return std::string(text) + rate;
}

// A service with the progress extension is authoritative, including idle state.
bool read_service_progress(std::string &text) {
  PanelAccess panel;
  const size_t size = panel.size;
  ld_bg_controls *c = panel.data;
  if (!c)
    return false;
  const unsigned settings = read_owner_hud_settings(c, size);
  const bool available = size >= sizeof(ld_bg_controls_with_progress) &&
                         (settings & kHudProgressSupported) &&
                         fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000);
#ifdef __ORBIS__
  if (!available)
    panel_error((settings & kHudProgressSupported) ? "HUD heartbeat" : "HUD unavailable",
                0, c->heartbeat);
#endif
  bool coherent = false;
  if (available) {
    auto *ext = reinterpret_cast<ld_bg_controls_with_progress *>(c);
    const bool stages = size >= sizeof(ld_bg_controls_with_stages) &&
                        (settings & kHudStagesSupported);
    for (int attempt = 0; attempt < 3; ++attempt) {
      const unsigned seq = __atomic_load_n(&ext->hud.hud_progress_seq, __ATOMIC_SEQ_CST);
      if (seq & 1)
        continue;
      const auto at = __atomic_load_n(&ext->hud_at, __ATOMIC_SEQ_CST);
      const auto done = __atomic_load_n(&ext->hud_done, __ATOMIC_SEQ_CST);
      const auto total = __atomic_load_n(&ext->hud_total, __ATOMIC_SEQ_CST);
      const auto bps = __atomic_load_n(&ext->hud_bps, __ATOMIC_SEQ_CST);
      unsigned stage = LD_HUD_TRANSFER, volume = 0, volumes = 0;
      if (stages) {
        auto *v = reinterpret_cast<ld_bg_controls_with_stages *>(c);
        stage = __atomic_load_n(&v->hud_stage, __ATOMIC_SEQ_CST);
        volume = __atomic_load_n(&v->hud_volume, __ATOMIC_SEQ_CST);
        volumes = __atomic_load_n(&v->hud_volumes, __ATOMIC_SEQ_CST);
      }
      if (seq != __atomic_load_n(&ext->hud.hud_progress_seq, __ATOMIC_SEQ_CST))
        continue;
      coherent = true;
      if (fresh(at, 5000))
        text = format_progress(done, total, bps, stage, volume, volumes);
#ifdef __ORBIS__
      else if (at)
        panel_error("HUD progress timestamp", 0, at);
#endif
      break;
    }
  }
  // Only a consistent snapshot can say the task is idle. A concurrent write
  // can still fall back to a fresh file without reviving a paused download.
  return coherent;
}

// Older services publish progress through the JSON file instead of shared memory.
std::string read_progress() {
  std::string text;
  if (read_service_progress(text))
    return text;

#ifdef __ORBIS__
  return {};
#else
  int fd = open(kHudFile, O_RDONLY);
  if (fd < 0) {
    const int error = errno;
    static int reported_error;
    if (error != ENOENT && reported_error != error) {
      reported_error = error;
      hen_log(WARN, "[Ludora HUD] Cannot read legacy progress file (errno %d)", error);
    }
    return "";
  }

  char buf[256];
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0)
    return "";

  const auto doc = nlohmann::json::parse(buf, buf + n, nullptr, false);
  if (!doc.is_object() || !doc.contains("v") || doc["v"] != 1)
    return "";
  for (const char *key : {"at", "done", "total", "bps"})
    if (!doc.contains(key) || !doc[key].is_number_unsigned())
      return "";

  const auto now = time(nullptr);
  const auto at = doc["at"].get<uint64_t>();
  if (now < 5 || at < (uint64_t)(now - 4) || at > (uint64_t)(now + 1))
    return "";

  unsigned stage = LD_HUD_TRANSFER, volume = 0, volumes = 0;
  if (doc.contains("stage") || doc.contains("volume") || doc.contains("volumes")) {
    for (const char *key : {"stage", "volume", "volumes"})
      if (!doc.contains(key) || !doc[key].is_number_unsigned() ||
          doc[key].get<uint64_t>() > UINT32_MAX)
        return "";
    stage = doc["stage"].get<unsigned>();
    volume = doc["volume"].get<unsigned>();
    volumes = doc["volumes"].get<unsigned>();
  }
  return format_progress(doc["done"].get<uint64_t>(), doc["total"].get<uint64_t>(),
                         doc["bps"].get<uint64_t>(), stage, volume, volumes);
#endif
}

int download_choice(std::string_view id, std::string_view value,
                    std::string_view row,
                    std::initializer_list<std::string_view> options) {
  if (id == row) {
    if (value.size() == 1 && value[0] >= '0' &&
        (size_t)(value[0] - '0') < options.size())
      return value[0] - '0';
    return -1;
  }

  if (id.size() <= row.size() || !id.starts_with(row) || id[row.size()] != '_')
    return -1;

  const auto suffix = id.substr(row.size() + 1);
  const auto option = std::find(options.begin(), options.end(), suffix);
  return option == options.end() ? -1 : (int)(option - options.begin());
}

#ifdef __PROSPERO__
bool save_hud_position(const LudoraDownloadHud &hud) {
  char buf[128];
  int len = snprintf(buf, sizeof(buf),
                     "{\"x\":%d,\"y\":%d,\"at\":%lld,\"hidden\":%d}\n", hud.x,
                     hud.y, hud.hidden ? 0LL : (long long)time(nullptr),
                     hud.hidden ? 1 : 0);
  if (len <= 0 || len >= (int)sizeof(buf))
    return false;

  std::string temp = std::string(kHudPosition) + ".XXXXXX";
  int fd = mkstemp(temp.data());
  if (fd < 0) {
    hen_log(WARN, "[Ludora HUD] Could not create settings file (errno %d)", errno);
    return false;
  }

  ssize_t written = write(fd, buf, len);
  int error = written < 0 ? errno : written != len ? EIO : 0;
  if (close(fd) != 0 && !error)
    error = errno;
  if (!error && rename(temp.c_str(), kHudPosition) == 0)
    return true;

  hen_log(WARN, "[Ludora HUD] Could not write or replace settings (errno %d)",
          error ? error : errno);
  unlink(temp.c_str());
  return false;
}
#endif

bool change_hud_position(const std::string &id, const std::string &value) {
  LudoraDownloadHud hud = ludora_download_hud();
  int command = -1;
  uint64_t argument = 0;
  const int preset = download_choice(
      id, value, "id_ludora_dl_hud_position", {"tl", "tc", "tr", "bl", "bc", "br", "keep"});
  if (preset >= 0 && preset < kHudPresetCount) {
    command = BG_HUD_POSITION;
    argument = preset;
    hud.x = 50 * (preset % 3);
    hud.y = 100 * (preset / 3);
  } else if (preset == kHudPresetCount) {
    return true;
  } else if (id == "id_ludora_dl_hud") {
    command = value == "1" ? BG_HUD_SHOW : value == "0" ? BG_HUD_HIDE : BG_HUD_TOGGLE;
    hud.hidden = value == "0" || (value != "1" && !hud.hidden);
  } else if (id == "id_ludora_dl_hud_left") {
    command = BG_HUD_LEFT;
    hud.x = std::max(0, hud.x - 1);
  } else if (id == "id_ludora_dl_hud_right") {
    command = BG_HUD_RIGHT;
    hud.x = std::min(100, hud.x + 1);
  } else if (id == "id_ludora_dl_hud_up") {
    command = BG_HUD_UP;
    hud.y = std::max(0, hud.y - 1);
  } else if (id == "id_ludora_dl_hud_down") {
    command = BG_HUD_DOWN;
    hud.y = std::min(100, hud.y + 1);
  } else if (id == "id_ludora_dl_hud_reset") {
    command = BG_HUD_POSITION;
    argument = 3;
    hud.x = 0;
    hud.y = 100;
  } else if (id == "id_ludora_dl_hud_preview") {
#ifdef __ORBIS__
    if (ludora_download_policy().mode < 0) {
      notify("%s", tr("Download service unavailable"));
      return true;
    }
#endif
    if (hud.hidden)
      notify("%s", tr("Enable the download overlay before previewing it"));
    else {
      __atomic_store_n(&g_hud_preview_until, kHudPreviewPending, __ATOMIC_RELEASE);
      notify("%s", tr("Return to the game to preview the download overlay"));
    }
    return true;
  } else {
    return false;
  }

  PanelAccess panel(true);
  if (ld_bg_controls *c = panel.data) {
    const size_t size = panel.size;
    if (read_owner_hud_settings(c, size) & kHudSettingsValid) {
      if (ludora_download_command_pending())
        notify("%s", tr("Wait for the download service to apply the previous command"));
      else if (!queue_command(panel, command, argument))
        notify("%s", tr("Could not save download overlay settings"));
      return true;
    }
  }

#ifdef __ORBIS__
  notify("%s", tr("Download service unavailable"));
#else
  // Older services do not accept HUD commands. Preserve their local save path.
  if (!save_hud_position(hud))
    notify("%s", tr("Save the overlay settings in Ludora or update the download service"));
  else if (hud.hidden)
    __atomic_store_n(&g_hud_preview_until, 0, __ATOMIC_RELEASE);
#endif
  return true;
}

} // namespace

LudoraDownloadPolicy ludora_download_policy() {
  PanelAccess panel;
  ld_bg_controls *c = panel.data;
  if (!c)
    return {};

  LudoraDownloadPolicy policy;
  if (fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000)) {
    int mode = __atomic_load_n(&c->mode, __ATOMIC_ACQUIRE);
    int cap = __atomic_load_n(&c->cap, __ATOMIC_ACQUIRE);
    if (mode >= BG_AUTO && mode < BG_MODE_COUNT && cap >= 0)
      policy = {mode, cap};
  }
  return policy;
}

// Include mode so a policy change in Ludora supersedes an old menu draft.
static int applied_policy() {
  PanelAccess panel;
  const size_t size = panel.size;
  ld_bg_controls *c = panel.data;
  if (!c)
    return -1;
  int result = -1;
  if (fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000)) {
    const unsigned settings = read_owner_hud_settings(c, size);
    const int mode = __atomic_load_n(&c->mode, __ATOMIC_ACQUIRE);
    if ((settings & kDurationSupported) && mode >= BG_AUTO && mode < BG_MODE_COUNT)
      result = (mode << 2) | ((settings >> 17) & 3);
  }
  return result;
}

int ludora_download_duration() {
  const int applied = applied_policy();
  if (g_duration >= 0 && !g_pending.request && applied >= 0 && applied != g_duration_origin)
    g_duration = -1;
  return g_duration >= 0 ? g_duration : applied < 0 ? 0 : applied & 3;
}

LudoraDownloadTransfer ludora_download_transfer() {
  PanelAccess panel;
  ld_bg_controls *c = panel.data;
  if (!c)
    return {};

  const uint64_t target = __atomic_load_n(&c->target, __ATOMIC_ACQUIRE);
  const int action = __atomic_load_n(&c->action, __ATOMIC_ACQUIRE);
  const bool valid = target &&
                     target == __atomic_load_n(&c->target, __ATOMIC_ACQUIRE) &&
                     fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000);

  if (valid && action == BG_PAUSE)
    return {LudoraTransferAction::Pause, target};
  if (valid && action == BG_RESUME)
    return {LudoraTransferAction::Resume, target};
  return {};
}

// Handle a press on a download.xml row id. Returns true when this module owns
// the id and has handled it (even if it was a no-op), false otherwise.
bool ludora_download_action(const std::string &id, const std::string &value) {
  if (id.starts_with("id_ludora_dl_hud"))
    return change_hud_position(id, value);

  int duration = download_choice(id, value, "id_ludora_dl_duration",
                                 {"auto", "15", "30", "60"});
  if (duration >= 0) {
    g_duration = duration;
    g_duration_origin = applied_policy();
    g_pending.reset_duration_on_success = false;
    return true;
  }

  int command = -1;
  int mode = -1;
  uint64_t target = 0;
  constexpr std::string_view pause_prefix = "id_ludora_dl_pause_";
  constexpr std::string_view resume_prefix = "id_ludora_dl_resume_";
  if (id.starts_with(pause_prefix) || id.starts_with(resume_prefix)) {
    const bool pause = id.starts_with(pause_prefix);
    const auto token = std::string_view(id).substr(
        pause ? pause_prefix.size() : resume_prefix.size());
    const auto end = token.data() + token.size();
    const auto [parsed, error] = std::from_chars(token.data(), end, target);
    if (error != std::errc{} || parsed != end || !target) {
      notify("%s", tr("The download task changed. Select it again."));
      return true;
    }
    command = pause ? BG_PAUSE : BG_RESUME;
  } else if (id == "id_ludora_dl_restore") {
    command = BG_RESTORE;
  } else {
    mode = download_choice(id, value, "id_ludora_dl_mode",
                           {"auto", "full", "balanced", "game", "online"});
  }

  if (command < 0 && mode < 0)
    return false;

  if (ludora_download_command_pending()) {
    notify("%s", tr("Wait for the download service to apply the previous command"));
    return true;
  }

  if (mode >= 0)
    command = timed_command(mode, ludora_download_duration());

  bool sent = false;
  PanelAccess panel(true);
  if (ld_bg_controls *c = panel.data) {
    if (target && (target != __atomic_load_n(&c->target, __ATOMIC_ACQUIRE) ||
                   command != __atomic_load_n(&c->action, __ATOMIC_ACQUIRE))) {
      notify("%s", tr("The download task changed. Select it again."));
      return true;
    }
    sent = queue_command(panel, command, target);
  }
  if (!sent)
    notify("%s", tr("Could not send the download command"));
  return true;
}

bool ludora_download_command_pending() {
  if (!g_pending.expires)
    return false;

  const uint64_t now = now_ms();
  if (now < g_pending.next_poll)
    return true;

  g_pending.next_poll = now + 100;
  int result = -1;
  int cap = 0;
  PanelAccess panel;
  if (ld_bg_controls *c = panel.data) {
#ifdef __ORBIS__
    if (!fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000) ||
        __atomic_load_n(&c->request, __ATOMIC_ACQUIRE) != g_pending.request)
      result = 0;
    else
#endif
    if (__atomic_load_n(&c->reply, __ATOMIC_ACQUIRE) == g_pending.request) {
      result = __atomic_load_n(&c->result, __ATOMIC_ACQUIRE);
      cap = __atomic_load_n(&c->cap, __ATOMIC_ACQUIRE);
    }
  }
  if (result < 0 && now < g_pending.expires)
    return true;

  if (result > 0) {
    if (g_pending.reset_duration_on_success)
      g_duration = -1;
    else if (g_duration >= 0 && g_pending.command < BG_HUD_POSITION)
      g_duration_origin = applied_policy();
    if (g_pending.command >= BG_HUD_POSITION) {
      if (ludora_download_hud().hidden)
        __atomic_store_n(&g_hud_preview_until, 0, __ATOMIC_RELEASE);
      hen_log(INFO, "[Ludora HUD] Service saved settings for request %u",
              g_pending.request);
    } else {
      hen_log(INFO, "[Ludora Download] Service applied request %u, cap %d B/s",
              g_pending.request, cap);
    }
  } else if (g_pending.command >= BG_HUD_POSITION) {
    notify("%s", tr("Could not save download overlay settings"));
  } else {
    notify("%s", tr("The download service did not apply the command"));
  }
  g_pending = {};
  return false;
}

// Live status text for the download status row, or an empty string.
std::string ludora_download_status() { return read_progress(); }

bool ludora_download_preview_active() {
  return now_ms() < __atomic_load_n(&g_hud_preview_until, __ATOMIC_ACQUIRE);
}

std::string ludora_download_hud_text(bool allow_preview) {
  std::string progress = read_progress();
  if (allow_preview && progress.empty() && ludora_download_preview_active())
    return tr("Download Overlay Preview");
  return progress;
}

void ludora_download_hud_presented() {
  uint64_t pending = kHudPreviewPending;
  if (__atomic_load_n(&g_hud_preview_until, __ATOMIC_ACQUIRE) == pending)
    __atomic_compare_exchange_n(&g_hud_preview_until, &pending, now_ms() + 8000,
                                false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

int LudoraDownloadHud::preset() const {
  if (x % 50 || y % 100)
    return kHudPresetCount;
  return x / 50 + 3 * (y / 100);
}

LudoraDownloadHud ludora_download_hud() {
  LudoraDownloadHud hud;
  PanelAccess panel;
  if (ld_bg_controls *c = panel.data) {
    const size_t size = panel.size;
    unsigned settings = 0;
    if (fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000))
      settings = read_owner_hud_settings(c, size);
    const int x = settings & 0xff;
    const int y = (settings >> 8) & 0xff;
    if ((settings & kHudSettingsValid) && x <= 100 && y <= 100)
      return {x, y, (settings & (1u << 16)) != 0};
  }

#ifdef __PROSPERO__
  char buf[512];
  int fd = open(kHudPosition, O_RDONLY);
  if (fd < 0)
    return hud;
  ssize_t n = read(fd, buf, sizeof(buf));
  close(fd);
  if (n <= 0 || n == (ssize_t)sizeof(buf))
    return hud;

  const auto doc = nlohmann::json::parse(buf, buf + n, nullptr, false);
  if (!doc.is_object())
    return hud;

  const auto x = doc.find("x"), y = doc.find("y"), hidden = doc.find("hidden");
  if (x != doc.end() && x->is_number_integer() && *x >= 0 && *x <= 100)
    hud.x = x->get<int>();
  if (y != doc.end() && y->is_number_integer() && *y >= 0 && *y <= 100)
    hud.y = y->get<int>();
  if (hidden != doc.end())
    hud.hidden = *hidden == 1 || *hidden == true;
#endif
  return hud;
}
