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

#include "config.h"
#include "daemon.h"
#include "errors.h"
#include "log.h"
#include "payload.h"
#include "process.h"
#include "system.h"
#include "system_includes.h"

#include "plugins_internal.h"
#include <deque>
#include <memory>
#include <set>
#include <sys/ptrace.h>

using namespace plugin_detail;

static constexpr int64_t early_load_min_age_ms = 1000;
static constexpr int64_t early_load_give_up_ms = 8000;
static constexpr int64_t early_load_attempt_ms = 1000;
static constexpr useconds_t early_load_step_us = 2000;
static constexpr useconds_t early_load_retry_us = 20000;
static constexpr useconds_t early_load_scan_us = 10000;
static constexpr int64_t early_load_title_wait_ms = 5000;

#ifdef __ORBIS__

static constexpr int early_load_attempts_max = 2;

#endif

#ifdef __PROSPERO__

bool plugin_visible(const process_info &game, const std::string &path) {
  std::string inside = app_sandbox_path(game.tid, path);

  if (!inside.empty() && path_exists(inside.c_str()))
    return true;

  mount_data_now(game.tid);

  if (config_enabled("mounts.external"))
    mount_drives_now(game.tid);

  inside = app_sandbox_path(game.tid, path);

  return !inside.empty() && path_exists(inside.c_str());
}

static void mount_drives_early(const process_info &game, bool wait) {
  if (!config_enabled("mounts.external"))
    return;

  do {
    mount_drives_now(game.tid);

    if (!wait || !drives_pending(game.tid) || refreshed(game).process_id <= 0)
      return;

    usleep(early_load_step_us);
  } while (process_age_ms(game) < early_load_give_up_ms);
}

#endif

#if !(defined(__PROSPERO__))

bool plugin_visible(const process_info &, const std::string &) { return true; }

GameRoom game_room(const process_info &) { return {}; }

static void mount_drives_early(const process_info &, bool) {}

#endif

static bool early_ready(const process_info &game, const process_info &now) {
  return now.name != "SceSysCore.elf" &&
         process_age_ms(game) >= early_load_min_age_ms &&
#ifdef __ORBIS__
         game_ready(now) &&
#endif
         get_module_handle(game.process_id, "libkernel.sprx") &&
         get_module_handle(game.process_id, "libSceLibcInternal.sprx");
}

static constexpr uintptr_t user_space_end = 0x800000000000;
static constexpr uintptr_t main_module_floor = 0x400000;
static constexpr unsigned entry_visible_ms = 3000;
static constexpr size_t entry_scratch_size = 0x1000;
static constexpr size_t entry_patch_size = 2;

#ifdef __PROSPERO__

static constexpr unsigned entry_settle_ms = 1500;
static constexpr unsigned entry_settle_step_ms = 50;
static constexpr int entry_reattach_tries = 5;
static constexpr uint8_t entry_spin[entry_patch_size] = {0xeb, 0xfe};

#endif

struct entry_stop {
  pid_t pid = -1;
  uintptr_t entry = 0;
  uint8_t original[entry_patch_size] = {};
  int protection = 0;
  bool attached = false;
  bool patched = false;
};

static bool exec_finished(const process_info &now) {
#ifdef __ORBIS__
  static constexpr uint64_t busy = P_INEXEC | P_WEXIT | P_WKILLED | P_PPWAIT;
#else
  static constexpr uint64_t busy = P_INEXEC | P_WEXIT | P_WKILLED;
#endif

  return now.name != "SceSysCore.elf" && !(now.flags & busy);
}

static constexpr uint64_t hold_grace_ms = 5000;
static std::atomic<pid_t> held_pid{-1};
static std::atomic<uint64_t> held_until{0};

pid_t held_game_pid() {
  return uptime_ms() < held_until.load() ? held_pid.load() : -1;
}

static unsigned ms_until(uint64_t deadline) {
  const uint64_t now = uptime_ms();

  return now >= deadline ? 0 : (unsigned)(deadline - now);
}

static uintptr_t main_entry(pid_t pid) {
  const intptr_t entry = kernel_dynlib_entry_addr(pid, 0);
  const intptr_t base = kernel_dynlib_mapbase_addr(pid, 0);

  if (entry <= 0)
    return 0;

  const uintptr_t floor = base > 0 ? (uintptr_t)base : main_module_floor;
  uintptr_t address = (uintptr_t)entry;

  if (address < floor)
    address += floor;

  return address < user_space_end ? address : 0;
}

#ifdef __ORBIS__

static constexpr unsigned entry_wait_ms = 15000;
static constexpr unsigned entry_stop_ms = 2000;
static constexpr useconds_t entry_poll_us = 1000;

static int wait_stop(pid_t pid, unsigned timeout_ms, int &signal) {
  const uint64_t deadline = uptime_ms() + timeout_ms;

  for (;;) {
    int status = 0;
    const pid_t result = waitpid(pid, &status, WNOHANG);

    if (result == pid) {
      if (!WIFSTOPPED(status))
        return -1;

      signal = WSTOPSIG(status);

      return 1;
    }

    if (result < 0 && errno != EINTR)
      return -1;

    if (!ms_until(deadline))
      return 0;

    usleep(entry_poll_us);
  }
}

static constexpr uintptr_t entry_trap_advance = 0;
static constexpr uint64_t debug_first_enable = 0x1;
static constexpr uint64_t debug_first_bits = 0xf0003;
static constexpr size_t parent_scan_start = 0x100;
static constexpr size_t parent_scan_slots = 0x40;
static constexpr unsigned attach_wait_ms = 5000;

static bool entry_break(pid_t pid, uintptr_t address) {
  struct dbreg debug {};

  if (ptrace(PT_GETDBREGS, pid, (caddr_t)&debug, 0))
    return false;

  debug.dr[0] = address;
  debug.dr[6] = 0;
  debug.dr[7] =
      (debug.dr[7] & ~debug_first_bits) | (address ? debug_first_enable : 0);

  return !ptrace(PT_SETDBREGS, pid, (caddr_t)&debug, 0);
}

static void entry_restore(entry_stop &stop) {
  if (!stop.patched)
    return;

  stop.patched = false;

  if (!entry_break(stop.pid, 0))
    hen_log(ERROR, "[Plugins] PID %d: could not clear the stop at 0x%lx: %s",
            stop.pid, (unsigned long)stop.entry, sce_error(errno).c_str());
}

static bool entry_arm(entry_stop &stop) {
  stop.patched = entry_break(stop.pid, stop.entry);

  if (!stop.patched)
    hen_log(ERROR, "[Plugins] PID %d: could not place the stop at 0x%lx: %s",
            stop.pid, (unsigned long)stop.entry, sce_error(errno).c_str());

  return stop.patched;
}

