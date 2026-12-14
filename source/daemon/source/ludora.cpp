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
constexpr const char *MARKER_PATH = HEN_DIRECTORY ".ludora_version";
constexpr const char *INSTALLED_DIR = "/user/appmeta/LUDO00001";
constexpr const char *INSTALLED_DIR_EXT = "/user/appmeta/external/LUDO00001";
constexpr const char *AUTORUN_PATH =
    HEN_DIRECTORY "payloads/ludora_autorun.elf";

struct LudoraManifest {
  std::string version;
  std::string pkg_url;
  std::string autorun_url;
};

bool ludora_installed() {
  return path_exists(INSTALLED_DIR) || path_exists(INSTALLED_DIR_EXT);
}

bool fetch_manifest(LudoraManifest &manifest) {
  Downloader downloader;
  std::string text;

  if (!downloader.fetch_text(MANIFEST_URL, text))
    return false;

  nlohmann::json json = nlohmann::json::parse(text, nullptr, false);

  if (json.is_discarded() || !json.is_object())
    return false;

  manifest.version = json.value("version", "");
  manifest.pkg_url = json.value("pkg_url", "");
  manifest.autorun_url = json.value("autorun_url", "");

  return !manifest.version.empty() && !manifest.pkg_url.empty() &&
         !manifest.autorun_url.empty();
}

std::string installed_version() {
  if (!path_exists(MARKER_PATH))
    return "";

  std::string version = read_text_file(MARKER_PATH);

  while (!version.empty() && (version.back() == '\n' || version.back() == '\r'))
    version.pop_back();

  return version;
}

void write_marker(const std::string &version) {
  write_asset(MARKER_PATH, (const uint8_t *)version.data(), version.size());
}

bool install_ludora(const LudoraManifest &manifest, std::string &message) {
  // 1) pkg 交给 install_pkg 内部下载并安装(不做 sha256)
  if (!install_pkg(manifest.pkg_url, nullptr, &message)) {
    hen_log(WARN, "[Ludora] install_pkg failed: %s", message.c_str());
    return false;
  }

  // 2) 下载 autorun ELF
  Downloader downloader;

  if (!downloader.fetch(manifest.autorun_url.c_str(), AUTORUN_PATH)) {
    hen_log(WARN, "[Ludora] autorun download failed");
    message = "Could not download the Ludora launcher";
    return false;
  }

  // 3) 写版本 marker
  write_marker(manifest.version);

  // 4) 写 payloads.ini:ludora_autorun.elf 自启动
  set_payload_auto("ludora_autorun.elf", true);

  notify("Installing Ludora %s...", manifest.version.c_str());
  message = "Ludora install started";
  return true;
}

bool check_and_install(std::string &message) {
  LudoraManifest manifest;

  if (!fetch_manifest(manifest)) {
    message = "Could not fetch the Ludora manifest";
    return false;
  }

  std::string current = installed_version();
  bool installed = ludora_installed();

  if (installed && current.empty()) {
    // 已装但无 marker(历史 downloader 装过):补写当前版本,不重装
    write_marker(manifest.version);
    message = "Ludora already installed";
    return true;
  }

  if (installed && current == manifest.version) {
    message = "Ludora is up to date";
    return true;
  }

  // 未装 或 有新版本 → 安装
  return install_ludora(manifest, message);
}

void *ludora_check_thread(void *) {
  std::string message;

  for (int attempt = 0; attempt < 3; ++attempt) {
    if (check_and_install(message)) {
      hen_log(INFO, "[Ludora] %s", message.c_str());
      return nullptr;
    }

    hen_log(WARN, "[Ludora] attempt %d failed: %s", attempt + 1,
            message.c_str());
    sleep(20);
  }

  return nullptr;
}

}  // namespace

bool ludora_install_manual(std::string &message) {
  LudoraManifest manifest;

  if (!fetch_manifest(manifest)) {
    message = "Could not fetch the Ludora manifest";
    return false;
  }

  return install_ludora(manifest, message);
}

void ludora_check_on_boot() { spawn_thread(ludora_check_thread); }
