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

// Ludora download panel: read the download service's control channel and
// forward speed / pause / resume / restore commands. The control channel is a
// small POSIX shared-memory block with a stable name across UI versions
// (Ludora keeps the frame channel version-isolated but the control ABI fixed),
// so this ShellUI code can talk to the service without knowing its version.

#include "globals.h"
#include "system_includes.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "i18n.h"
#include "toolbox_internal.h"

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
constexpr const char *kControlShm = "/ldps5bg248ctl";
constexpr const char *kHudFile = "/data/ludora/ps5/background-hud.json";
constexpr const char *kHudPosition = "/data/ludora/ps5/hud-position.json";

enum { BG_AUTO, BG_FULL, BG_BALANCED, BG_GAME_FIRST, BG_ONLINE, BG_MODE_COUNT };
enum { BG_PAUSE = BG_MODE_COUNT, BG_RESUME, BG_RESTORE };
enum { BG_UNKNOWN = -1, BG_DESKTOP, BG_GAME };
// Timed modes follow BG_RESTORE; duration 1=15m, 2=30m, 3=60m.
enum { BG_TIMED_FIRST = BG_RESTORE + 1 };
enum { BG_TIMED_END = BG_TIMED_FIRST + 3 * (BG_MODE_COUNT - 1) };

// Duration chosen in this ShellUI session, applied to the next non-auto speed.
static int g_duration = 0;

struct ld_bg_controls {
  uint64_t heartbeat, target, expected, issued;
  unsigned request, reply;
  int mode, action, command, result, cap, scene;
};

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

ld_bg_controls *open_controls() {
  int fd = shm_open(kControlShm, O_RDWR, 0600);
  if (fd < 0)
    return nullptr;

  struct stat st;
  void *v = MAP_FAILED;
  if (!fstat(fd, &st) && st.st_size >= (off_t)sizeof(ld_bg_controls))
    v = mmap(nullptr, sizeof(ld_bg_controls), PROT_READ | PROT_WRITE, MAP_SHARED,
             fd, 0);
  close(fd);
  return v == MAP_FAILED ? nullptr : static_cast<ld_bg_controls *>(v);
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
      cmd < 0 || cmd >= BG_TIMED_END)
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

const char *mode_title(int mode) {
  switch (mode) {
  case BG_FULL:
    return "Full Speed";
  case BG_BALANCED:
    return "Balanced";
  case BG_GAME_FIRST:
    return "Game First";
  case BG_ONLINE:
    return "Online First";
  case BG_AUTO:
  default:
    return "Smart";
  }
}

// Read background-hud.json and return "percent · speed" for the status row, or
// an empty string when there is no fresh sample. The service atomically
// replaces the file once a second while a transfer is active.
std::string read_progress() {
  int fd = open(kHudFile, O_RDONLY);
  if (fd < 0)
    return "";

  char buf[256];
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0)
    return "";

  buf[n] = 0;

  // Fields: v, at (epoch seconds), done, total, bps. Parse only the numeric
  // fields we need; malformed or stale samples are rejected. `at` is epoch
  // seconds (time(NULL)), so compare against the wall clock, not the
  // monotonic clock used for channel freshness.
  long long at = 0, done = 0, total = 0, bps = 0;
  int tail = 0;
  if (sscanf(buf, "{\"v\":%*d,\"at\":%lld,\"done\":%lld,\"total\":%lld,\"bps\":%lld%n",
             &at, &done, &total, &bps, &tail) != 4 ||
      tail <= 0 || buf[tail] != '}')
    return "";

  long long now_sec = (long long)time(nullptr);
  if (at > now_sec + 1 || now_sec - at >= 5 || total < 0 || done < 0 ||
      (total > 0 && done > total) || bps < 0)
    return "";

  char text[128];
  if (total > 0) {
    int percent = (int)(done * 1000 / total);
    if (percent > 999)
      percent = 999;
    snprintf(text, sizeof(text), "DL %.1f%%  %.1f MB/s", percent / 10.0,
             bps / 1000000.0);
  } else {
    snprintf(text, sizeof(text), "DL %.1f MB  %.1f MB/s", done / 1000000.0,
             bps / 1000000.0);
  }
  return text;
}

} // namespace

// Current speed mode as a display string, or nullptr when the service is
// unreachable. Caller renders the list_item "value" and the status row.
const char *ludora_download_mode_text() {
  ld_bg_controls *c = open_controls();
  if (!c)
    return nullptr;
  bool live = fresh(__atomic_load_n(&c->heartbeat, __ATOMIC_ACQUIRE), 5000);
  int mode = live ? __atomic_load_n(&c->mode, __ATOMIC_ACQUIRE) : BG_AUTO;
  munmap(c, sizeof(*c));
  return mode_title(mode);
}