static size_t parent_slot(const int32_t *before, const int32_t *after,
                          pid_t parent) {
  size_t slot = 0;
  int found = 0;

  for (size_t index = 0; index < parent_scan_slots; index++)
    if (before[index] != parent && after[index] == parent) {
      slot = parent_scan_start + index * sizeof(int32_t);
      found++;
    }

  return found == 1 ? slot : 0;
}

static bool hold_attach(pid_t pid) {
  const pid_t parent = get_process(pid).parent_id;
  const unsigned long proc = kernel_get_proc(pid);
  int32_t before[parent_scan_slots] = {};
  int32_t after[parent_scan_slots] = {};
  const bool scanned =
      proc && parent > 0 &&
      !kernel_copyout(proc + parent_scan_start, before, sizeof(before));

  if (ptrace(PT_ATTACH, pid, 0, 0))
    return false;

  const size_t slot =
      scanned && !kernel_copyout(proc + parent_scan_start, after, sizeof(after))
          ? parent_slot(before, after, parent)
          : 0;
  const uint64_t deadline = uptime_ms() + attach_wait_ms;
  bool again = false;

  for (;;) {
    int signal = 0;
    const int stopped = wait_stop(pid, 0, signal);

    if (stopped > 0)
      return true;

    const process_info now = get_process(pid);

    if (stopped < 0 || now.process_id <= 0) {
      errno = ESRCH;

      return false;
    }

    if (!again && !(now.flags & P_TRACED)) {
      again = true;

      if (!slot) {
        hen_log(WARN,
                "[Plugins] PID %d: the trace was dropped at the end of exec "
                "and its parent field was not found",
                pid);
        errno = ETIMEDOUT;

        return false;
      }

      int32_t kept = parent;
      int32_t seen = 0;

      ptrace(PT_ATTACH, pid, 0, 0);
      kernel_copyin(&kept, proc + slot, sizeof(kept));
      kernel_copyout(proc + slot, &seen, sizeof(seen));
      hen_log(seen == parent ? INFO : ERROR,
              "[Plugins] PID %d: the trace was dropped at the end of exec; "
              "attached again, parent %d at +0x%zx reads %d",
              pid, (int)parent, slot, (int)seen);
    }

    if (!ms_until(deadline)) {
      errno = ETIMEDOUT;

      return false;
    }

    usleep(entry_poll_us);
  }
}

#else

static constexpr unsigned entry_reach_step_ms = 250;
static constexpr int entry_reach_tries = 20;

static bool entry_write(const entry_stop &stop, const uint8_t *bytes) {
  return !kernel_proc_copyin(stop.pid, bytes, stop.entry, entry_patch_size);
}

static void entry_restore(entry_stop &stop) {
  if (!stop.patched)
    return;

  stop.patched = false;

  if (!entry_write(stop, stop.original))
    hen_log(ERROR, "[Plugins] PID %d: could not put back the bytes at 0x%lx",
            stop.pid, (unsigned long)stop.entry);
}

#endif

static void entry_release(entry_stop &stop) {
  entry_restore(stop);

  if (stop.attached && pt_detach(stop.pid, 0))
    hen_log(ERROR, "[Plugins] PID %d: detach failed: %s", stop.pid,
            sce_error(errno).c_str());

  stop.attached = false;
}

#ifdef __ORBIS__

static bool entry_wait(entry_stop &stop, struct reg &regs) {
  const pid_t pid = stop.pid;
  const uint64_t deadline = uptime_ms() + entry_wait_ms;
  int resume = SIGCONT;

  for (;;) {
    if (pt_continue(pid, resume)) {
      hen_log(ERROR, "[Plugins] PID %d: could not resume toward its entry: %s",
              pid, sce_error(errno).c_str());
      return false;
    }

    int signal = 0;
    const int stopped = wait_stop(pid, ms_until(deadline), signal);

    if (stopped < 0) {
      hen_log(INFO, "[Plugins] PID %d ended before reaching its entry", pid);
      stop.attached = false;
      stop.patched = false;

      return false;
    }

    if (!stopped) {
      hen_log(FAIL, "[Plugins] PID %d did not reach its entry in %u ms", pid,
              entry_wait_ms);
      kill(pid, SIGSTOP);

      int ignored = 0;

      if (wait_stop(pid, entry_stop_ms, ignored) <= 0) {
        hen_log(WARN,
                "[Plugins] PID %d did not stop when asked; the stop at 0x%lx "
                "stays in place",
                pid, (unsigned long)stop.entry);
        stop.attached = false;
        stop.patched = false;
      }

      return false;
    }

    if (!pt_getregs(pid, &regs) && signal == SIGTRAP &&
        regs.r_rip == stop.entry + entry_trap_advance)
      return true;

    resume = signal == SIGTRAP || signal == SIGSTOP ? 0 : signal;
  }
}

static void free_stalled(pid_t pid) {
  kill(pid, SIGCONT);

  for (int attempt = 0; attempt < 20; attempt++) {
    const process_info now = get_process(pid);

    if (now.process_id <= 0 || !(now.flags & P_TRACED)) {
      hen_log(WARN,
              "[Plugins] PID %d is not traced any more (state %d flags 0x%lx)",
              pid, now.state, (unsigned long)now.flags);
      return;
    }

    if (!pt_detach(pid, 0)) {
      hen_log(WARN, "[Plugins] PID %d detached after the attach stalled", pid);
      return;
    }

    kill(pid, SIGCONT);
    usleep(100000);
  }

  hen_log(WARN, "[Plugins] PID %d is still traced after the attach stalled",
          pid);
}

static bool stop_at_entry(entry_stop &stop, struct reg &regs) {
  if (!hold_attach(stop.pid)) {
    const int error = errno;

    hen_log(ERROR,
            "[Plugins] PID %d: could not attach to hold it at its entry: %s",
            stop.pid, sce_error(error).c_str());

    if (error == ETIMEDOUT)
      free_stalled(stop.pid);

    return false;
  }

  stop.attached = true;

  if (!entry_arm(stop) || !entry_wait(stop, regs))
    return false;

  regs.r_rip = stop.entry;

  if (pt_setregs(stop.pid, &regs) && pt_setregs(stop.pid, &regs)) {
    hen_log(ERROR, "[Plugins] PID %d: could not step back onto its entry: %s",
            stop.pid, sce_error(errno).c_str());
    return false;
  }

  entry_restore(stop);

  return true;
}

#else

