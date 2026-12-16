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

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "globals.h"
#include "sdk_defs.h"

#define NOTIFY_ACTION "\x1f"

#ifdef __ORBIS__

static inline void prepare_notification(nexhen_notification *request,
                                        const char *message) {
  request->target_id = -1;
  request->use_icon_uri = 1;

  size_t i = 0;

  for (; message[i] && i < sizeof(request->message) - 1; ++i)
    request->message[i] = message[i];

  request->message[i] = 0;

  const char *uri = LOGO_URI;

  for (i = 0; uri[i] && i < sizeof(request->icon_uri) - 1; ++i)
    request->icon_uri[i] = uri[i];

  request->icon_uri[i] = 0;
}

#endif

int notify(const char *format, ...) __attribute__((format(printf, 1, 2)));

int64_t uptime_ms();

#ifdef __cplusplus

#include <initializer_list>
#include <string>
#include <vector>

#include <unistd.h>

void *resolve_sdk_export(int handle, const char *name, const char *required_by);

template <typename T>
bool resolve_sdk_function(int handle, const char *name, T &function,
                          const char *required_by = nullptr) {
  void *address = resolve_sdk_export(handle, name, required_by);
  if (!address)
    return false;
  function = reinterpret_cast<T>(address);
  return true;
}

template <typename Done>
inline bool wait_for(int timeout_ms, int step_ms, Done done,
                     int *waited = nullptr) {
  int elapsed = 0;

  while (!done()) {
    if (elapsed >= timeout_ms) {
      if (waited)
        *waited = elapsed;

      return false;
    }

    usleep((useconds_t)step_ms * 1000);
    elapsed += step_ms;
  }

  if (waited)
    *waited = elapsed;

  return true;
}

void block_updates();

bool path_exists(const char *path);
bool touch_file(const char *path);
int lock_file(const char *path);
size_t fsize(const char *path);
uint64_t fnv_hash(const void *data, size_t size);
bool list_dir(const std::string &path, std::vector<std::string> &names);
std::vector<std::string> storage_folders(const char *name);
std::vector<std::string> storage_files(const char *name, int depth);
std::string read_text_file(const std::string &path);
void grow_system_tmp();
std::string sfo_text(const std::string &sfo, const char *wanted);
std::string json_value(const std::string &json, const char *key);
bool write_asset(const char *path, const uint8_t *data, size_t size,
                 bool durable = true);

intptr_t find_symbol(std::initializer_list<const char *> libraries,
                     const char *symbol);
intptr_t find_symbol(pid_t pid, std::initializer_list<const char *> libraries,
                     const char *symbol);

std::string clean_utf8(const std::string &text,
                       size_t limit = std::string::npos);
std::string trim_text(const std::string &text);

// 版本号拆成数字段(处理前导零 03.11 vs 3.11、段数差异 3.5 vs 3.5.1)。
// 遇到非数字非 '.' 的字符即截断(金手指版本号常带 -ps4 之类后缀)。
inline std::vector<int> version_parts(const std::string &text) {
  std::vector<int> parts;
  int value = -1;

  for (char c : text) {
    if (c >= '0' && c <= '9') {
      value = (value < 0 ? 0 : value) * 10 + (c - '0');
      continue;
    }

    if (value >= 0)
      parts.push_back(value);

    value = -1;

    if (c != '.')
      return parts;
  }

  if (value >= 0)
    parts.push_back(value);

  return parts;
}

// 版本比较:返回 -1(a<b) / 0(相等) / 1(a>b)。
inline int version_cmp(const std::string &a, const std::string &b) {
  std::vector<int> pa = version_parts(a);
  std::vector<int> pb = version_parts(b);
  size_t n = pa.size() > pb.size() ? pa.size() : pb.size();

  pa.resize(n, 0);
  pb.resize(n, 0);

  for (size_t i = 0; i < n; ++i)
    if (pa[i] != pb[i])
      return pa[i] < pb[i] ? -1 : 1;

  return 0;
}

std::string base_name(const std::string &full_path);
std::string ini_line(const std::string &line);
std::string upper_text(std::string text);
std::string lower_text(std::string text);

bool send_all(int fd, const void *data, size_t size);
size_t read_all(int fd, void *buffer, size_t size);
bool write_all(int fd, const void *buffer, size_t size);
int connect_local(int port, int seconds = 0);
int listen_on(uint32_t host, int port, int backlog = 4,
              bool reuse_port = false);
bool port_open(int port);

#ifdef __ORBIS__
bool goldhen_loaded();
#endif

#ifdef __PROSPERO__

#define BUILD_IOVEC(str)                                                       \
  { .iov_base = (void *)(str), .iov_len = strlen(str) + 1 }

#endif

#endif

#define DECLARE_ASSET(name)                                                    \
  extern "C" {                                                                 \
  extern const unsigned char _binary_##name##_start[];                         \
  extern const unsigned char _binary_##name##_end[];                           \
  }                                                                            \
  inline uint8_t *const name##_start = (uint8_t *)_binary_##name##_start;      \
  inline const unsigned char *const name##_end = _binary_##name##_end;         \
  inline const size_t name##_size =                                            \
      _binary_##name##_end - _binary_##name##_start;
