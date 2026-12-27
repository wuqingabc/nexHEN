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

## 3. 下载页与游戏浮层

PS4 和 PS5 共用 [download.xml](../source/shellui/toolbox/xml/download.xml)。中文名称为「鲁哆啦任务下载」。PS4 与 PS5 默认长按 Share 进入「游戏工具」。游戏项目、补丁、下载金手指和金手指来源之后是「鲁哆啦任务下载」。将长按改为打开工具箱时，首页也有入口。两条链接使用不同的行 ID，共用同一份下载页。

PS4 后台下载版也可从「设置 → 下载 → 下载速度与浮层」进入。用 L1 / R1 切换「下载速度」「默认与恢复」「游戏浮层」，按左右键调整时长或位置，确认保存。游戏内长按 Share 由 nexHEN 处理。两个入口共用 Itemzflow 保存的开关和坐标。

| 操作 | 行为 |
| --- | --- |
| 下载速度 | 先选自动、15、30 或 60 分钟，再选择智能、全速、均衡、游戏优先或联机优先。实际限速和已应用时长来自服务 |
| 恢复默认 | 结束临时档，恢复鲁哆啦中保存的默认档 |
| 暂停或继续 | 按钮绑定当前任务的临时标识。任务变化后重新选取。待确认、解压与安装阶段不显示控制按钮 |
| 显示下载浮层 | 独立于性能浮层。隐藏不暂停任务。无活动任务时隐藏进度 |
| 浮层位置 | 六个预设位置，支持横纵坐标每次 1% 微调。重置回左下角 |
| 预览下载浮层 | 关闭设置并回到可见游戏场景后开始计时，共 8 秒。实际任务进度优先 |

## 4. 下载服务对接

### 4.1 PS5 —— 独立下载服务进程 + 共享内存

- 鲁哆啦下载服务是**独立进程**(`ludora_download_service.elf`),持有下载/解压/安装/上报的执行权。
- 控制通道是**共享内存** `ld_bg_control`(见 ludora-ps5 `client/include/ld_bg_control.h`):
  - `ld_bg_controls` 结构含 `heartbeat/target/expected/issued/request/reply/mode/action/command/result/cap/scene`
  - 读档位/场景用 `ld_bg_controls_open(0)` + 原子读
  - 发调速命令用 `ld_bg_send(c, cmd, target, now)`,命令 `BG_PAUSE/BG_RESUME/BG_RESTORE` + 五档
    `BG_AUTO/BG_FULL/BG_BALANCED/BG_GAME_FIRST/BG_ONLINE` + 定时档 `ld_bg_timed_command`
  - 新服务通过扩展控制块发布实时进度、阶段和浮层设置。旧服务兼容 `background-hud.json` 与 `hud-position.json`。
- **注意**:nexHEN 的 ShellUI 进程与鲁哆啦下载服务是不同进程,共享内存名要一致
  (`LD_BG_SHM "ctl"` 见 `ld_bg_control.h` 的 `LD_BG_CONTROLS` 宏)。ShellUI 沙箱无 `/data`,读
  hud json 需走 `/user/data/…` 映射或让 daemon 代读。

### 4.2 PS4 的 Itemzflow daemon

需要配套使用 ludora-ps4 主分支的 0143 补丁，构建时启用 `NF_PS4_BACKGROUND_DOWNLOAD`。下载、校验、解压、BGFT 安装和订单处理均由 Itemzflow 原有队列执行。面板只查询状态并发送有限的控制命令。