static bool stop_at_entry(entry_stop &stop, struct reg &regs) {
  const pid_t pid = stop.pid;

  if (kernel_proc_copyout(pid, stop.entry, stop.original, entry_patch_size) ||
      (!stop.original[0] && !stop.original[1])) {
    hen_log(FAIL, "[Plugins] PID %d: entry 0x%lx is not readable", pid,
            (unsigned long)stop.entry);
    return false;
  }

  if (!entry_write(stop, entry_spin)) {
    hen_log(ERROR, "[Plugins] PID %d: could not place the stop at 0x%lx", pid,
            (unsigned long)stop.entry);
    return false;
  }

  stop.patched = true;

  for (int attempt = 0; attempt < entry_reach_tries; attempt++) {
    usleep(entry_reach_step_ms * 1000);

    if (get_process(pid).process_id <= 0) {
      stop.patched = false;
      return false;
    }

    if (pt_attach(pid))
      continue;

    stop.attached = true;

    if (!pt_getregs(pid, &regs) && regs.r_rip == stop.entry) {
      entry_restore(stop);
      return true;
    }

    pt_detach(pid, 0);
    stop.attached = false;
  }

  hen_log(FAIL, "[Plugins] PID %d did not reach its entry in %u ms", pid,
          entry_reach_tries * entry_reach_step_ms);
  return false;
}

#endif

#ifdef __PROSPERO__

static constexpr size_t stub_entry_size = entry_patch_size + 5;
static constexpr size_t stub_flag_size = 0x10;
static constexpr size_t stub_leave_size = 0x40;
static constexpr size_t stub_call_size = 0x80;
static constexpr size_t stub_text_size = 18;
static constexpr size_t stub_room_min = 0x200;
static constexpr uintptr_t stub_page = 0x4000;
static constexpr unsigned stub_enter_ms = 15000;
static constexpr unsigned stub_call_ms = 30000;
static constexpr useconds_t stub_poll_us = 1000;
static constexpr useconds_t slot_poll_us = 200;
static constexpr unsigned stub_alive_every = 100;
static constexpr uint32_t pt_gnu_relro = 0x6474e552;
static constexpr uint32_t pt_sce_relro = 0x61000010;

struct entry_stub {
  pid_t pid = -1;
  uintptr_t entry = 0;
  uint8_t original[stub_entry_size] = {};
  uintptr_t code = 0;
  uintptr_t code_end = 0;
  uintptr_t flag = 0;
  uintptr_t flag_end = 0;
  uintptr_t gate = 0;
  uint32_t step = 0;
  uintptr_t slot = 0;
  bool locked = false;
  bool stuck = false;
};

enum class StubEntry { NoRoom, Entered, Missed };

struct stub_code {
  uintptr_t at = 0;
  std::vector<uint8_t> bytes;
  bool fits = true;

  uintptr_t here() const { return at + bytes.size(); }

  void raw(std::initializer_list<uint8_t> list) {
    bytes.insert(bytes.end(), list);
  }

  void value(uint64_t number, size_t size) {
    for (size_t i = 0; i < size; i++)
      bytes.push_back((uint8_t)(number >> (8 * i)));
  }

  void relative(uintptr_t target, size_t tail) {
    const int64_t distance = (int64_t)target - (int64_t)(here() + 4 + tail);

    fits = fits && distance == (int32_t)distance;
    value((uint64_t)distance, 4);
  }

  void state(uintptr_t flag, uint32_t step) {
    raw({0xc7, 0x05});
    relative(flag, 4);
    value(step, 4);
  }

  void keep_result(uintptr_t slot) {
    raw({0x48, 0x89, 0x05});
    relative(slot, 0);
  }

  void jump(uintptr_t target) {
    raw({0xe9});
    relative(target, 0);
  }

  void jump_far(uintptr_t target) {
    raw({0x49, 0xbb});
    value(target, 8);
    raw({0x41, 0xff, 0xe3});
  }

  void save_state() {
    raw({0x9c, 0x50, 0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x41, 0x50, 0x41,
         0x51, 0x41, 0x52, 0x41, 0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
         0x41, 0x57, 0x48, 0x89, 0xe3, 0x48, 0x83, 0xe4, 0xf0});
  }
};

static bool stub_write(const entry_stub &stub, uintptr_t address,
                       const void *bytes, size_t size) {
  return !kernel_proc_copyin(stub.pid, bytes, address, size);
}

static bool stub_filler(pid_t pid, uintptr_t start, uintptr_t end) {
  std::vector<uint8_t> bytes(end - start);

  if (kernel_proc_copyout(pid, start, bytes.data(), bytes.size()))
    return false;

  for (uint8_t byte : bytes)
    if (byte != bytes[0])
      return false;

  return bytes[0] == 0x00 || bytes[0] == 0xcc;
}

static bool stub_padding(const process_info &game, entry_stub &stub) {
  const pid_t pid = game.process_id;
  dynlib_obj_t module{};
  char name[PATH_MAX] = {};
  std::vector<Elf64_Phdr> phdrs;

  if (kernel_dynlib_obj(pid, 0, &module) || !module.mapbase ||
      kernel_dynlib_path(pid, 0, name, sizeof(name)))
    return false;

  const std::string path = !strncmp(name, "/app0/", 6)
                               ? app_sandbox_path(game.tid, name)
                               : std::string(name);

  if (path.empty() || !self_program_headers(path, phdrs))
    return false;

  uintptr_t lowest = UINTPTR_MAX;

  for (const Elf64_Phdr &segment : phdrs)
    if (segment.p_type == PT_LOAD && segment.p_memsz &&
        (segment.p_flags & (PF_R | PF_W | PF_X)))
      lowest = std::min<uintptr_t>(lowest, segment.p_vaddr & ~(stub_page - 1));

  if (lowest == UINTPTR_MAX || lowest > module.mapbase)
    return false;

  const uintptr_t shift = module.mapbase - lowest;
  uintptr_t code = 0, code_end = 0, flag = 0, flag_end = 0;

  for (const Elf64_Phdr &segment : phdrs) {
    if (segment.p_type != PT_LOAD || !segment.p_memsz ||
        !(segment.p_flags & (PF_X | PF_W)))
      continue;

    const uintptr_t end = shift + segment.p_vaddr + segment.p_memsz;
    const uintptr_t start = (end + 0xf) & ~(uintptr_t)0xf;
    uintptr_t limit = (end + stub_page - 1) & ~(stub_page - 1);
    bool frozen = false;

    for (const Elf64_Phdr &other : phdrs) {
      const uintptr_t begin = shift + other.p_vaddr;

      if (other.p_type == PT_LOAD && other.p_memsz &&
          (other.p_flags & (PF_R | PF_W | PF_X)) && begin >= end)
        limit = std::min(limit, begin);

      if ((other.p_type == pt_gnu_relro || other.p_type == pt_sce_relro) &&
          begin < limit &&
          ((begin + other.p_memsz + stub_page - 1) & ~(stub_page - 1)) > end)
        frozen = true;
    }

    if (start >= limit)
      continue;

    if ((segment.p_flags & PF_X) && !(segment.p_flags & PF_W) &&
        limit - start > code_end - code) {
      code = start;
      code_end = limit;
    } else if ((segment.p_flags & PF_W) && !frozen &&
               limit - start > flag_end - flag) {
      flag = start;
      flag_end = limit;
    }
  }

  stub.code = code;
  stub.code_end = code_end;
  stub.flag = flag;
  stub.flag_end = flag_end;

  return true;
}

