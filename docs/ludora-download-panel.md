# 鲁哆啦下载面板集成 nexHEN toolbox(PS4/PS5 双平台对齐)

> 本文给 ludora-ps4 团队与 nexHEN 维护者。目标是让「游戏内呼出下载面板」由 nexHEN toolbox 承载,
> 取代此前 PS5 端试用的 ProsperoMenu 宿主方案。PS4 / PS5 两端共用同一份 toolbox section,差异用
> `console` 属性隔离。

## 1. 背景与决策

PS5 端曾试用 ProsperoMenu 完整宿主承载跨游戏下载面板,遇到两个结构性障碍:

1. **PS4 兼容游戏(CUSA*)无法注入游戏进程** —— ProsperoMenu 的模型是「游戏上层画 overlay + 游戏保持
   聚焦」,菜单操作需要独占输入,独占输入 = ptrace 注入游戏进程;PS4 兼容游戏进程 attach 失败
   (`INPUT_UNCERTAIN`: "Target could not be held in a verified stopped state")。
2. 该模型与已定的 HEN 选型相悖 —— 鲁哆啦 2026-12 已官方切换到 **nexHEN**。

**决策:彻底抛弃 ProsperoMenu,游戏内呼出下载面板集成进 nexHEN toolbox。** 依据是 nexHEN 的模型
「长按 Share → ShellUI 切到设置 scene → 游戏失焦挂起」天然独占输入、零注入成本,且鲁哆啦已经
官方绑定 nexHEN。

**GoldHEN / 其它 HEN 用户降级**:游戏内呼出下载面板是增强功能;核心功能(下载/解压/安装/下载中心)
在鲁哆啦应用内,不依赖任何 HEN。GoldHEN 用户切出游戏到桌面/应用内管理下载即可,不伤筋骨。

## 2. nexHEN 双平台架构(实现前必读)

- 一份源码编两端:`__ORBIS__` = PS4、`__PROSPERO__` = PS5(见 `source/common/headers/…` 与各
  `#ifdef`)。
- toolbox 是 **XML 驱动**的:`source/shellui/toolbox/xml/toolbox.xml` 通过 `<include file="…"/>`
  引入各 section;每个 section 一个 xml;item 类型由 XML 标签名决定(`button` / `setting_list` /
  `slider` / `list` / `list_item` / `link` / `message`),字段见 `struct ToolboxItem`
  (`toolbox_internal.h:30`:parent/id/title/type/detail/icon/when)。
- **平台隔离**:item 带 `console="ps4"` 只在 PS4 构建出现、`console="ps5"` 只在 PS5 出现、不带则
  两端都有(见 `layout.cpp:load_rows` 的 `console` 过滤)。
- **显示条件**:`when="game"` 只在游戏运行时显示、`when="no_game"` 只在无游戏时显示。
- **实时刷新**:`refresh_now()` / `refresh_soon()` + `refresh_page_rows()`(pages.cpp);下载速度/进度
  等每秒变化的数值用这个机制刷新行文案。
- **中文**:所有用户可见文案走 `tr("English msgid")`,翻译表在 `source/common/source/i18n.cpp` 的
  `kTranslations`(en/zh 成对),匹配是**逐字节**的 msgid。
- **daemon 通信**:`ipc.h` 定义 nexHEN daemon 协议(端口 9028/9030,`LIST` 查状态、`ACTION` 发操作)。
  这**不是**鲁哆啦下载服务的通道,见 §4。

## 3. 下载面板 section 设计

在 toolbox 新增一个「下载」section,承载当前下载任务的速度档位、暂停/继续、浮层开关。产品语义
与 PS5 端已验证的六档/临时档/恢复策略保持一致(见 ludora-ps5 `client/include/ld_bg_policy.h`)。

```text
下载面板(nexHEN toolbox 新 section)
├─ 当前任务行        「↓ 42%  2.9 MB/s」  (实时刷新,无任务则隐藏/占位)
├─ 档位(单选)        智能(默认)/ 全速 / 均衡 8 / 游戏优先 3 / 联机优先 1
├─ 暂停 / 继续        (仅可暂停的传输;解压/安装不可强停)
├─ 临时档时长         自动 / 15 / 30 / 60 分钟
├─ 浮层开关           显示下载浮层(隐藏后继续下载,重开恢复位置)
└─ 立即恢复默认        结束本次临时限速
```

### 3.1 XML 骨架(两端共用)

`toolbox.xml` 增加 `<include file="download.xml"/>`(放在 `id_install_ludora` 附近,即工具箱根列表)。

`download.xml` 的 `id` 前缀统一 `id_ludora_dl_*`,避免与既有 id 冲突:

```xml
<toolbox>
  <setting_list id="id_ludora_download" title="Download" detail="Download speed and overlay" icon="download">
    <message id="id_ludora_dl_status" title="…" detail="…"/>          <!-- 实时进度/速度,§4 对接 -->
    <list id="id_ludora_dl_mode" title="Speed" detail="…">
      <list_item id="id_ludora_dl_mode_auto" title="Smart"/>
      <list_item id="id_ludora_dl_mode_full" title="Full"/>
      <list_item id="id_ludora_dl_mode_balanced" title="Balanced"/>
      <list_item id="id_ludora_dl_mode_game" title="Game first"/>
      <list_item id="id_ludora_dl_mode_online" title="Online first"/>
    </list>
    <button id="id_ludora_dl_toggle" title="Pause" detail="…" when="game"/>   <!-- 暂停/继续 二态,§4 -->
    <list id="id_ludora_dl_duration" title="Duration" detail="…">
      <list_item id="id_ludora_dl_duration_auto" title="Auto"/>
      <list_item id="id_ludora_dl_duration_15" title="15 min"/>
      <list_item id="id_ludora_dl_duration_30" title="30 min"/>
      <list_item id="id_ludora_dl_duration_60" title="60 min"/>
    </list>
    <button id="id_ludora_dl_hud" title="Overlay" detail="…"/>          <!-- 浮层开关,§4 -->
    <button id="id_ludora_dl_restore" title="Restore default" detail="…"/>
  </setting_list>
</toolbox>
```

> 实际 title/detail 用 `tr()` 包裹后进 `kTranslations`;上表英文是 msgid 占位。

### 3.2 平台差异(用 console 属性)

| 行 | PS4 | PS5 |
|---|---|---|
| 档位 list_item | 档位枚举值映射到 daemon StoreJob 的速率上限 | 映射到 `ld_bg_policy` 的 mode |
| 暂停/继续 | `console` 两端都有,但按钮文案/二态由 §4 的 handler 决定 | 同左 |
| 浮层开关 | PS4 若无跨游戏浮层能力,此行 `console="ps5"` 或标注「应用内预览」 | 有,接 `ld_bg_control` 的 hud 开关 |

## 4. 下载服务对接(两端差异的本质)

鲁哆啦下载服务在两端形态不同,这是集成的主要工作量:

### 4.1 PS5 —— 独立下载服务进程 + 共享内存

- 鲁哆啦下载服务是**独立进程**(`ludora_download_service.elf`),持有下载/解压/安装/上报的执行权。
- 控制通道是**共享内存** `ld_bg_control`(见 ludora-ps5 `client/include/ld_bg_control.h`):
  - `ld_bg_controls` 结构含 `heartbeat/target/expected/issued/request/reply/mode/action/command/result/cap/scene`
  - 读档位/场景用 `ld_bg_controls_open(0)` + 原子读
  - 发调速命令用 `ld_bg_send(c, cmd, target, now)`,命令 `BG_PAUSE/BG_RESUME/BG_RESTORE` + 六档
    `BG_AUTO/BG_FULL/BG_BALANCED/BG_GAME_FIRST/BG_ONLINE` + 定时档 `ld_bg_timed_command`
  - 实时进度/速度读 `/data/ludora/ps5/background-hud.json`(字段 `v/at/done/total/bps`,约 5 秒过期)
- **注意**:nexHEN 的 ShellUI 进程与鲁哆啦下载服务是不同进程,共享内存名要一致
  (`LD_BG_SHM "ctl"` 见 `ld_bg_control.h` 的 `LD_BG_CONTROLS` 宏)。ShellUI 沙箱无 `/data`,读
  hud json 需走 `/user/data/…` 映射或让 daemon 代读。

### 4.2 PS4 —— itemz-daemon 的 StoreJob

- PS4 端鲁哆啦下载的**执行权目前在前台 Util 线程**,尚未迁到常驻执行端(见
  ludora-ps4 `docs/research/2026-12-25-ps5-background-download-to-ps4.md`)。
- 下载面板要对接后台任务,**前提是先把 StoreJob 迁到 itemz-daemon**(那份文档的 §3 迁移清单)。
- 迁完后,nexHEN toolbox 的下载面板通过 **nexHEN daemon IPC**(`ipc.h`,端口 9028)与 itemz-daemon
  通信,或复用鲁哆啦已有的 daemon 通信经验(itemz-daemon 的 `net.cpp` / `ipc_client.hpp`)。
- **对齐顺序**:PS4 端先完成「StoreJob 迁到 daemon」,再做「nexHEN 下载面板对接 daemon」;两者解耦,
  前者是后者的前置。

## 5. 对齐实现清单

### nexHEN 侧(本文仓库)