- daemon 取得服务锁后创建 `/data/ludora/download-service/ps4-panel-v1.ctl`，权限为 0600。重启时 daemon 原子替换文件，旧映射不再生效。浮层坐标与开关独立保存在同目录的 `hud` 文件。
- PS4 浮层、Share 菜单和回执轮询共用文件打开逻辑。打开返回 `EINVAL` 或 `ENOENT` 时，在原路径保留访问模式、禁止跟随符号链接和非阻塞标志，改用 `fcntl` 设置 `FD_CLOEXEC`。重试仍返回 `ENOENT` 时才尝试同一文件的 `/user/data/ludora/download-service/ps4-panel-v1.ctl` 路径。只读时比对两次快照，写入优先用共享映射，无法映射时按字段写入，最后发布请求号。权限错误、符号链接、异常文件和已开始的写入均不切换路径。
- 真机排查时，`Panel validated` 仅表示文件通过基本校验。记录中的 `data` 或 `user-data` 指明打开成功的路径，`retry errno` 为该路径第一次打开时的错误码，0 表示无需重试。还需确认 `Attached to the game overlay`、开关对应的 `Service saved settings`、调速对应的 `Service applied request`，并在游戏中观察进度持续变化。FTP 能读取文件不能证明菜单进程能读取文件。
- 当前台用户与任务归属一致、已加载且处于工作态时，daemon 每 200 毫秒更新心跳。PS4 菜单每 500 毫秒刷新行内容和控件选值。心跳超过 5 秒即停止显示旧任务。另按采样时间清除过期速率。
- 只公开进度、阶段、分卷号、速度、策略、浮层设置和临时任务标识。任务标识由 daemon 私下关联到本地任务、订单和商品。PS4 服务不公开订单号、标题、URL、令牌或路径。
- 传输优先于本地处理，同类按创建顺序选择。暂停与继续复用原有命令。继续前异步检查现有策略，等待时继续发布进度。需要输入家长 PIN 时请在鲁哆啦内继续。
- 旧版或未运行的 daemon 会显示「下载服务当前不可用」。PS4 不读取 PS5 的旧版 JSON 文件。

## 5. 宿主回归

在 nexHEN 根目录运行以下命令，将第一个参数指向已应用补丁的 ludora-ps4 工作树。

```sh
python3 tools/test-ps4-download-panel.py /path/to/ludora-ps4
python3 tools/check-i18n-gaps.py
```

联测编译实际面板、渲染、映射和 daemon 会话代码。用内存控件模拟游戏画面，用模拟队列和策略查询验证命令回执、慢查询、任务切换、用户切换、待机、服务重启、隐藏与预览。PS4 的任务选择和进度字段另由 `bash scripts/run-host-tests.sh -k ps4_download_toolbox` 验证。

## 6. 真机验收

- PS5 + PS4 分别真机:长按 Share 呼出 nexHEN toolbox → 下载 section → 调档/暂停/继续实时生效,
  与鲁哆啦应用内下载中心数值一致(同一 revision 下字节/百分比/速率一致)。
- PS4 兼容游戏(CUSA39745)与 PS5 原生游戏都验证呼出与操作(PS5 端 nexHEN 模型天然支持,无需注入)。
- 中文界面:zh-CN 控制台下所有下载面板文案为中文,无英文残留。
- 档位/临时档/恢复语义与 ludora-ps5 `ld_bg_policy.h` 一致。

---

## 7. 发布及兼容性

PS4 的源码联调与宿主回归已完成。真机上仍要确认 ShellUI 对映射文件的访问、游戏场景显示、待机唤醒和真实任务进度。不能用宿主回归替代设备验收。

### PS5 既有发布记录

- **真机验证**:✅ 已正式发布 build 220 到生产(COS `nexHEN-PS5-075194fbf8dc.elf` + `payloads.json` 同步,公网回读 sha256 核验一致)。待真机重启走 autoload 后长按 Share 呼出 → 下载 section → 调档/暂停实测。
- 🔴 **为什么必须走发布、不能直接替换 elf**:`nexhen` 是 repo 槽,开机时 pldmgr 的 `ludora_bootstrap.c::slot_repo_installed()` 会把落盘 checksum 与官方 `payloads.json` 比对,**不一致就重新下载覆盖**(`[LUDORA] check nexhen: checksum changed … -> re-download`)。直接替换 elf + 改 meta.json 会在重启时被回滚 —— 已踩坑,勿再走捷径。

### 关键 ABI 契约

- PS5 的共享内存名为 `/ldps5bg248ctl`。PS4 使用 §4.2 的独立映射。基础段长 64 字节。PS4 需要完整的 120 字节布局。
- 偏移 64 为浮层设置，68 为进度序列，72 为进度时间，104 为阶段。读取前后必须是相同的偶数序列。进度时间为 0 表示没有活动任务。
- 速度为 0 到 4，暂停、继续、恢复分别为 5、6、7。8 到 19 为带时长的速度档。20 到 27 对应预设、显示、隐藏、切换和四个方向。
- `heartbeat`、`issued` 和 `hud_at` 均为 `CLOCK_MONOTONIC` 毫秒。只有 PS5 旧版 JSON 的 `at` 使用 Unix 时间秒。