static bool stub_room(const process_info &game, entry_stub &stub) {
  uint8_t used[stub_flag_size] = {};
  static const uint8_t clear[stub_flag_size] = {};

  if (stub_padding(game, stub) && stub.code_end - stub.code >= stub_room_min &&
      stub.flag_end - stub.flag >= stub_flag_size &&
      stub_filler(stub.pid, stub.code, stub.code_end) &&
      !kernel_proc_copyout(stub.pid, stub.flag, used, sizeof(used)) &&
      !memcmp(used, clear, sizeof(used)))
    return true;

  stub.code = stub.code_end = stub.flag = stub.flag_end = 0;

  return false;
}

GameRoom game_room(const process_info &game) {
  static const char *const calls[][2] = {
      {"scePadReadState", "scePadRead"},
      {"sceSystemServiceGetStatus", "sceSystemServiceReceiveEvent"}};
  GameRoom room;
  entry_stub stub;

  if (!game.tid.starts_with("PPSA") || !stub_padding(game, stub))
    return room;

  const uintptr_t at = (stub.flag_end - game_room_size) & ~(uintptr_t)0xf;

  if (stub.flag_end < game_room_size ||
      at < stub.flag + stub_flag_size + kHfrDataRoom)
    return room;

  for (const auto &names : calls) {
    std::vector<uintptr_t> slots[2];

    import_slots(game.process_id, UINT32_MAX, names, slots, "/app0/");

    for (std::vector<uintptr_t> &found : slots)
      if (!found.empty()) {
        room.at = at;
        room.slots = std::move(found);

        return room;
      }
  }

  return room;
}

static bool stub_run(entry_stub &stub, stub_code &code) {
  const uintptr_t previous = stub.gate;
  static const uint8_t open = 0x00;

  code.state(stub.flag, ++stub.step);

  const uintptr_t gate = code.here();

  code.raw({0xeb, 0xfe});

  if (!code.fits || code.here() + stub_leave_size > stub.code_end ||
      !stub_write(stub, code.at, code.bytes.data(), code.bytes.size()))
    return false;

  stub.gate = gate;

  return !previous || stub_write(stub, previous + 1, &open, sizeof(open));
}

static uintptr_t stub_next(const entry_stub &stub, size_t size) {
  stub_code back;

  back.at = stub.gate + 2;

  if (back.at + size + stub_leave_size <= stub.code_end ||
      stub.code + size > stub.gate)
    return back.at;

  back.jump(stub.code);

  return back.fits && stub_write(stub, back.at, back.bytes.data(),
                                 back.bytes.size())
             ? stub.code
             : back.at;
}

static bool stub_wait(const entry_stub &stub, const process_info &game,
                      unsigned timeout_ms, intptr_t &result) {
  const uint64_t deadline = uptime_ms() + timeout_ms;

  for (unsigned round = 0;; round++) {
    uint32_t state = 0;

    if (!kernel_proc_copyout(stub.pid, stub.flag, &state, sizeof(state)) &&
        state == stub.step)
      return !kernel_proc_copyout(stub.pid, stub.flag + 8, &result,
                                  sizeof(result));

    if ((round % stub_alive_every == 0 &&
         !same_instance(get_process(stub.pid), game)) ||
        !ms_until(deadline))
      return false;

    usleep(stub_poll_us);
  }
}

static void stub_leave(entry_stub &stub);

static bool slot_room(const process_info &game, entry_stub &stub) {
  if (!stub_padding(game, stub) || !stub.flag ||
      stub.flag_end - stub.flag <
          game_room_size + stub_flag_size + kHfrDataRoom + stub_room_min)
    return false;

  const uintptr_t end = (stub.flag_end - game_room_size) & ~(uintptr_t)0xf;

  stub.flag_end = stub.flag + stub_flag_size + kHfrDataRoom;
  stub.code = stub.flag_end;
  stub.code_end = end;

  return stub_filler(stub.pid, stub.flag, end);
}

static bool slot_find(const process_info &game, entry_stub &stub,
                      dynlib_obj_t &module) {
  static const char *const names[2] = {"_init_env", "atexit"};
  std::vector<uintptr_t> found[2];

  if (kernel_dynlib_obj(stub.pid, 0, &module) || !module.mapbase)
    return false;

  import_slots(stub.pid, UINT32_MAX, names, found, "/app0/eboot.bin");

  for (const std::vector<uintptr_t> &slots : found)
    if (slots.size() == 1) {
      stub.slot = slots[0];
      return true;
    }

  hen_log(WARN, "[Plugins] PID %d: %s imports none of the functions its start "
                "calls",
          stub.pid, game.tid.c_str());

  return false;
}

static bool slot_arm(const process_info &game, entry_stub &stub) {
  const uint64_t deadline = uptime_ms() + stub_enter_ms;
  dynlib_obj_t module{};
  stub_code code;

  stub.gate = stub.step = 0;

  if (!slot_room(game, stub)) {
    hen_log(WARN, "[Plugins] PID %d: no room in the data of %s to hold it",
            stub.pid, game.tid.c_str());
    return false;
  }

  if (!slot_find(game, stub, module))
    return false;

  code.at = stub.code;
  code.save_state();

  if (!stub_run(stub, code) || !open_room(stub.pid, stub.code)) {
    hen_log(ERROR, "[Plugins] PID %d: could not place its loader at 0x%lx",
            stub.pid, (unsigned long)stub.code);
    return false;
  }

  for (unsigned round = 0;; round++) {
    uint64_t target = 0, now = 0;

    if (!kernel_proc_copyout(stub.pid, stub.slot, &target, sizeof(target)) &&
        target >= module.mapbase + module.mapsize) {
      stub.entry = target;

      if (stub_write(stub, stub.slot, &stub.code, sizeof(stub.code)) &&
          !kernel_proc_copyout(stub.pid, stub.slot, &now, sizeof(now)) &&
          now == stub.code)
        return true;

      stub_write(stub, stub.slot, &target, sizeof(target));
      hen_log(ERROR, "[Plugins] PID %d: its import at 0x%lx cannot be changed",
              stub.pid, (unsigned long)stub.slot);

      return false;
    }

    if ((round % stub_alive_every == 0 &&
         !same_instance(get_process(stub.pid), game)) ||
        !ms_until(deadline))
      return false;

    usleep(slot_poll_us);
  }
}