- [x] `toolbox.xml` 加 `<include file="download.xml"/>`
- [x] 新建 `xml/download.xml`,按 §3.1 骨架 + §3.2 平台差异
- [x] i18n:`kTranslations` 补下载面板全部 msgid 的 zh 翻译
- [x] C++ handler:读 `ld_bg_control`(PS5)/ daemon IPC(PS4)、发调速命令、刷新 status 行
- [ ] 快捷入口:quick menu(`quick_menu.cpp` 的 `quickmenu_entries`)加「下载」直达(可选,暂未实现)

### ludora-ps4 侧

- [ ] **前置**:按 `2026-12-25-ps5-background-download-to-ps4.md` §3 把 StoreJob 迁到 itemz-daemon
- [ ] 提供 daemon 侧下载状态/控制的 IPC 接口(供 nexHEN 下载面板查询档位、发调速)
- [ ] PS4 端「应用编号/空桌面返回值」用于智能档场景识别,需真机重测(PS5 的返回值不适用)

### ludora-ps5 侧

- [ ] 确认 `ld_bg_control` 共享内存名与 ShellUI 进程可访问(§4.1 的 `/user/data` 映射问题)
- [x] ProsperoMenu 宿主残留已彻底移除(`prospero/` 目录、`probes/downloadmenu/`、borrow-map 登记、相关文档均已删除);正式路径切到 nexHEN toolbox

## 6. 验收

- PS5 + PS4 分别真机:长按 Share 呼出 nexHEN toolbox → 下载 section → 调档/暂停/继续实时生效,
  与鲁哆啦应用内下载中心数值一致(同一 revision 下字节/百分比/速率一致)。
- PS4 兼容游戏(CUSA39745)与 PS5 原生游戏都验证呼出与操作(PS5 端 nexHEN 模型天然支持,无需注入)。
- 中文界面:zh-CN 控制台下所有下载面板文案为中文,无英文残留。
- 档位/临时档/恢复语义与 ludora-ps5 `ld_bg_policy.h` 一致。

---

## 7. 实现状态(2026-12-25 更新)

### 已完成(nexHEN 侧)

- `xml/download.xml`:下载面板 section(六档/暂停继续/时长/恢复默认/浮层开关/状态行),**当前整个 section 加 `console="ps5"`**(PS4 端后台下载就绪前隐藏)。
- `source/shellui/toolbox/source/download.cpp`:对接层——读 `/ldps5bg248ctl` 共享内存、发调速/暂停/恢复命令、读 `background-hud.json` 实时进度、读写 `hud-position.json` 浮层开关。
- 接线:PS4 `settings_press_detour` + PS5 `on_press_detour` 都分发 `id_ludora_dl_*` 到 download.cpp。
- i18n:23 个 msgid 中文翻译入 `kTranslations`。
- 双平台构建通过(PS5 build 220 / PS4 build 138),独立审计通过(ABI 逐字节一致、内存安全、无 i18n 重复)。

### 待办(依赖发布/PS4 后端)

- **真机验证**:✅ 已正式发布 build 220 到生产(COS `nexHEN-PS5-075194fbf8dc.elf` + `payloads.json` 同步,公网回读 sha256 核验一致)。待真机重启走 autoload 后长按 Share 呼出 → 下载 section → 调档/暂停实测。
- 🔴 **为什么必须走发布、不能直接替换 elf**:`nexhen` 是 repo 槽,开机时 pldmgr 的 `ludora_bootstrap.c::slot_repo_installed()` 会把落盘 checksum 与官方 `payloads.json` 比对,**不一致就重新下载覆盖**(`[LUDORA] check nexhen: checksum changed … -> re-download`)。直接替换 elf + 改 meta.json 会在重启时被回滚 —— 已踩坑,勿再走捷径。
- **PS4 端开放**:等 ludora-ps4 完成「StoreJob 迁 itemz-daemon」并暴露 IPC 后,去掉 download.xml 根节点的 `console="ps5"`,补 PS4 端控制通道对接。

### 关键 ABI 契约(实现时固定,勿漂移)

- 控制通道 shm:`/ldps5bg248ctl`(跨 UI 版本稳定,帧通道才是版本隔离的)
- `ld_bg_controls` 结构:4×uint64(heartbeat/target/expected/issued) + 2×uint(request/reply) + 6×int(mode/action/command/result/cap/scene),共 64 字节
- 档位:auto/full/balanced/game/online = 0..4;暂停/继续/恢复 = 5/6/7;定时档首值 8
- **时钟域(双端已核验一致,勿混)**:控制通道 `heartbeat/issued` 用 `CLOCK_MONOTONIC` 毫秒(nexHEN `now_ms()` == 服务 `mono_ms()`);`background-hud.json` 的 `at` 用 `time(NULL)` epoch 秒(nexHEN `read_progress` 用 `time(nullptr)` 比对)。两者不可互换,曾因混用判 stale。
