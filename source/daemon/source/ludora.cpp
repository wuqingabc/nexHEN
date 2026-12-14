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
#include "ludora.h"

namespace {

constexpr const char *MANIFEST_URL =
    "https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/"
    "nexhen-update/ludora-ps4.json";
constexpr const char *CDN_PREFIX =
    "https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/";
#define LUDORA_AUTORUN_NAME "ludora_autorun.elf"
constexpr const char *AUTORUN_PATH = HEN_DIRECTORY "payloads/" LUDORA_AUTORUN_NAME;
// 已装版本的 param.sfo 读取候选目录(内置/扩展 × 用户/系统 appmeta + app 安装目录)
constexpr const char *META_DIRS[] = {
    "/user/appmeta/" LUDORA_TITLE_ID "/",
    "/user/appmeta/external/" LUDORA_TITLE_ID "/",
    "/system_data/priv/appmeta/" LUDORA_TITLE_ID "/",
    "/system_data/priv/appmeta/external/" LUDORA_TITLE_ID "/",
    "/user/app/" LUDORA_TITLE_ID "/sce_sys/",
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

// 权威「已安装」判据:sceAppInstUtilAppExists(PS4 AppInstUtil 系统 API)。
// 签名:int sceAppInstUtilAppExists(const char *title_id, int *flag);0=成功,*flag=1 已装/0 未装。
// 返回 1 已装 / 0 未装 / -1 不可用(需回退 file_exists)。
static int appinst_app_exists(const char *title_id) {
  static int (*fn)(const char *, int *) = nullptr;
  static bool tried = false;

  if (!tried) {
    tried = true;
    sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, 0,
                             0, 0, 0);
    intptr_t addr =
        find_symbol({"libSceAppInstUtil.sprx"}, "sceAppInstUtilAppExists");
    fn = reinterpret_cast<int (*)(const char *, int *)>(addr);
  }

  if (!fn)
    return -1;

  int flag = 0;

  return fn(title_id, &flag) == 0 ? flag : -1;
}

bool ludora_installed_authoritative() {
  int exists = appinst_app_exists(LUDORA_TITLE_ID);

  if (exists >= 0)
    return exists > 0;  // 权威判据

  return ludora_app_installed();  // 系统 API 不可用 → file_exists 回退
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

  // 写 payloads.ini(ludora_autorun.elf?autoload),先不拉起,等安装完成后拉起
  if (!set_payload_auto(LUDORA_AUTORUN_NAME, true)) {
    hen_log(WARN, "[Ludora] could not enable autorun for %s",
            LUDORA_AUTORUN_NAME);
    return false;
  }

  return true;
}

bool install_ludora(const LudoraManifest &manifest, std::string &message) {
  // 1) install_pkg(pkg_url) —— 由 nexHEN 的 pkg 安装器装(实测可用),不做 sha256
  if (!install_pkg(manifest.pkg_url, nullptr, &message)) {
    hen_log(WARN, "[Ludora] install_pkg failed: %s", message.c_str());
    return false;
  }

  // 2) 下载 autorun ELF + 写 payloads.ini
  if (!ensure_autorun(manifest)) {
    message = "无法设置鲁哆啦启动器";
    return false;
  }

  notify("正在安装鲁哆啦 %s...", manifest.version.c_str());

  // 3) 轮询安装完成(最多约 2 分钟)→ 立即拉起 autorun(LaunchApp 鲁哆啦)
  for (int i = 0; i < 24; ++i) {
    if (ludora_installed_authoritative()) {
      std::string unused;
      set_payload_running(LUDORA_AUTORUN_NAME, 1, unused);
      break;
    }

    sleep(5);
  }

  message = "鲁哆啦安装已开始";
  return true;
}

bool check_and_install(const LudoraManifest &manifest, std::string &message) {
  std::string current = installed_ludora_version();
  bool installed = ludora_installed_authoritative();

  // 已装且版本已知且已是最新:只确保 autorun 就位,不重装
  if (installed && !current.empty() &&
      version_cmp(manifest.version, current) <= 0) {
    if (!ensure_autorun(manifest)) {
      message = "鲁哆啦已是最新,但启动器缺失";
      return false;
    }

    message = "鲁哆啦已是最新";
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
    message = "无法获取鲁哆啦版本信息";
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
      notify("无法安装鲁哆啦,请检查网络连接");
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
    message = "鲁哆啦安装已在进行";
    return false;
  }

  spawn_thread(ludora_manual_thread);
  message = "鲁哆啦安装已开始";

  return true;
}

void ludora_check_on_boot() { spawn_thread(ludora_check_thread); }