static StubEntry slot_wait(const process_info &game, entry_stub &stub) {
  intptr_t ignored = 0;
  const bool entered = stub_wait(stub, game, stub_enter_ms, ignored);

  if (!stub_write(stub, stub.slot, &stub.entry, sizeof(stub.entry)))
    hen_log(ERROR, "[Plugins] PID %d: could not put back its import at 0x%lx",
            stub.pid, (unsigned long)stub.slot);

  if (entered) {
    hen_log(DEBUG, "[Plugins] PID %d held at its first call, before main",
            stub.pid);
    return StubEntry::Entered;
  }

  stub_leave(stub);
  hen_log(FAIL, "[Plugins] PID %d did not reach its first call in %u ms",
          stub.pid, stub_enter_ms);

  return StubEntry::Missed;
}

static StubEntry stub_enter(const process_info &game, uintptr_t entry,
                            entry_stub &stub) {
  const bool native = game.tid.starts_with("PPSA");

  stub.pid = game.process_id;
  stub.entry = entry;
  stub.locked =
      kernel_proc_copyout(stub.pid, entry, stub.original, stub_entry_size);

  if (stub.locked && native && slot_arm(game, stub)) {
    const StubEntry held = slot_wait(game, stub);

    stub.locked =
        kernel_proc_copyout(stub.pid, entry, stub.original, stub_entry_size);

    return held;
  }

  if (stub.locked || (!stub.original[0] && !stub.original[1]) ||
      !stub_write(stub, entry, entry_spin, entry_patch_size)) {
    hen_log(FAIL, "[Plugins] PID %d: entry 0x%lx is not readable", stub.pid,
            (unsigned long)entry);
    return StubEntry::Missed;
  }

  stub_code code;

  code.at = 0;

  if (stub_room(game, stub)) {
    code.at = stub.code;
    code.save_state();
  }

  stub_code jump;
  static const uint8_t open = 0x00;

  jump.at = entry + entry_patch_size;
  jump.jump(stub.code);

  if (!code.at || !jump.fits || !stub_run(stub, code) ||
      !stub_write(stub, jump.at, jump.bytes.data(), jump.bytes.size()) ||
      !stub_write(stub, entry + 1, &open, sizeof(open))) {
    const bool armed = native && slot_arm(game, stub);

    if (!stub_write(stub, entry, stub.original, stub_entry_size))
      hen_log(ERROR, "[Plugins] PID %d: could not put back the bytes at 0x%lx",
              stub.pid, (unsigned long)entry);

    if (armed)
      return slot_wait(game, stub);

    stub.gate = stub.code = stub.code_end = stub.slot = 0;

    hen_log(INFO,
            "[Plugins] PID %d: no room in %s for the entry loader; holding it "
            "with ptrace",
            stub.pid, game.tid.c_str());

    return StubEntry::NoRoom;
  }

  intptr_t ignored = 0;
  const bool entered = stub_wait(stub, game, stub_enter_ms, ignored);

  if (!stub_write(stub, entry, stub.original, stub_entry_size))
    hen_log(ERROR, "[Plugins] PID %d: could not put back the bytes at 0x%lx",
            stub.pid, (unsigned long)entry);

  if (entered)
    return StubEntry::Entered;

  stub_leave(stub);
  hen_log(FAIL, "[Plugins] PID %d did not reach its entry in %u ms", stub.pid,
          stub_enter_ms);

  return StubEntry::Missed;
}

static bool stub_call(entry_stub &stub, const process_info &game,
                      intptr_t function, const uint64_t args[6],
                      const std::string *text, intptr_t &result) {
  static constexpr uint8_t load[6][2] = {{0x48, 0xbf}, {0x48, 0xbe},
                                         {0x48, 0xba}, {0x48, 0xb9},
                                         {0x49, 0xb8}, {0x49, 0xb9}};
  const size_t room = text ? (text->size() + 1 + 0xf) & ~(size_t)0xf : 0;
  stub_code code;

  if (stub.stuck)
    return false;

  code.at = stub_next(stub, stub_call_size + room / 8 * stub_text_size);

  if (text) {
    code.raw({0x48, 0x81, 0xec});
    code.value(room, 4);

    for (size_t at = 0; at < room; at += 8) {
      uint64_t chunk = 0;

      if (at <= text->size())
        memcpy(&chunk, text->c_str() + at,
               std::min<size_t>(8, text->size() + 1 - at));

      code.raw({0x48, 0xb8});
      code.value(chunk, 8);
      code.raw({0x48, 0x89, 0x84, 0x24});
      code.value(at, 4);
    }
  }

  for (int i = 0; i < 6; ++i) {
    code.raw({load[i][0], load[i][1]});
    code.value(args[i], 8);
  }

  if (text)
    code.raw({0x48, 0x89, 0xe7});

  code.raw({0x48, 0xb8});
  code.value((uint64_t)function, 8);
  code.raw({0xff, 0xd0});

  if (room) {
    code.raw({0x48, 0x81, 0xc4});
    code.value(room, 4);
  }

  code.keep_result(stub.flag + 8);

  if (!stub_run(stub, code)) {
    hen_log(ERROR, "[Plugins] PID %d: no room left at its entry for the call",
            stub.pid);
    return false;
  }

  stub.stuck = !stub_wait(stub, game, stub_call_ms, result);

  return !stub.stuck;
}

static bool stub_reserve(entry_stub &stub, uintptr_t &code, uintptr_t &data) {
  const uintptr_t at = (stub.code_end - kHfrCodeRoom) & ~(uintptr_t)0xf;
  const uintptr_t slot = stub.flag + stub_flag_size;
  static const uint8_t clear[kHfrDataRoom] = {};
  uint8_t used[kHfrDataRoom] = {};

  if (at < stub.gate + stub_room_min || slot + sizeof(used) > stub.flag_end ||
      kernel_proc_copyout(stub.pid, slot, used, sizeof(used)) ||
      memcmp(used, clear, sizeof(used)))
    return false;

  stub.code_end = at;
  code = at;
  data = slot;

  return true;
}

