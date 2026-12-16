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

// 方案B:版本与 COS 直链都问服务端(www.ludora.cc),不再读手维护的静态清单。
// v2 网关 fail-closed,强制要 X-Ludora-Platform 头。
constexpr const char *LATEST_URL = "https://www.ludora.cc/api/v2/app/pkg/latest";
constexpr const char *CDN_PREFIX =
    "https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/";

struct LudoraManifest {
  std::string version;  // brand_version,如 "3.56"(与已装 APP_VER 同线)
  std::string cos_url;  // COS 直链(服务端给,内容寻址 ludora-jb-<sha12>.pkg)
};

// 只允许我们自己的 COS 前缀,挡住被篡改 manifest 把 URL 指到任意主机
bool valid_ludora_url(const std::string &url) {
  return url.rfind(CDN_PREFIX, 0) == 0;
}

bool fetch_manifest(LudoraManifest &manifest) {
  Downloader downloader;
  std::string text;
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"X-Ludora-Platform", "ps4"},
  };

  if (!downloader.fetch_text(LATEST_URL, text, 8192, &headers))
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

  return read_string("brand_version", manifest.version) &&
         read_string("cos_url", manifest.cos_url) &&
         valid_ludora_url(manifest.cos_url);
}

// 已装版本的 param.sfo 读取候选目录(内置/扩展 × 用户/系统 appmeta + app 安装目录)
constexpr const char *META_DIRS[] = {
    "/user/appmeta/" LUDORA_TITLE_ID "/",
    "/user/appmeta/external/" LUDORA_TITLE_ID "/",
    "/system_data/priv/appmeta/" LUDORA_TITLE_ID "/",
    "/system_data/priv/appmeta/external/" LUDORA_TITLE_ID "/",
    "/user/app/" LUDORA_TITLE_ID "/sce_sys/",
};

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
  // homebrew pkg 安装不一定被 AppInstUtil 识别(会返回 flag=0),file_exists 更可靠,
  // 先查它;AppInstUtil 只作辅助判据。避免「已装被判未装 → 重装失败 → 弹无法安装」。
  if (ludora_app_installed())
    return true;

  int exists = appinst_app_exists(LUDORA_TITLE_ID);

  return exists > 0;
}

// 直接 LaunchApp 拉起鲁哆啦(绕过 autorun ELF,避免它弹「无法确认安装」通知)
static bool launch_ludora() {
  lnc_app_param param{};
  int user = 0;

  if (sceUserServiceGetForegroundUser(&user)) {
    // 用户服务可能尚未初始化(开机瞬间),先初始化再取前台用户(与 pkg_install.cpp/rest.cpp 同范式)
    user_service_params init{0x100};
    sceUserServiceInitialize(&init);
    if (sceUserServiceGetForegroundUser(&user)) {
      hen_log(WARN, "[Ludora] No foreground user");
      return false;
    }
  }

  param.size = sizeof(param);
  param.user_id = user;

  const char *argv[] = {nullptr};
  int result = sceLncUtilLaunchApp(LUDORA_TITLE_ID, argv, &param);
  hen_log(INFO, "[Ludora] Launched Ludora: 0x%x", (unsigned)result);

  return result == 0;
}

bool install_ludora(const LudoraManifest &manifest, std::string &message) {
  // 1) install_pkg(cos_url) —— 由 nexHEN 的 pkg 安装器下载+安装(不做 sha256)
  if (!install_pkg(manifest.cos_url, nullptr, &message)) {
    hen_log(WARN, "[Ludora] install_pkg failed: %s", message.c_str());
    return false;
  }

  notify("正在安装鲁哆啦 %s...", manifest.version.c_str());

  // 2) 轮询安装完成(最多约 2 分钟)→ 直接 LaunchApp 拉起鲁哆啦
  for (int i = 0; i < 24; ++i) {
    if (ludora_installed_authoritative()) {
      launch_ludora();
      break;
    }

    sleep(5);
  }

  message = "鲁哆啦安装已开始";
  return true;
}

std::atomic_bool ludora_busy{false};

void ludora_run(bool force) {
  if (ludora_busy.exchange(true))
    return;

  // 开机自动检查:已装 → 直接拉起,不碰网络(避免网络不通时误报「无法安装」)。
  // 手动「安装/检查更新」(force)总是走下载安装。
  if (!force && ludora_installed_authoritative()) {
    // 已装 → 单次拉起。sceUserServiceInitialize 回退已修「No foreground user」,
    // 不要循环重试:否则用户退出鲁哆啦后会被再次 sceLncUtilLaunchApp 拉回来。
    launch_ludora();
    hen_log(INFO, "[Ludora] 鲁哆啦已安装");
    ludora_busy = false;
    return;
  }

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
  } else if (force && ludora_installed_authoritative()) {
    // 手动「检查更新」:已装 → 先比版本,没有新版本就不让 BGFT 介入,只提示已是最新。
    std::string current = installed_ludora_version();

    if (!current.empty() && version_cmp(manifest.version, current) <= 0) {
      message = "鲁哆啦已是最新";
      ok = true;
      notify("%s", message.c_str());
    } else {
      ok = install_ludora(manifest, message);
    }
  } else {
    ok = install_ludora(manifest, message);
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
