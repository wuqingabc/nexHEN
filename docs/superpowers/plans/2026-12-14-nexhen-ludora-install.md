# nexHEN 原生「安装鲁哆啦」实现计划(PS4,独立)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 nexHEN daemon 内原生实现「下载并安装鲁哆啦」:主菜单手动入口 + 首次启动自动检查/安装/更新 + 安装后自动启动鲁哆啦。

**Architecture:** 新增 daemon 模块 `source/daemon/source/ludora.cpp`,两入口(后台启动检查 + 菜单手动)。复用现有 `Downloader`(下载)、`install_pkg`(装 pkg)、`set_payload_auto`(写 payloads.ini 自启动)。菜单走既有 IPC `ACTION_*` pattern。

**Tech Stack:** C++(PS4 orbis SDK)、nlohmann/json(`#include "json.h"`,daemon 的 DEPS_INC 已含 `assets/deps/json`)。

**Spec:** `docs/superpowers/specs/2026-12-14-nexhen-ludora-install-design.md`

## Global Constraints

- 仅 PS4(`__ORBIS__`);鲁哆啦标题 ID `LUDO00001`。
- 已装判定:`/user/appmeta/LUDO00001` 或 `/user/appmeta/external/LUDO00001`。
- 版本 marker:`/data/nexHEN/.ludora_version`(即 `HEN_DIRECTORY ".ludora_version"`)。
- autorun ELF 落 `/data/nexHEN/payloads/ludora_autorun.elf`(`HEN_DIRECTORY "payloads/ludora_autorun.elf"`)。
- manifest URL:`https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/nexhen-update/ludora-ps4.json`。
- 版本号 VERSION_NAME 与上游一致(v1.10),本功能**不改** version.cpp。
- 改代码 + 出包必须 vm210 真实编译通过(有 `-Werror`),不能只靠静态看。
- 🔴 **仅 PS4**:菜单项、`ipc_server.cpp` 的 case、`main.cpp` 的启动钩子三处调用点都要包 `#ifdef __ORBIS__`(toolbox_internal.h / ipc_server.cpp / main.cpp 都已有这种条件块可参考);`ludora.cpp` 与 `daemon.h` 声明保持无条件编译(PS5 上定义了但不被调用,无害,且避免整文件 #ifdef 引 PCH 坑)。

---

### Task 1: IPC 枚举 + 菜单项 + 动作映射(让菜单项能发出 `ACTION_LUDORA_INSTALL`)

**Files:**
- Modify: `source/common/headers/ipc.h:53-65`
- Modify: `source/shellui/toolbox/headers/toolbox_internal.h:324-326`
- Modify: `source/shellui/toolbox/source/items.cpp:85-95`(`toolbox_command`)
- Modify: `source/shellui/toolbox/source/row_detours.cpp:413-415`
- Modify: `source/daemon/source/ipc_server.cpp:542-543`(`action()` 内)

**Interfaces:**
- Consumes: 无(纯机械接线)。
- Produces: IPC 动作 `ACTION_LUDORA_INSTALL`;daemon 侧 `case ACTION_LUDORA_INSTALL` 调用 `ludora_install_manual(message)`(Task 2 实现,本 Task 先用一个返回「未实现」的桩,保证能编译)。

- [ ] **Step 1: ipc.h 加枚举值**

`source/common/headers/ipc.h` 的 `enum action_kind` 末尾(`ACTION_PKG_QUEUE_REMOVE` 之后、`};` 之前)加:

```cpp
  ACTION_PKG_QUEUE_REMOVE,
  ACTION_LUDORA_INSTALL
```

- [ ] **Step 2: toolbox_internal.h 加菜单项**

在 `id_button_update_toolbox` 那行之后加一行「安装鲁哆啦」按钮(英文 label 走 tr() 翻译),包 `#ifdef __ORBIS__` 只 PS4 显示:

```cpp
    {"", "id_button_update_toolbox", "Update " NAME_SYM, "button",
     "Checks for and installs updates", "update"},
#ifdef __ORBIS__
    {"", "id_install_ludora", "Install Ludora", "button",
     "Download and install Ludora", nullptr},
#endif
```

- [ ] **Step 3: items.cpp `toolbox_command` 加映射**

在 `if (id == "id_button_update_toolbox") return ...` 之后加:

```cpp
  if (id == "id_install_ludora")
    return ACTION | ACTION_LUDORA_INSTALL << kToolboxShift;
```

- [ ] **Step 4: row_detours.cpp 加点击分发**

在 `else if (id == "id_button_update_toolbox") { ipc_send(ACTION, {(int32_t)ACTION_UPDATE}); }` 之后加:

```cpp
  } else if (id == "id_install_ludora") {
    ipc_send(ACTION, {(int32_t)ACTION_LUDORA_INSTALL});
```

- [ ] **Step 5: ipc_server.cpp `action()` 加 case(临时桩)**

`source/daemon/source/ipc_server.cpp` 的 `switch (kind)` 内、`case ACTION_UPDATE` 之后加(`action()` 已有 `std::string message` 局部变量,直接复用):

```cpp
  case ACTION_LUDORA_INSTALL:
    message = "Ludora install not implemented yet";
    return done(false, message);
```

- [ ] **Step 6: vm210 编译验证**

Run(在 vm210,后台 detached):`cd /root/nexHEN && ./source/build_project.sh ps4 --no-color < /dev/null`
Expected:PS4 编译通过(枚举/菜单/映射/桩都只是接线,不触犯 `-Werror`)。

- [ ] **Step 7: Commit**

```bash
git add source/common/headers/ipc.h source/shellui/toolbox/headers/toolbox_internal.h source/shellui/toolbox/source/items.cpp source/shellui/toolbox/source/row_detours.cpp source/daemon/source/ipc_server.cpp
git commit -m "feat(ludora): 菜单项+IPC ACTION_LUDORA_INSTALL 接线(桩)"
```

---

### Task 2: daemon ludora 模块(核心:manifest/已装判定/下载安装/自启动)

**Files:**
- Create: `source/daemon/source/ludora.cpp`
- Modify: `source/daemon/headers/daemon.h`(加两处声明)

**Interfaces:**
- Consumes:`install_pkg(const std::string&, bool*, std::string*)`(pkg.h)、`set_payload_auto(const std::string&, bool)`(payload.h)、`Downloader`(daemon.h:148)、`spawn_thread`(daemon.h:45)、`path_exists`/`read_text_file`/`write_asset`(system.h)、`notify`(system.h:54)。
- Produces:
  - `bool ludora_install_manual(std::string &message)` —— 菜单手动触发,强制重装。
  - `void ludora_check_on_boot()` —— 启动后台检查线程。

- [ ] **Step 1: daemon.h 加声明**

`source/daemon/headers/daemon.h` 的 `start_update_check` 声明附近(`void start_update_check();` 之后)加:

```cpp
// 鲁哆啦(PS4)安装:手动(菜单)与启动后台检查
bool ludora_install_manual(std::string &message);
void ludora_check_on_boot();
```

- [ ] **Step 2: 写 ludora.cpp**

`source/daemon/source/ludora.cpp` 全文(自包含,头部版权注释与其它 daemon 源文件一致):

```cpp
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
  // 1) pkg 交给 install_pkg 内部下载并安装(用户选「省事」,不做 sha256)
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
```

- [ ] **Step 3: 把 ipc_server.cpp 的桩换成真调用**

`source/daemon/source/ipc_server.cpp` 的 `case ACTION_LUDORA_INSTALL` 改成:

```cpp
  case ACTION_LUDORA_INSTALL:
    return done(ludora_install_manual(message), message);
```

- [ ] **Step 4: vm210 编译验证**

Run:`cd /root/nexHEN && ./source/build_project.sh ps4 --no-color < /dev/null`
Expected:PS4 编译通过。若 `#include "json.h"` 报找不到头,确认 daemon Makefile 的 `DEPS_INC` 已含 `assets/deps/json`(它已含,见 deps.mk:55);若报 `install_pkg` 未声明,补 `#include "pkg.h"`(已在 Step 2 含)。

- [ ] **Step 5: Commit**

```bash
git add source/daemon/source/ludora.cpp source/daemon/headers/daemon.h source/daemon/source/ipc_server.cpp
git commit -m "feat(ludora): daemon 原生下载/安装鲁哆啦 + 启动检查"
```

---

### Task 3: i18n 翻译 + 启动钩子

**Files:**
- Modify: `source/shellui/i18n/source/i18n.cpp`(加两条翻译)
- Modify: `source/daemon/source/main.cpp:809-811`(加 `ludora_check_on_boot()`)

**Interfaces:**
- Consumes:`ludora_check_on_boot()`(Task 2)。
- Produces: 启动时自动跑鲁哆啦检查;菜单文案中文。

- [ ] **Step 1: i18n.cpp 加翻译**

在 `source/shellui/i18n/source/i18n.cpp` 的 Debug 段(如 `{"Debug Settings", ...}` 附近)加:

```cpp
    {"Install Ludora", "安装鲁哆啦"},
    {"Download and install Ludora", "下载并安装鲁哆啦"},
```

- [ ] **Step 2: main.cpp 加启动钩子**

`source/daemon/source/main.cpp` 的 `autoload_payloads(); apply_elfldr_setting(); start_update_check();` 那一段,在 `start_update_check();` 之后加,包 `#ifdef __ORBIS__`:

```cpp
  start_update_check();

#ifdef __ORBIS__
  ludora_check_on_boot();
#endif
```

- [ ] **Step 3: 跑缺口检查 + 编译验证**

Run(本地):`python3 tools/check-i18n-gaps.py`
Expected:仍是「无缺口」(两条新菜单文案已入表)。

Run(在 vm210):`cd /root/nexHEN && ./source/build_project.sh all --no-color < /dev/null`
Expected:PS4 + PS5 都编译通过(PS5 也会编到 `ludora.cpp`,但 `ludora_check_on_boot` 只在 PS4 分支的启动路径被调——见 Step 2 放在 `#ifdef __ORBIS__` 后的启动段;若不在,包一层 `#ifdef __ORBIS__`)。

- [ ] **Step 4: Commit**

```bash
git add source/shellui/i18n/source/i18n.cpp source/daemon/source/main.cpp
git commit -m "feat(ludora): i18n 文案 + 启动自动检查钩子"
```

---

### Task 4: 部署 manifest + 真实验收

**Files:**
- Create(服务端 COS 对象):`nexhen-update/ludora-ps4.json`

**Interfaces:**
- Consumes:`MANIFEST_URL`(Task 2 的常量)。
- Produces: 线上可拉的版本 manifest。

- [ ] **Step 1: 上传 manifest 到 COS**

用 `ludora-server/scripts/cos_upload.py` 上传一个 JSON 文件到稳定 key(内容里的 pkg_url/autorun_url 用当前生产鲁哆啦的实际 COS 地址;version 用当前品牌版):

```json
{"version":"3.xx","pkg_url":"https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/ps4/ludora-<sha12>.pkg","autorun_url":"https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/ps4/ludora_autorun-<sha12>.elf"}
```

上传:`python3 ludora-server/scripts/cos_upload.py /tmp/ludora-ps4.json nexhen-update/ludora-ps4.json`

- [ ] **Step 2: 公网回读 manifest 校验**

Run:`curl -sS https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/nexhen-update/ludora-ps4.json`
Expected:返回上面的 JSON,`curl` 200。

- [ ] **Step 3: 真机验收(只能用户在 PS4 上做)**

在 PS4(192.168.3.93)验证:
1. 首次启动 nexHEN → 自动下载并装鲁哆啦(观察 /data/nexHEN/.ludora_version 与 /data/nexHEN/payloads/ludora_autorun.elf 落盘)。
2. 主菜单出现「安装鲁哆啦」,点击手动触发。
3. 下次解锁自动拉起鲁哆啦(LUDO00001)。
4. 已装且版本一致 → 跳过不重装;manifest 版本上调 → 自动更新。