static void hold_120hz(const process_info &game, entry_stub *stub) {
  uintptr_t code = 0, data = 0;

  if (!wants_120hz(game.tid))
    return;

  if (stub && !stub_reserve(*stub, code, data)) {
    hen_log(WARN, "[120Hz] %s has no room for the 120Hz request",
            game.tid.c_str());
    return;
  }

  enable_120hz(game, code, data);
}

static void stub_leave(entry_stub &stub) {
  if (!stub.gate)
    return;

  stub_code code;
  static const uint8_t open = 0x00;

  code.at = stub.gate + 2;
  code.raw({0x48, 0x89, 0xdc, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41,
            0x5c, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5d,
            0x5f, 0x5e, 0x5a, 0x59, 0x5b, 0x58, 0x9d});

  if (stub.slot)
    code.jump_far(stub.entry);
  else
    code.jump(stub.entry);

  if (!code.fits ||
      !stub_write(stub, code.at, code.bytes.data(), code.bytes.size()) ||
      !stub_write(stub, stub.gate + 1, &open, sizeof(open)))
    hen_log(ERROR,
            "[Plugins] PID %d: could not let its main thread go on from 0x%lx",
            stub.pid, (unsigned long)stub.gate);

  stub.gate = 0;
}

static bool entry_park(entry_stop &stop) {
  if (!entry_write(stop, entry_spin)) {
    hen_log(ERROR, "[Plugins] PID %d: could not park its main thread at 0x%lx",
            stop.pid, (unsigned long)stop.entry);
    return false;
  }

  stop.patched = true;

  if (pt_detach(stop.pid, 0)) {
    hen_log(ERROR, "[Plugins] PID %d: detach failed while parking: %s",
            stop.pid, sce_error(errno).c_str());
    return false;
  }

  stop.attached = false;

  return true;
}

static void entry_unpark(entry_stop &stop, const process_info &game) {
  for (unsigned waited = 0; waited < entry_settle_ms;
       waited += entry_settle_step_ms) {
    if (!same_instance(get_process(stop.pid), game)) {
      stop.patched = false;
      return;
    }

    usleep(entry_settle_step_ms * 1000);
  }

  for (int attempt = 0; attempt < entry_reattach_tries && !stop.attached;
       attempt++) {
    stop.attached = !pt_attach(stop.pid);

    if (!stop.attached)
      usleep(100000);
  }

  if (!stop.attached) {
    hen_log(ERROR,
            "[Plugins] PID %d: could not stop it again, its main thread stays "
            "parked at 0x%lx",
            stop.pid, (unsigned long)stop.entry);
    return;
  }

  struct reg regs {};

  if (!pt_getregs(stop.pid, &regs) && regs.r_rip != stop.entry)
    hen_log(WARN, "[Plugins] PID %d: its main thread is at 0x%lx, not at 0x%lx",
            stop.pid, (unsigned long)regs.r_rip, (unsigned long)stop.entry);
}

#endif

struct started_plugin {
  const std::string *path = nullptr;
  uint32_t handle = 0;
  PluginCall call{};
};

struct held_plugins {
  intptr_t scratch = 0;
  std::vector<started_plugin> started;
  bool settle = false;
  bool closed = false;
#ifdef __PROSPERO__
  entry_stub *stub = nullptr;
#endif
};

static bool closed_while(const process_info &game, held_plugins &held,
                         const std::string &path, const PluginCall &call) {
  if (call.failure != PluginFailure::TimedOut ||
      same_instance(get_process(game.process_id), game))
    return false;

  held.closed = true;
  hen_log(FAIL, "[Plugins] %s closed while %s was starting at its entry",
          game.tid.c_str(), path.c_str());

  return true;
}

static bool held_call(const process_info &game, held_plugins &held,
                      intptr_t function, const std::string *text,
                      intptr_t &result) {
  uint64_t args[6] = {};

#ifdef __PROSPERO__
  if (held.stub)
    return stub_call(*held.stub, game, function, args, text, result);
#endif

  if (text) {
    if (pt_copyin(game.process_id, text->c_str(), held.scratch,
                  text->size() + 1))
      return false;

    args[0] = (uint64_t)held.scratch;
  }

  return !pt_call(game.process_id, function, args, &result);
}

static PluginCall start_module(const process_info &game, held_plugins &held,
                               const std::string &path, uint32_t &handle) {
  const pid_t pid = game.process_id;
  PluginCall call{};

  if (path.size() >= entry_scratch_size) {
    call.failure = PluginFailure::BadPath;
    return call;
  }

  const intptr_t loader = pt_resolve(pid, "sceKernelLoadStartModule");

  if (loader <= 0) {
    call.failure = PluginFailure::NoLoader;
    return call;
  }

  intptr_t result = -1;

  if (!held_call(game, held, loader, &path, result)) {
    call.failure = PluginFailure::TimedOut;
    return call;
  }

  const int32_t started = (int32_t)result;

  if (started <= 0) {
    call.result = started;
    call.failure = PluginFailure::Rejected;
    return call;
  }

  call.done = true;
  handle = (uint32_t)started;
#ifdef __PROSPERO__
  plugin_text_readable(pid, handle, path.c_str());
#endif

  return call;
}

static void enter_plugin(const process_info &game, held_plugins &held,
                         uint32_t handle, PluginCall &call) {
  const intptr_t entry =
      kernel_dynlib_dlsym(game.process_id, handle, "plugin_load");

  if (entry <= 0)
    return;

  intptr_t result = -1;

  if (!held_call(game, held, entry, nullptr, result)) {
    call.failure = PluginFailure::TimedOut;
    return;
  }

  call.entered = true;
  call.result = (int32_t)result;
}

static bool visible_within(const process_info &game, const std::string &path,
                           unsigned timeout_ms) {
  const uint64_t deadline = uptime_ms() + timeout_ms;

  while (!plugin_visible(game, path)) {
    if (!ms_until(deadline))
      return false;

    usleep(early_load_step_us);
  }

  return true;
}

