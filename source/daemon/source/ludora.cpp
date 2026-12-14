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

#include "daemon.h"
#include "globals.h"
#include "log.h"
#include "payload.h"
#include "pkg.h"
#include "system.h"
#include "system_includes.h"

#include "json.h"

namespace {

constexpr const char *MANIFEST_URL =
    "https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/"
    "nexhen-update/ludora-ps4.json";
constexpr const char *CDN_PREFIX =
    "https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/";
#define LUDORA_AUTORUN_NAME "ludora_autorun.elf"
constexpr const char *AUTORUN_PATH = HEN_DIRECTORY "payloads/" LUDORA_AUTORUN_NAME;
constexpr const char *INSTALLED_DIR = "/user/appmeta/LUDO00001";
constexpr const char *INSTALLED_DIR_EXT = "/user/appmeta/external/LUDO00001";
// 已装版本的 param.sfo 读取候选目录(与「已装判定」同源,再多一个 system_data 兜底)
constexpr const char *META_DIRS[] = {
    "/user/appmeta/LUDO00001/",
    "/user/appmeta/external/LUDO00001/",
    "/system_data/priv/appmeta/LUDO00001/",
};

struct LudoraManifest {
  std::string version;
  std::string pkg_url;
  std::string autorun_url;
};

// 只允许我们自己的 COS 前缀,挡住被篡改 manifest 把 URL 指到任意主机
bool valid_ludora_url(const std::string &url) {
  return url.rfind(CDN_PREFIX, 0) == 0;
}

bool ludora_installed() {
  return path_exists(INSTALLED_DIR) || path_exists(INSTALLED_DIR_EXT);
}

bool fetch_manifest(LudoraManifest &manifest) {
  Downloader downloader;
  std::string text;

  if (!downloader.fetch_text(MANIFEST_URL, text, 8192))
    return false;

  nlohmann::json json = nlohmann::json::parse(text, nullptr, false);

  if (json.is_discarded() || !json.is_object())
    return false;

  auto read_string = [&](const char *key, std::string &out) {
    // -fno-exceptions 下 json.value() 类型不符会 abort,必须逐字段守卫
    if (!json.contains(key) || !json[key].is_string())
      return false;

    out = trim_text(json[key].get<std::string>());

    return !out.empty();
  };

  return read_string("version", manifest.version) &&
         read_string("pkg_url", manifest.pkg_url) &&
         read_string("autorun_url", manifest.autorun_url) &&
         valid_ludora_url(manifest.pkg_url) &&
         valid_ludora_url(manifest.autorun_url);
}

// 数值化版本比较(3.11 vs 03.11 等前导零 / 段数差异都能正确比)
std::vector<int> version_parts(const std::string &text) {
  std::vector<int> parts;
  int value = -1;

  for (char c : text) {
    if (c >= '0' && c <= '9') {
      if (value < 0)
        value = 0;

      value = value * 10 + (c - '0');
    } else if (c == '.') {
      if (value >= 0)
        parts.push_back(value);

      value = -1;
    }
  }

  if (value >= 0)
    parts.push_back(value);

  return parts;
}

int version_cmp(const std::string &a, const std::string &b) {
  std::vector<int> pa = version_parts(a);
  std::vector<int> pb = version_parts(b);
  size_t n = std::max(pa.size(), pb.size());

  pa.resize(n);
  pb.resize(n);

  return pa < pb ? -1 : (pa > pb ? 1 : 0);
}

std::string installed_ludora_version() {
  for (const char *dir : META_DIRS) {
    std::string sfo = read_text_file(std::string(dir) + "param.sfo");

    if (sfo.empty())
      continue;

    std::string version = sfo_text(sfo, "APP_VER");

    if (!version.empty())
      return trim_text(version);
  }

  return "";
}

bool ensure_autorun(const LudoraManifest &manifest) {
  mkdir(HEN_DIRECTORY "payloads", 0777);  // 忽略 EEXIST

  if (!path_exists(AUTORUN_PATH)) {
    Downloader downloader;

    if (!downloader.fetch(manifest.autorun_url.c_str(), AUTORUN_PATH)) {
      hen_log(WARN, "[Ludora] autorun download failed");
      return false;
    }
  }

  if (!set_payload_auto(LUDORA_AUTORUN_NAME, true)) {
    hen_log(WARN, "[Ludora] could not enable autorun for %s",
            LUDORA_AUTORUN_NAME);
    return false;
  }

  return true;
}

bool install_ludora(const LudoraManifest &manifest, std::string &message) {
  // pkg 交给 install_pkg 内部下载并安装(异步入队);不做 sha256(设计取舍)
  if (!install_pkg(manifest.pkg_url, nullptr, &message)) {
    hen_log(WARN, "[Ludora] install_pkg failed: %s", message.c_str());
    return false;
  }

  if (!ensure_autorun(manifest)) {
    message = "Ludora queued, but the launcher download failed";
    return false;
  }

  notify("Installing Ludora %s...", manifest.version.c_str());
  message = "Ludora install started";
  return true;
}

bool check_and_install(const LudoraManifest &manifest, std::string &message) {
  std::string current = installed_ludora_version();
  bool installed = ludora_installed();

  // 已装且版本已知且已是最新:只确保 autorun 就位,不重装
  if (installed && !current.empty() &&
      version_cmp(manifest.version, current) <= 0) {
    if (!ensure_autorun(manifest)) {
      message = "Ludora is up to date, but the launcher is missing";
      return false;
    }

    message = "Ludora is up to date";
    return true;
  }

  // 未装 / 版本未知(读不到 param.sfo)/ 有新版本 → 安装
  return install_ludora(manifest, message);
}

std::atomic_bool ludora_busy{false};

void ludora_run(bool force) {
  if (ludora_busy.exchange(true))
    return;

  LudoraManifest manifest;
  bool fetched = false;

  for (int attempt = 0; attempt < 3 && !fetched; ++attempt) {
    fetched = fetch_manifest(manifest);

    if (!fetched) {
      hen_log(WARN, "[Ludora] manifest fetch attempt %d failed", attempt + 1);

      if (attempt < 2)
        sleep(20);
    }
  }

  std::string message;
  bool ok = false;

  if (!fetched) {
    message = "Could not fetch the Ludora manifest";
  } else if (force) {
    ok = install_ludora(manifest, message);
  } else {
    ok = check_and_install(manifest, message);
  }

  if (ok) {
    hen_log(INFO, "[Ludora] %s", message.c_str());
  } else {
    hen_log(WARN, "[Ludora] %s", message.c_str());

    if (force)
      notify("%s", message.c_str());
    else
      notify("Could not install Ludora; check the network connection");
  }

  ludora_busy = false;
}

void *ludora_check_thread(void *) {
  ludora_run(false);

  return nullptr;
}

void *ludora_manual_thread(void *) {
  ludora_run(true);

  return nullptr;
}

}  // namespace

bool ludora_install_manual(std::string &message) {
  if (ludora_busy) {
    message = "Ludora install already running";
    return false;
  }

  spawn_thread(ludora_manual_thread);
  message = "Ludora install started";

  return true;
}

void ludora_check_on_boot() { spawn_thread(ludora_check_thread); }
