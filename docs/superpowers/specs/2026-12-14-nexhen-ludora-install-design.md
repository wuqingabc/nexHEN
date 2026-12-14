# nexHEN 原生「安装鲁哆啦」设计(PS4,独立)

日期:2026-12-14
状态:待评审

## 背景与目标

取消 WebKitty 注入的 `ludora-downloader.elf`(真机长期未跑通),改为由 nexHEN daemon 原生实现
「下载并安装鲁哆啦」:

- 主菜单新增「安装鲁哆啦」手动入口。
- 首次启动 nexHEN 时自动检查:未装则自动下载安装;已装且有新版本则自动更新。
- 安装后自动启动鲁哆啦。

下载复用 nexHEN 自更新同款能力,安装复用 nexHEN 已有 pkg 安装机制。

## 范围

- 仅 **PS4**(鲁哆啦是 PS4 客户端,标题 ID `LUDO00001`)。
- 独立功能,不复用、不依赖被取消的 `ludora-downloader.elf`。

## 架构

新增 daemon 模块 `source/daemon/source/ludora.cpp`(+ `daemon.h` 声明),两个入口:

| 入口 | 触发 | 行为 |
|---|---|---|
| `ludora_check_on_boot()` | daemon 启动时,后台线程调用 | 自动检查 + 安装/更新 |
| `ludora_install_manual()` | 菜单「安装鲁哆啦」 | 强制重新下载安装 |

复用现有能力:

- `Downloader`(http.cpp)——下载 autorun ELF(与自更新同款)。
- `install_pkg()`(pkg_server.cpp)——安装 pkg(成熟机制)。
- autoload 机制(payloads.cpp)——自动启动鲁哆啦。

菜单/IPC 走既有 pattern:toolbox 加菜单项 → `row_detours.cpp` `ipc_send(ACTION, {ACTION_LUDORA_INSTALL})`
→ `ipc_server.cpp` `action()` 分发到 `ludora_install_manual()`。

## 数据流

### 启动检查(后台线程,不阻断 nexHEN 启动)

```
拉 manifest(version + pkg_url + autorun_url)
  ├─ 未装(user/appmeta/LUDO00001 不存在)→ 走「安装流程」
  ├─ 已装 且 manifest.version > marker 版本 → 走「安装流程」(更新)
  ├─ 已装 且 无 marker → 补写当前 version(不重装)
  └─ 已装 且 最新 → 跳过(仅确保 payloads.ini 存在)
```

### 安装流程

1. `install_pkg(pkg_url)` —— 让 pkg 安装器内部下载并安装(省事,不做 sha256)。
2. `Downloader::fetch(autorun_url, "/data/nexHEN/payloads/ludora_autorun.elf")`。
3. 写版本 marker `/data/nexHEN/.ludora_version` = manifest.version。
4. 写 `/data/nexHEN/payloads.ini` = `ludora_autorun.elf?autoload\n`。

### 手动菜单

直接走「安装流程」(强制重新下载安装,不判已装/版本)。

## manifest(服务端版本源)

- 稳定 COS JSON,独立前缀 `nexhen-update/`(与自更新同套路,发版覆盖):
  `https://ludora-media-1255417706.cos.ap-guangzhou.myqcloud.com/nexhen-update/ludora-ps4.json`
- 内容:
  ```json
  {"version": "3.xx", "pkg_url": "https://.../ludora.pkg", "autorun_url": "https://.../ludora_autorun.elf"}
  ```
- 发鲁哆啦新版本时手动覆盖该 JSON(用户已确认)。
- 解析:仓库内已有 `nlohmann/json`(shellui `title_ids.cpp` 在用);daemon 侧需确认 include 路径可达,
  若 daemon 不便引入,可退化为轻量字符串提取(version/pkg_url/autorun_url 三字段,格式固定)。

## 已装判定与版本 marker

- 已装 = `/user/appmeta/LUDO00001` 或 `/user/appmeta/external/LUDO00001` 存在(与原 downloader 同一判定)。
- 版本 marker = `/data/nexHEN/.ludora_version`(安装成功后写 manifest.version)。
- 已装但无 marker(历史 downloader 装过):补写当前 manifest.version、不重装;极少数「夹在中间错过一版」
  的情况靠菜单手动更新兜底。

## 自动启动鲁哆啦

- 写 `payloads.ini` = `ludora_autorun.elf?autoload`,复用 nexHEN 现有 autoload:每次解锁拉起
  `ludora_autorun.elf` → `LaunchApp LUDO00001`。首次启动自然包含在内。

## 错误处理

- manifest 拉取 / 网络失败:不阻断 nexHEN 启动,重试 N 次后通知 + 记日志。
- `install_pkg` 失败:走现有 pkg 队列,失败状态已可见。

## 测试

- vm210 本地编译通过。
- 真机:首次启动自动装、菜单手动装、自动启动、已装跳过、新版本更新。