static void start_held(const process_info &game,
                       const std::vector<std::string> &paths,
                       held_plugins &held, bool load) {
  const pid_t pid = game.process_id;

#ifdef __PROSPERO__
  if (load && !held.stub) {
#else
  if (load) {
#endif
    held.scratch = pt_mmap(pid, 0, entry_scratch_size, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (held.scratch <= 0) {
      hen_log(FAIL, "[Plugins] PID %d: no room to stage the plugin path: %s",
              pid, sce_error(errno).c_str());
      held.scratch = 0;

      return;
    }
  }

  for (const std::string &path : paths) {
    if (plugin_loaded(pid, path.c_str()))
      continue;

    if (!visible_within(game, path, entry_visible_ms)) {
      hen_log(FAIL,
              "[Plugins] %s never appeared inside %s before the game's "
              "entry",
              path.c_str(), game.tid.c_str());
      continue;
    }

    if (!load)
      continue;

    make_plugin_executable(path);

    started_plugin plugin;

    plugin.path = &path;
    hen_log(DEBUG, "[Plugins] PID %d: starting %s at its entry", pid,
            path.c_str());
    plugin.call = start_module(game, held, path, plugin.handle);

    if (plugin.call.done) {
      held.settle = held.settle ||
                    kernel_dynlib_dlsym(pid, plugin.handle, "plugin_load") > 0;
      held.started.push_back(plugin);
      continue;
    }

    if (closed_while(game, held, path, plugin.call))
      break;

    log_plugin_call("entry load", path, pid, plugin.call);

    if (plugin.call.failure == PluginFailure::TimedOut)
      break;
  }
}

#ifdef __PROSPERO__

static void start_held_elfs(const process_info &game,
                            const std::vector<std::string> &paths,
                            held_plugins &held) {
  GameRoom room;

  room.call = [&](intptr_t function, const uint64_t args[6],
                  intptr_t &result) {
    return stub_call(*held.stub, game, function, args, nullptr, result);
  };

  for (const std::string &path : paths) {
    if (held.stub->stuck)
      break;

    hen_log(DEBUG, "[Plugins] PID %d: starting %s at its entry",
            game.process_id, path.c_str());

    if (start_elf_plugin(game, path, room))
      held.settle = true;
  }
}

#endif

static void enter_held(const process_info &game, held_plugins &held) {
  const pid_t pid = game.process_id;

  if (held.scratch > 0)
    pt_munmap(pid, held.scratch, entry_scratch_size);

  for (started_plugin &plugin : held.started) {
    enter_plugin(game, held, plugin.handle, plugin.call);

    if (closed_while(game, held, *plugin.path, plugin.call))
      break;

    log_plugin_call("entry load", *plugin.path, pid, plugin.call);

    if (plugin.call.failure == PluginFailure::TimedOut)
      break;
  }
}

static constexpr size_t launcher_image_max = 0x100000;
static constexpr size_t launcher_page = 0x4000;
static constexpr size_t launcher_path_max = 128;
static const std::string launcher_name = "eboot.bin";
static const std::string launcher_folder = "/app0/";
static const std::string launcher_suffix = ".elf";

static std::string launcher_target(pid_t pid) {
  dynlib_obj_t module{};

  if (get_process(pid).name != launcher_name ||
      kernel_dynlib_obj(pid, 0, &module) || !module.mapbase ||
      !module.mapsize || module.mapsize > launcher_image_max)
    return {};

  std::string image(module.mapsize, '\0');

  for (size_t at = 0; at < image.size(); at += launcher_page)
#ifdef __PROSPERO__
    kernel_proc_copyout(pid, module.mapbase + at, &image[at],
                        std::min(launcher_page, image.size() - at));
#else
    pt_copyout(pid, (intptr_t)(module.mapbase + at), &image[at],
               std::min(launcher_page, image.size() - at));
#endif

  for (size_t at = image.find(launcher_folder); at != std::string::npos;
       at = image.find(launcher_folder, at + 1)) {
    const std::string path = image.c_str() + at;

    if (path.size() > launcher_folder.size() + launcher_suffix.size() &&
        path.size() < launcher_path_max &&
        !path.compare(path.size() - launcher_suffix.size(),
                      launcher_suffix.size(), launcher_suffix))
      return path;
  }

  return {};
}

struct early_plugins {
  std::vector<std::string> modules;
  std::vector<std::string> elfs;
};

static bool load_before_main(const process_info &game,
                             const early_plugins &plugins, abi_spoof &spoof,
                             bool &loaded) {
  const pid_t pid = game.process_id;
  std::vector<std::string> loads;
  uintptr_t entry = 0;

  while (!entry) {
    if (process_age_ms(game) >= early_load_give_up_ms) {
      hen_log(FAIL, "[Plugins] PID %d: no main module entry within %lld ms",
              pid, (long long)early_load_give_up_ms);
      return false;
    }

    const process_info now = get_process(pid);

    if (!same_instance(now, game))
      return true;

    if (exec_finished(now))
      entry = main_entry(pid);

    if (!entry)
      usleep(early_load_step_us);
  }

  entry_stop stop;
  struct reg regs {};

  stop.pid = pid;
  stop.entry = entry;

  held_plugins held;

#ifdef __PROSPERO__
  entry_stub stub;
  const bool native = game.tid.starts_with("PPSA");
  const bool patching = patches_wanted(game.tid);
  const StubEntry stubbed = !native && (patching || wants_120hz(game.tid))
                                ? StubEntry::NoRoom
                                : stub_enter(game, entry, stub);

  if (stubbed == StubEntry::Missed)
    return false;

  if (stubbed == StubEntry::NoRoom && native && !patching &&
      plugins.modules.empty()) {
    if (wants_120hz(game.tid))
      hen_log(WARN, "[120Hz] %s has no room for the 120Hz request",
              game.tid.c_str());

    mount_drives_early(game, true);

    return true;
  }

  if (stubbed == StubEntry::Entered)
    held.stub = &stub;
  else
#endif
      if (!stop_at_entry(stop, regs)) {
    entry_release(stop);

    return false;
  }

  const std::string target = launcher_target(pid);

  if (!target.empty()) {
    entry_release(stop);
#ifdef __PROSPERO__
    stub_leave(stub);
#endif

    hen_log(INFO,
            "[Plugins] PID %d only starts %s; its plugins load at the entry of "
            "that program",
            pid, target.c_str());

    return true;
  }

  held_pid = pid;
  held_until = UINT64_MAX;

  mount_drives_early(game, false);

#ifdef __PROSPERO__
  apply_patches(game, stub.code, stub.code_end, stub.locked);
  hold_120hz(game, held.stub);
  allow_4k_output(game);
  wait_game_flexible(pid);
#else
  apply_patches(game);
#endif

  for (const std::string &path : plugins.modules)
    loads.push_back(spoof.path_for(path, game.tid, pid));

  if (!loads.empty())
    start_held(game, loads, held, true);

#ifdef __PROSPERO__
  const GameRights rights(pid);

  if (held.stub && !held.closed)
    start_held_elfs(game, plugins.elfs, held);

  if (held.stub && held.settle)
    usleep(entry_settle_ms * 1000);
  else if (held.settle && entry_park(stop))
    entry_unpark(stop, game);

  if (held.stub && !plugins.elfs.empty() && !held.closed && !rights.restore())
    hen_log(ERROR, "[Plugins] PID %d: could not put its rights back", pid);

  if (stop.attached || held.stub)
#else
  if (stop.attached)
#endif
    enter_held(game, held);
  else if (!held.started.empty())
    hen_log(ERROR,
            "[Plugins] PID %d: could not stop it again to call plugin_load",
            pid);

  entry_release(stop);
#ifdef __PROSPERO__
  if (held.closed)
    stub.gate = 0;

  stub_leave(stub);
#endif

  held_until = uptime_ms() + hold_grace_ms;

  if (held.closed)
    return true;

  hen_log(INFO, "[Plugins] PID %d released %lld ms after launch", pid,
          (long long)process_age_ms(game));

  loaded = true;

  return true;
}

static void early_load(const process_info &game) {
  const pid_t pid = game.process_id;
  early_plugins plugins;
  const std::vector<std::string> &paths = plugins.modules;

  for (const plugin_binding &binding : plugin_bindings())
    if (!plugin_auto_titles(&binding).empty() &&
        plugin_auto(&binding, game.tid))
      (elf_plugin(binding.path) ? plugins.elfs : plugins.modules)
          .push_back(ready_plugin(binding.path));

  const bool patching = patches_wanted(game.tid);
#ifdef __PROSPERO__
  const bool holding = patching || wants_120hz(game.tid);
  const bool idle = paths.empty() && plugins.elfs.empty() && !holding;
#else
  const bool holding = patching;
  const bool idle = paths.empty() && !holding;
#endif

  if (idle) {
    mount_drives_early(game, true);

    return;
  }

  bool loaded = false;
  abi_spoof spoof;

  if (load_before_main(game, plugins, spoof, loaded))
    return;

  if (holding) {
#ifdef __PROSPERO__
    uint8_t first = 0;
    const uintptr_t entry = main_entry(pid);
    const bool locked =
        entry && kernel_proc_copyout(pid, entry, &first, sizeof(first)) &&
        same_instance(get_process(pid), game);
#else
    const bool locked = false;
#endif

    hen_log(WARN,
            "[Patches] %s could not be held at its entry%s; its patches and "
            "120Hz were not applied",
            game.tid.c_str(), locked ? ", the console locks its code" : "");

    if (locked)
      notify("This firmware locks the code of %s, so %s", game.tid.c_str(),
             patching ? "its patches were not applied"
                      : "120Hz was not turned on");
    else if (patching)
      notify("Could not apply patches to %s", game.tid.c_str());
    else
      notify("Could not turn on 120Hz for %s", game.tid.c_str());
  }

  bool ready = false;

  while (!ready && process_age_ms(game) < early_load_give_up_ms) {
    const process_info now = refreshed(game);

    if (now.process_id <= 0)
      return;

    ready = early_ready(game, now);

    if (!ready)
      usleep(early_load_step_us);
  }

  if (!ready)
    return;

  mount_drives_early(game, false);

#ifdef __PROSPERO__
  if (game.tid.starts_with("PPSA")) {
    if (!paths.empty() || !plugins.elfs.empty())
      hen_log(INFO,
              "[Plugins] %s was not held at its entry; its plugins load once "
              "it runs",
              game.tid.c_str());

    return;
  }
#endif

  for (const std::string &original : paths) {
    const std::string path = spoof.path_for(original, game.tid, pid);

    if (!plugin_visible(game, path))
      continue;

    make_plugin_executable(path);

    PluginCall call{};
#ifdef __ORBIS__
    int attempts = 0;
#endif

    while (!call.done) {
      const int64_t left = early_load_give_up_ms - process_age_ms(game);
      const process_info now = refreshed(game);

      if (left < 500 || now.process_id <= 0)
        break;

#ifdef __ORBIS__
      if (!game_ready(now)) {
        usleep(early_load_retry_us);
        continue;
      }

      if (attempts >= early_load_attempts_max)
        break;

      attempts++;
#endif

      call = load_plugin(pid, path.c_str(),
                         (unsigned)std::min(left, early_load_attempt_ms));

#ifdef __ORBIS__
      if (!call.done && !settle_game(now))
        return;
#endif

      if (!call.done)
        usleep(early_load_retry_us);
    }

    log_plugin_call("early load", path, pid, call);
  }
}

static pthread_mutex_t early_jobs_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t early_jobs_ready = PTHREAD_COND_INITIALIZER;
static std::deque<process_info> early_jobs;

static void *early_load_worker(void *) {
  while (true) {
    pthread_mutex_lock(&early_jobs_lock);

    while (early_jobs.empty())
      pthread_cond_wait(&early_jobs_ready, &early_jobs_lock);

    const process_info game = early_jobs.front();

    early_jobs.pop_front();
    pthread_mutex_unlock(&early_jobs_lock);

    early_load(game);
  }

  return nullptr;
}

static void start_early_load(const process_info &game) {
  pthread_mutex_lock(&early_jobs_lock);
  early_jobs.push_back(game);
  pthread_mutex_unlock(&early_jobs_lock);
  pthread_cond_signal(&early_jobs_ready);
}

static void *early_load_watch(void *) {
  std::set<std::pair<pid_t, int64_t>> resolved;
  bool primed = false;

  while (true) {
    std::set<std::pair<pid_t, int64_t>> present;

    for (process_info &info : proc_list_light()) {
      const std::pair<pid_t, int64_t> key(info.process_id,
                                          info.born_microseconds);

      present.insert(key);

      if (resolved.count(key))
        continue;

      if (!primed) {
        resolved.insert(key);
        continue;
      }

      info.tid = proc_tid(info.process_id);

      if (info.tid.empty()) {
        if (process_age_ms(info) > early_load_title_wait_ms)
          resolved.insert(key);

        continue;
      }

      resolved.insert(key);

      if (info.process_id > 0 &&
          (info.tid.starts_with("CUSA") || info.tid.starts_with("PPSA")))
        start_early_load(info);
    }

    for (auto entry = resolved.begin(); entry != resolved.end();)
      entry = present.count(*entry) ? std::next(entry) : resolved.erase(entry);

    primed = true;
    usleep(early_load_scan_us);
  }

  return nullptr;
}

void start_early_load_watch() {
  if (spawn_thread(early_load_worker))
    spawn_thread(early_load_watch);
}