// Handle a press on a download.xml row id. Returns true when this module owns
// the id and has handled it (even if it was a no-op), false otherwise.
bool ludora_download_action(const std::string &id, const std::string &value) {
  // Speed list items: "id_ludora_dl_mode_auto" .. "_online".
  static constexpr const char *kModePrefix = "id_ludora_dl_mode_";
  static constexpr const char *kDurationPrefix = "id_ludora_dl_duration_";

  if (id == "id_ludora_dl_restore") {
    ld_bg_controls *c = open_controls();
    if (c) {
      send_command(c, BG_RESTORE, 0, now_ms());
      munmap(c, sizeof(*c));
    }
    return true;
  }

  if (id == "id_ludora_dl_toggle") {
    ld_bg_controls *c = open_controls();
    if (c) {
      uint64_t now = now_ms();
      // The service's `action` field is the action it can currently take
      // (BG_PAUSE while a transfer is running, BG_RESUME while paused). Echo
      // it back unchanged; the service rejects a command that is not its
      // current action (mirrors the official overlay's cmd=action).
      int action = __atomic_load_n(&c->action, __ATOMIC_ACQUIRE);
      uint64_t target = __atomic_load_n(&c->target, __ATOMIC_ACQUIRE);
      send_command(c, action, target, now);
      munmap(c, sizeof(*c));
    }
    return true;
  }

  if (!strncmp(id.c_str(), kModePrefix, strlen(kModePrefix))) {
    static const struct {
      const char *suffix;
      int mode;
    } modes[] = {{"auto", BG_AUTO},
                 {"full", BG_FULL},
                 {"balanced", BG_BALANCED},
                 {"game", BG_GAME_FIRST},
                 {"online", BG_ONLINE}};
    for (const auto &m : modes) {
      if (id == std::string(kModePrefix) + m.suffix) {
        ld_bg_controls *c = open_controls();
        if (c) {
          send_command(c, timed_command(m.mode, g_duration), 0, now_ms());
          munmap(c, sizeof(*c));
        }
        return true;
      }
    }
    return false;
  }

  if (!strncmp(id.c_str(), kDurationPrefix, strlen(kDurationPrefix))) {
    // Remember the duration for the next non-auto speed selection.
    static const struct {
      const char *suffix;
      int duration;
    } durations[] = {{"auto", 0}, {"15", 1}, {"30", 2}, {"60", 3}};
    for (const auto &d : durations) {
      if (id == std::string(kDurationPrefix) + d.suffix) {
        g_duration = d.duration;
        return true;
      }
    }
    return false;
  }

  if (id == "id_ludora_dl_hud") {
    // Toggle the read-only overlay by flipping the "hidden" field of the
    // hud-position.json file. A missing file means the overlay is shown at the
    // default position, so start from hidden=false (the service's own default).
    bool hidden = false;
    int x = 0, y = 100;
    char buf[128];
    int fd = open(kHudPosition, O_RDONLY);
    if (fd >= 0) {
      ssize_t n = read(fd, buf, sizeof(buf) - 1);
      close(fd);
      if (n > 0) {
        buf[n] = 0;
        hidden = strstr(buf, "\"hidden\":1") != nullptr;
        int px = 0, py = 0;
        if (sscanf(buf, "{\"x\":%d,\"y\":%d", &px, &py) == 2 && px >= 0 &&
            px <= 100 && py >= 0 && py <= 100) {
          x = px;
          y = py;
        }
      }
    }
    char tmp[] = "/data/ludora/ps5/hud-position.XXXXXX";
    fd = mkstemp(tmp);
    if (fd >= 0) {
      int n = snprintf(buf, sizeof(buf), "{\"x\":%d,\"y\":%d,\"at\":%lld,\"hidden\":%d}\n",
                       x, y, (long long)time(nullptr), hidden ? 0 : 1);
      bool ok = n > 0 && n < (int)sizeof(buf) && write(fd, buf, n) == n;
      close(fd);
      if (ok)
        rename(tmp, kHudPosition);
      else
        unlink(tmp);
    }
    return true;
  }

  return false;
}

// Live status text for the download status row, or an empty string.
std::string ludora_download_status() { return read_progress(); }

// Current hidden state of the read-only overlay (true = hidden). A missing
// file means the overlay is shown, matching the service's default.
bool ludora_download_hud_hidden() {
  char buf[128];
  int fd = open(kHudPosition, O_RDONLY);
  if (fd < 0)
    return false;
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0)
    return false;
  buf[n] = 0;
  return strstr(buf, "\"hidden\":1") != nullptr;
}
