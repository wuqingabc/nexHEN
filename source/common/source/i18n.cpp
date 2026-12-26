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

#include "globals.h"
#include "sdk_defs.h"
#include "system.h"
#include "system_includes.h"

#include "i18n.h"

namespace {

struct Entry {
  const char *en;
  const char *zh;
};

// Single source of truth for the Simplified Chinese translation. The English
// string is the gettext-style msgid; it is matched byte-for-byte, so keys that
// embed the platform glyph are written with NAME_SYM exactly as the callers
// build them. Strings not listed here fall through unchanged.
constexpr Entry kTranslations[] = {
    // Navigation and shared entry labels (toolbox quick menu / home nav).
    {"Toolbox", "工具箱"},
    {"Payloads", "负载"},
    {"Plugins", "插件"},
    {"Cheats", "金手指"},
    {"Package Installer", "软件包安装器"},
    {"Configuration", "配置"},

    // Toolbox root rows.
    {"Installation Queue", "安装队列"},
    {"Waiting, installing and completed packages", "等待、安装中和已完成的软件包"},
    {"From /data/nexHEN/pkgs, /data/pkgs, /data/pkg or pkgs on a drive",
     "来自 /data/nexHEN/pkgs、/data/pkgs、/data/pkg 或驱动器上的 pkg"},
    {"Start payloads and choose what loads with " NAME_SYM,
     "启动负载并选择随" NAME_SYM "加载的内容"},
    {"Installed Payloads", "已安装负载"},
    {"From /data/nexHEN/payloads or plugins, /data/payloads or payloads on a "
     "drive",
     "来自 /data/nexHEN/payloads 或 plugins、/data/payloads 或驱动器上的负载"},
    {"Load at Startup", "开机时加载"},
    {"Choose automatic payloads", "选择自动加载的负载"},
    {"Load plugins into the running game", "向运行中的游戏加载插件"},
    {"Cheats for the running game and cheat downloads", "运行中游戏的金手指与下载"},
    {"Cheat Source", "金手指来源"},
    {"Where cheat downloads come from", "金手指下载的来源"},
    {"Download Cheats", "下载金手指"},
    {"Gets the latest cheats for the running game", "获取运行中游戏的最新金手指"},
    {"Download All Cheats", "下载全部金手指"},
    {"Gets every cheat there is; no game needs to be running",
     "获取全部金手指；无需运行任何游戏"},
    {"Services, game overlay and system", "服务、游戏叠加层与系统"},
    {"Services", "服务"},
    {"Servers that start with " NAME_SYM, "随" NAME_SYM "启动的服务器"},
    {"BIN Loader", "BIN 加载器"},
    {"binldr · port 9090", "binldr · 端口 9090"},
    {"ELF Loader", "ELF 加载器"},
    {"elfldr · port 9021", "elfldr · 端口 9021"},
    {"FTP Server", "FTP 服务器"},
    {"ftpsrv · port 2121", "ftpsrv · 端口 2121"},
    {"Kernel Log Server", "内核日志服务器"},
    {"klogsrv · port 3232", "klogsrv · 端口 3232"},
    {"Web Server", "网页服务器"},
    {"websrv · port 8080", "websrv · 端口 8080"},
    {"Shell Server", "Shell 服务器"},
    {"shsrv · port 2323", "shsrv · 端口 2323"},
    {"Debug Server", "调试服务器"},
    {"gdbsrv · port 2159", "gdbsrv · 端口 2159"},
    {"Discord RPC Server", "Discord RPC 服务器"},
    {"rpcsrv · port 8000", "rpcsrv · 端口 8000"},

    // Game overlay.
    {"Game Overlay", "游戏叠加层"},
    {"Performance stats drawn over games", "游戏上显示的运行状态数据"},
    {"Show Overlay", "显示叠加层"},
    {"Turns the whole overlay on or off", "整体开启或关闭叠加层"},
    {"Position", "位置"},
    {"Screen corner the overlay sits in", "叠加层所在的屏幕角落"},
    {"Top Left", "左上"},
    {"Top Right", "右上"},
    {"Bottom Left", "左下"},
    {"Bottom Right", "右下"},
    {"Top Center", "顶部居中"},
    {"Bottom Center", "底部居中"},
    {"Colors", "颜色"},
    {"Red, green and blue for the overlay", "叠加层的红、绿、蓝"},
    {"Label Red", "标签红"},
    {"Red channel of the captions", "标签文字的红色通道"},
    {"Label Green", "标签绿"},
    {"Green channel of the captions", "标签文字的绿色通道"},
    {"Label Blue", "标签蓝"},
    {"Blue channel of the captions", "标签文字的蓝色通道"},
    {"Value Red", "数值红"},
    {"Red channel of the readings", "读数的红色通道"},
    {"Value Green", "数值绿"},
    {"Green channel of the readings", "读数的绿色通道"},
    {"Value Blue", "数值蓝"},
    {"Blue channel of the readings", "读数的蓝色通道"},
    {"Background Red", "背景红"},
    {"Red channel of the panel behind the overlay", "叠加层后面板的红色通道"},
    {"Background Green", "背景绿"},
    {"Green channel of the panel behind the overlay", "叠加层后面板的绿色通道"},
    {"Background Blue", "背景蓝"},
    {"Blue channel of the panel behind the overlay", "叠加层后面板的蓝色通道"},
    {"Background Opacity", "背景不透明度"},
    {"How solid the panel behind the overlay is", "叠加层后面板的透明度"},
    {"Text Size", "文字大小"},
    {"How large the overlay text is", "叠加层文字的大小"},
    {"Small", "小"},
    {"Medium", "中"},
    {"Large", "大"},
    {"Display Order", "显示顺序"},
    {"Choose which stats come first", "选择哪些数据排在前面"},
    {"Frame Time", "帧时间"},
    {"How long each frame takes, in milliseconds", "每帧耗时，单位毫秒"},
    {"Frame rate of the running game", "运行中游戏的帧率"},
    {"Lowest FPS", "最低 FPS"},
    {"The lowest frame rate since the game opened", "游戏打开以来的最低帧率"},
    {"Average FPS", "平均 FPS"},
    {"The average frame rate since the game opened", "游戏打开以来的平均帧率"},
    {"Play Time", "游玩时长"},
    {"How long the running game has been open", "运行中游戏已打开的时长"},
    {"Console Uptime", "主机运行时间"},
    {"How long the console has been on", "主机已开机多久"},
    {"CPU Frequency", "CPU 频率"},
    {"Current CPU clock speed", "当前 CPU 时钟频率"},
    {"CPU Usage", "CPU 使用率"},
    {"How busy the CPU is, averaged across all cores",
     "CPU 繁忙程度，所有核心的平均值"},
    {"Thread Count", "线程数"},
    {"Threads running on the console", "主机上运行的线程"},
    {"RAM Usage", "内存使用"},
    {"System memory in use", "正在使用的系统内存"},
    {"VRAM Usage", "显存使用"},
    {"Video memory in use", "正在使用的显存"},
    {"IP Address", "IP 地址"},
    {"Network address of this console", "这台主机的网络地址"},
    {"Fan Speed", "风扇转速"},
    {"Current cooling fan duty cycle", "当前散热风扇占空比"},
    {"Background", "背景"},
    {"Draws a translucent panel behind the overlay", "在叠加层后方绘制半透明面板"},
    {"Temperatures", "温度"},
    {"CPU, SoC or both", "CPU、SoC 或两者"},
    {"None", "无"},
    {"Both", "两者"},
    {"Use Fahrenheit", "使用华氏度"},
    {"Shows temperatures in °F", "以华氏度显示温度"},

    // Shared list choices.
    {"Off", "关"},
    {"On", "开"},
    {"Used / Total", "已用 / 总量"},
    {"Used / Total (%)", "已用 / 总量（%）"},
    {"Percentage", "百分比"},
    {"Used", "已用"},

    // System.
    {"System", "系统"},
    {"Fan, drives, disc and home screen", "风扇、驱动器、光盘与主屏幕"},
    {"Fan Target", "风扇目标"},
    {"Temperature the fan works to hold", "风扇要维持的温度"},
    {"Reset Fan Target", "重置风扇目标"},
    {"Restores the stock temperature target", "恢复默认的温度目标"},
    {"Console Info Overlay", "主机信息叠加层"},
    {"Shows console information on the home screen", "在主屏幕显示主机信息"},
    {"Mount USB and External Drives", "挂载 USB 与外部驱动器"},
    {"Makes connected drives available to apps", "让已连接的驱动器可供应用使用"},
    {"Show Title IDs on Home Screen", "在主屏幕显示标题 ID"},
    {"Shows the title ID on each game tile", "在每个游戏磁贴上显示标题 ID"},
    {"Hide PSN Tiles on Home Screen", "在主屏幕隐藏 PSN 磁贴"},
    {"Hides What's New, PlayStation Store, Live from PlayStation and other PSN "
     "items",
     "隐藏最新消息、PlayStation Store、PlayStation 动态及其他 PSN 项目"},
    {"Close Disc Player on Load", "加载后关闭光盘播放器"},
    {"Closes the disc player once nexHEN has loaded from it",
     "nexHEN 从光盘加载完毕后关闭光盘播放器"},
    {"Eject Disc on Load", "加载后弹出光盘"},
    {"Ejects the disc nexHEN was loaded from", "弹出 nexHEN 加载来源的光盘"},
    {"Remote Play", "远程游玩"},
    {"Pair a phone, PC or handheld with this console",
     "将手机、PC 或掌机与这台主机配对"},
    {"Debug Menu", "调试菜单"},
    {"How much of the console's own debug menu is offered",
     "提供多少主机自带的调试菜单"},
    {"Mini Menu", "迷你菜单"},
    {"Full Menu", "完整菜单"},

    // Date and time.
    {"Date and Time", "日期和时间"},
    {"Set the clock from the network or to a fixed date",
     "从网络或固定日期设置时钟"},
    {"Update Date and Time", "更新日期和时间"},
    {"Sets the console clock now from the chosen source",
     "立即从所选来源设置主机时钟"},
    {"Update Source", "更新来源"},
    {"Where the date and time come from", "日期和时间的来源"},
    {"Network (ntp.aliyun.com)", "网络（ntp.aliyun.com）"},
    {"Fake Date (2025/01/01)", "假日期 (2025/01/01)"},
    {"Update at Startup", "开机时更新"},
    {"Sets the clock every time nexHEN loads", "每次 nexHEN 加载时设置时钟"},

    // Controller shortcuts.
    {"Controller Shortcuts", "手柄快捷键"},
    {"Open the toolbox or cheats from anywhere", "在任何位置打开工具箱或金手指"},
    {"Open Toolbox", "打开工具箱"},
    {"Opens the toolbox, even while a game is running",
     "打开工具箱，即使游戏正在运行"},
    {"Open Cheats", "打开金手指"},
    {"Opens cheats for the running game", "打开运行中游戏的金手指"},
    {"Hold Share", "按住 Share"},
    {"Hold Create", "按住 Create"},
    {"Tap Share", "点按 Share"},
    {"Tap Create", "点按 Create"},
    {"Double-tap Share", "双击 Share"},
    {"Double-tap Create", "双击 Create"},
    {"Double-press PS", "双击 PS"},

    // Debug.
    {"Debug", "调试"},
    {"Application and nexHEN controls", "应用与 nexHEN 控制"},
    {"Close Running App", "关闭运行中的应用"},
    {"Closes the foreground application through ShellCore",
     "通过 ShellCore 关闭前台应用"},
    {"Reload ShellUI", "重载 ShellUI"},
    {"Reloads the nexHEN ShellUI worker", "重载 nexHEN 的 ShellUI 工作进程"},
    {"Restarts ShellUI and loads nexHEN into it again",
     "重启 ShellUI 并重新加载 nexHEN"},
    {"Restart Daemon", "重启守护进程"},
    {"Restarts nexHEN while keeping service payloads running",
     "重启 nexHEN，同时保持服务负载运行"},
    {"Load into ShellUI", "加载到 ShellUI"},
    {"Off leaves ShellUI stock from the next load, without this toolbox",
     "关闭后，从下次加载起 ShellUI 保持原版，不带本工具箱"},
    {"Dump System UI Bundles", "转储系统 UI Bundle"},
#ifdef __PROSPERO__
    {"Saves each system UI bundle to " RNPS_DUMP_DIR " as it loads",
     "加载时把每个系统 UI bundle 保存到 " RNPS_DUMP_DIR},
#endif
    {"Log Registry Reads", "记录注册表读取"},
    {"Logs every registry key ShellUI reads", "记录 ShellUI 读取的每个注册表键"},
    {"Debug Settings", "调试设置"},
    {"The console's own debug settings", "主机自带的调试设置"},
    {"Update " NAME_SYM, "更新" NAME_SYM},
    {"Checks for and installs updates", "检查并安装更新"},
    {"Install Ludora", "安装鲁哆啦"},
    {"Download and install Ludora", "下载并安装鲁哆啦"},
    {"Check Ludora Update", "检查鲁哆啦更新"},

    // Ludora download panel.
    {"Game Tools", "游戏工具"},
    {"Ludora Task Downloads", "鲁哆啦任务下载"},
    {"Download speed and the in-game overlay", "下载速度与游戏浮层"},
    {"No active download", "当前没有进行中的任务"},
    {"Open Ludora to manage download tasks", "打开鲁哆啦管理下载任务"},
    {"Speed", "下载速度"},
    {"Current limit: %.1f MB/s", "当前限速：%.1f MB/s"},
    {"Current limit: Unlimited", "当前不限速"},
    {"Download service unavailable", "下载服务当前不可用"},
    {"Smart", "智能"},
    {"Full Speed", "全速"},
    {"Balanced", "均衡"},
    {"Game First", "游戏优先"},
    {"Online First", "联机优先"},
    {"Pause Download", "暂停下载"},
    {"Resume Download", "继续下载"},
    {"Download Paused", "下载已暂停"},
    {"Pause the current transfer; manual resume only", "暂停当前传输，需手动继续"},
    {"Duration", "临时档时长"},
    {"Choose the duration before applying a speed mode", "先选择时长，再应用下载速度档"},
    {"Auto", "自动"},
    {"15 minutes", "15 分钟"},
    {"30 minutes", "30 分钟"},
    {"60 minutes", "60 分钟"},
    {"Show Download Overlay", "显示下载浮层"},
    {"Show download, verification, extraction and installation progress in games", "在游戏中显示下载、校验、解压和安装进度"},
    {"Download progress", "下载进度"},
    {"Downloaded", "已下载"},
    {"Preparing download", "正在准备下载"},
    {"Verifying download", "正在校验下载文件"},
    {"Checking downloaded files", "正在检查下载文件"},
    {"Getting download link", "正在获取下载链接"},
    {"Verifying part %u of %u", "正在校验第 %u 卷（共 %u 卷）"},
    {"Checking part %u of %u", "正在检查第 %u 卷（共 %u 卷）"},
    {"Preparing part %u of %u", "正在准备第 %u 卷（共 %u 卷）"},
    {"Checking extraction checkpoint", "正在校验解压断点"},
    {"Waiting to retry download", "正在等待重试"},
    {"Finalizing downloaded files", "正在整理下载文件"},
    {"Preparing to extract", "正在准备解压"},
    {"Resuming extraction", "正在恢复解压"},
    {"Extracting", "正在解压"},
    {"Verifying extracted files", "正在校验解压文件"},
    {"Installing", "正在安装"},
    {"Finishing installation", "正在完成安装"},
    {"Writing and verifying", "正在写入并校验"},
    {"Download Overlay Position", "下载浮层位置"},
    {"Custom Position", "自定义位置"},
    {"Keep Current Position", "保留当前位置"},
    {"Move Left", "左移"},
    {"Move Right", "右移"},
    {"Move the download overlay by 1%", "将下载浮层移动 1%"},
    {"Reset Overlay Position", "重置浮层位置"},
    {"Move the download overlay to the bottom left", "将下载浮层移回左下角"},
    {"Could not save download overlay settings", "无法保存下载浮层设置"},
    {"Save the overlay settings in Ludora or update the download service",
     "请在鲁哆啦内保存浮层设置，或更新下载服务"},
    {"Preview Download Overlay", "预览下载浮层"},
    {"Download Overlay Preview", "下载浮层预览"},
    {"Return to the game to preview the download overlay", "返回游戏查看下载浮层预览"},
    {"Enable the download overlay before previewing it", "请先开启下载浮层再预览"},
    {"Could not send the download command", "无法发送下载指令"},
    {"The download service did not apply the command", "下载服务未执行该指令"},
    {"The download task changed. Select it again.", "下载任务已变化，请重新选择"},
    {"Wait for the download service to apply the previous command",
     "请等待下载服务处理上一条指令"},
    {"Restore Default", "恢复默认"},
    {"End the temporary limit and restore the default speed mode",
     "结束临时限速并恢复默认速度档"},

    // About.
    {"About", "关于"},
    {"Version, credits and support", "版本、致谢与支持"},
    {"Credits", "致谢"},
    {"The people who made nexHEN", "制作 nexHEN 的人们"},
    {"Testers", "测试者"},
    {"The people who tested nexHEN", "测试 nexHEN 的人们"},
    {"References", "参考资料"},
    {"The projects nexHEN builds on", "nexHEN 所基于的项目"},
    {"Support", "支持"},
    {"Donate, report issues, hang out", "捐赠、反馈问题、交流"},

    // Button hints (toolbox footer / PS5 hint strip).
    {"Select", "选择"},
    {"Back", "返回"},
    {"Refresh", "刷新"},
    {"Move Up", "上移"},
    {"Move Down", "下移"},
    {"Confirm", "确认"},
    {"Previous File", "上一文件"},
    {"Next File", "下一文件"},
    {"Remove", "移除"},
    {"OK", "确定"},
    {"Cancel", "取消"},

    // Fan target.
    {"Back to the stock ", "恢复到默认 "},
    {"The stock target is not known yet", "默认目标温度尚不可知"},
    {" - reading the stock target", " - 正在读取默认目标"},
    {"Placeholder - ", "占位 - "},

    // Confirmations.
    {"Download every cheat? This can take a while, and it keeps going in the "
     "background.",
     "下载全部金手指？可能需要一段时间，且会在后台持续进行。"},
    {"Download and install the latest nexHEN?", "下载并安装最新版 nexHEN？"},

    // Package installer / queue.
    {"Installing ", "安装中 "},
    {"Uploading ", "上传中 "},
    {"Queued for install", "排队等待安装"},
    {"Paused", "已暂停"},
    {"Installed", "已安装"},
    {"Install failed · press to retry", "安装失败 · 点击重试"},
    {" package", " 个软件包"},
    {" packages", " 个软件包"},
    {"Upload or add a link from a browser at http://",
     "在浏览器中通过 http:// 上传或添加链接"},
    {"this console", "这台主机"},
    {"Extended Storage ", "扩展存储 "},
    {"Disc", "光盘"},
    {"Install All", "全部安装"},
    {"Queues ", "排队 "},
    {" from ", " 来自 "},
    {"Queue ", "排队 "},
    {"No packages here", "这里没有软件包"},
    {"Showing ", "显示 "},
    {" of ", " / "},
    {" · Install All queues every one", " · 全部安装会排队所有项目"},
    {"No packages found on any drive", "任何驱动器上都没有找到软件包"},
    {"No packages queued", "没有排队中的软件包"},
    {"Clear Queue", "清空队列"},
    {"Removes every entry; one that is installing is cancelled",
     "移除所有项目；正在安装的项目会被取消"},
    {"Remove every entry from the queue?", "从队列中移除所有项目？"},

    // Plugins.
    {"Load into the game; ELF plugins remain until the game closes",
     "加载到游戏中；ELF 插件会保留到游戏关闭"},
    {"Load or unload in the running game", "在运行中的游戏中加载或卸载"},
    {"Loads automatically with ", "随以下内容自动加载："},
    {"Load into the running game", "加载到运行中的游戏"},
    {" · only for ", " · 仅适用于 "},
    {"Not installed", "未安装"},
    {"Every title, including ones installed later",
     "所有游戏，包括之后安装的"},
    {"Open now", "立即打开"},
    {" · open now", " · 立即打开"},
    {"Load by itself with every title", "随每个游戏自动加载"},
    {"Already loads with every title", "已随每个游戏加载"},
    {"Load by itself when this title starts", "此游戏启动时自动加载"},
    {"No plugins found in ", "在以下位置未找到插件："},
    {", /data/plugins or plugins on a drive", "、/data/plugins 或驱动器上的插件"},
    {"Plugin list loading; reopen Toolbox", "插件列表加载中；请重新打开工具箱"},
    {"Running game: ", "运行中的游戏："},
    {"Autoload", "自动加载"},
    {"Choose the plugins each title loads", "选择每个游戏加载的插件"},
    {"Plugin Autoload", "插件自动加载"},
    {" plugin", " 个插件"},
    {" plugins", " 个插件"},

    // Payloads.
    {"Load this payload whenever " NAME_SYM " starts",
     "每当" NAME_SYM "启动时加载此负载"},
    {"Loads automatically with " NAME_SYM, "随" NAME_SYM "自动加载"},
    {"Start or stop this payload", "启动或停止此负载"},
    {"No payloads found in ", "在以下位置未找到负载："},
    {", /data/payloads or payloads on a drive", "、/data/payloads 或驱动器上的负载"},
    {"Payload Manager", "负载管理器"},
    {"From /data/pldmgr/payloads", "来自 /data/pldmgr/payloads"},
    {"Payload list loading; reopen Toolbox", "负载列表加载中；请重新打开工具箱"},

    // Cheats.
    {"No cheats cached for this game. Use Download Cheats below to fetch them.",
     "此游戏还没有缓存的金手指。使用下方的“下载金手指”获取。"},
    {" Cheats", " 金手指"},
    {" Cheats - ", " 金手指 - "},

    // About intro.
    {"Thanks for choosing ", "感谢使用 "},
    {" (build ", "（build "},
    {"), open-source by ", "），开源作者 "},

    // QR support page.
    {"Consider a small donation @ ", "可考虑小额捐赠 @ "},
    {"Found a bug? Please report it @ ", "发现 bug？请反馈 @ "},
    {"Feel free to hang out in the community Discord @ ", "欢迎加入社区 Discord @ "},
    {"This is not a support focused server, so please report issues on the "
     "GitHub Repository.",
     "该服务器并非技术支持重点，请在 GitHub 仓库反馈问题。"},
    {"Send a donation", "发送捐赠"},
    {"Report an issue", "反馈问题"},
    {"Join the Discord", "加入 Discord"},

    // Overlay order.
    {"Shown in the overlay", "在叠加层中显示"},
    {"Turned off", "已关闭"},

    // Debug notice dialog.
    {"These are the console's own developer settings. Only change something "
     "here if you know what it does, because a wrong setting can cause "
     "problems.",
     "这些是主机自带的开发者设置。只有在了解其作用时才在此更改，因为错误的设置可能导致问题。"},

    // Home folders JavaScript layer.
    {"Open", "打开"},
    {"Folder", "文件夹"},
    {"Search", "搜索"},
    {"Folder Default", "文件夹默认"},
    {"Close Media", "关闭媒体"},
    {"Close Game", "关闭游戏"},
    {"Play Game", "开始游戏"},
    {"Play", "开始"},
    {"Start", "开始"},
    {"Rename Folder", "重命名文件夹"},
    {"Folder Name", "文件夹名称"},
    {"Remove from ", "从以下文件夹移除："},
    {"Add to Folder", "添加到文件夹"},

    // Notification toasts (daemon and ShellUI).
    {"Decryption done: %d decrypted, %d failed", "解密完成：%d 个成功，%d 个失败"},
    {"Downloading the latest " NAME_SYM "...", "正在下载最新版 " NAME_SYM "..."},
    {"The update download failed", "更新下载失败"},
    {NAME_SYM " %s is available. Update it from the toolbox",
     NAME_SYM " %s 有新版本可用。请从工具箱更新"},
    {"Incomplete package: %s", "软件包不完整：%s"},
    {"Install failed: %s (0x%08X)", "安装失败：%s（0x%08X）"},
    {"Install failed: %s: %s", "安装失败：%s：%s"},
    {"No install progress reported for %s", "%s 未报告安装进度"},
    {"Install failed: %s", "安装失败：%s"},
    {"Released %d drive(s)", "已释放 %d 个驱动器"},
    {"Will mount drives when an app opens", "打开应用时将挂载驱动器"},
    {"Found no drives to mount for %s", "没有为 %s 找到要挂载的驱动器"},
    {"Mounted drives for %s", "已为 %s 挂载驱动器"},
    {"Starting the update...", "正在开始更新..."},
    {"Could not reach the time server", "无法连接时间服务器"},
    {"Failed to start %s!", "无法启动 %s！"},
    {"ELF Loader handoff failed; load nexHEN again",
     "ELF Loader 交接失败；请重新加载 nexHEN"},
    {"No foreground application found to unjail", "没有找到要解除越狱的前台应用"},
    {"[%s] Already unjailed (PID %d)", "[%s] 已解除越狱（PID %d）"},
    {"Could not unjail %s (PID %d)", "无法解除越狱 %s（PID %d）"},
    {"[%s] Un-jailed (PID %d)", "[%s] 已解除越狱（PID %d）"},
    {"No foreground application found to rejail", "没有找到要重新越狱的前台应用"},
    {"[%s] No saved jail state (PID %d)", "[%s] 没有已保存的越狱状态（PID %d）"},
    {"Could not restore credentials for PID %d", "无法为 PID %d 恢复凭据"},
    {"[%s] Re-jailed (PID %d)", "[%s] 已重新越狱（PID %d）"},
    {"%s kept restarting with its plugins loaded at start-up; they now load a "
     "moment later",
     "%s 因开机加载插件而反复重启；现改为稍后再加载"},
    {"Is still reading %s, try again in a moment", "仍在读取 %s，请稍后再试"},
    {"Could not locate %s in memory", "无法在内存中定位 %s"},
    {"Is downloading every %s cheat; this takes a few minutes",
     "正在下载 %s 的全部金手指；这需要几分钟"},
    {"Needs a game running to find its cheats", "需要运行游戏才能查找金手指"},
    {"Found cheats for %s, but none for version %s",
     "找到了 %s 的金手指，但没有版本 %s 的"},
    {"Downloaded %d cheat file(s) for %s", "已为 %s 下载 %d 个金手指文件"},
    {"Could not reach %s for cheats; check the network",
     "无法连接 %s 获取金手指；请检查网络"},
    {"Found no %s cheats for %s", "没有找到 %s 的金手指（%s）"},
    {"%s ran and finished", "%s 已运行并结束"},
    {"Queued %u of %u packages", "已排队 %u/%u 个软件包"},
    {"Queued: %s", "已排队：%s"},
    {"Already queued: %s", "已在队列中：%s"},
    {"Could not queue: %s", "无法排队：%s"},
    {"The cheat download could not start", "无法开始下载金手指"},
    {"That cheat could not be applied", "无法应用该金手指"},
    {"There is no running app to close", "没有正在运行的应用可关闭"},
    {"The stock fan target is not known yet", "默认风扇目标尚不可知"},
    {"Fan target reset to %d C", "风扇目标已重置为 %d C"},
    {"Please launch an application first!", "请先启动一个应用！"},
    {"%s is only for %s", "%s 仅适用于 %s"},
    {"Remote Play device paired", "远程游玩设备已配对"},
    {"The date and time could not be set", "无法设置日期和时间"},
    {"Date and time updated", "日期和时间已更新"},
    {"Welcome to " NAME_SYM " ", "欢迎使用 " NAME_SYM " "},
    {"Welcome to " NAME_SYM NOTIFY_ACTION "Open The Toolbox" NOTIFY_ACTION
     "%s",
     "欢迎使用 " NAME_SYM NOTIFY_ACTION "打开工具箱" NOTIFY_ACTION "%s"},

    // Remote Play message dialog (PS4).
    {"Remote Play is unlocked each time " NAME " loads.\n\nTo pair a device, "
     "open Settings > Remote Play Connection Settings > Add Device and enter "
     "the code shown there in your Remote Play app. The user's account has to "
     "be activated first.",
     "每次 " NAME " 加载时都会解锁远程游玩。\n\n要配对设备，请打开 设置 > "
     "远程游玩连接设置 > 添加设备，然后在你的远程游玩应用中输入那里显示的代码。"
     "用户的账户需要先激活。"},

    // Remote Play reporting (PS5).
    {"Not available on this firmware", "此固件上不可用"},
    {"Remote Play pairing is not available on this firmware",
     "此固件不支持远程游玩配对"},
    {"This user's account is not activated", "此用户的账户未激活"},
    {"Remote Play needs an activated account for this user",
     "远程游玩需要此用户已激活的账户"},
    {"The console would not give a pairing code", "主机无法提供配对码"},
    {"The console would not give a Remote Play pairing code",
     "主机无法提供远程游玩配对码"},
    {"Code %04u %04u   Account ID %s", "码 %04u %04u   账户 ID %s"},
    {"Remote Play code %04u %04u", "远程游玩码 %04u %04u"},

    // v1.50 nightly 新增(补翻译):补丁系统 / 120Hz / 分页 / 插件空态。
    {" Cheats & Patches", " 金手指与补丁"},
    {" Cheats & Patches - ", " 金手指与补丁 - "},
    {"Page ", "第 "},
    {" · Showing ", " · 显示 "},
    {"–", "–"},
    {"Start a game to load these plugins", "启动游戏以加载这些插件"},
    {"No payloads found in a payloads folder under /data or on a drive",
     "在 /data 下或驱动器上的 payloads 目录中没有负载"},
    {"A cheat download is already running; wait for it to finish",
     "金手指下载正在进行，请等待完成"},
    {"Is downloading every %s cheat", "正在下载 %s 的全部金手指"},
    {"Downloaded %d cheat files so far; still downloading",
     "已下载 %d 个金手指文件，仍在下载中"},
    {"%s doesn't match this version of %s, so it was not applied",
     "%s 与此版本的 %s 不匹配，因此未应用"},
    {"Is downloading game patches from %s", "正在从 %s 下载游戏补丁"},
    {"Downloaded %d patch file(s) from %s", "已下载 %d 个补丁文件（来自 %s）"},
    {"The patch download had no patches for this console",
     "补丁下载中没有适用于本机的补丁"},
    {"Could not download game patches; check the network",
     "无法下载游戏补丁，请检查网络"},
    {"Could not apply patches to %s", "无法向 %s 应用补丁"},
    {"Applied %d patch(es) to %s", "已应用 %d 个补丁到 %s"},
    {"Applied %d patch(es) to %s; %d line(s) failed",
     "已应用 %d 个补丁到 %s；%d 行失败"},
    {"That patch could not be changed", "无法更改该补丁"},
    {"The patch download could not start", "无法启动补丁下载"},
    {"Could not turn on 120Hz for %s", "无法为 %s 开启 120Hz"},
    {"%s for %s", "%s（%s）"},
    {"The bundle dumper could not be started", "无法启动系统 UI Bundle 转储工具"},
    {"%s cannot run at 120Hz", "%s 无法以 120Hz 运行"},
    {"%s changes a system library, so it was not applied",
     "%s 会修改系统库，因此未应用"},
    {"%s did not start in Pro mode; close it and start it again to use its Pro patches",
     "%s 未以 Pro 模式启动；请关闭后重新启动以使用其 Pro 补丁"},
    {"%s is still loading, try again in a moment", "%s 仍在加载，请稍后再试"},
    {"%s was stopped but is stuck closing. Restart the console to clear it.",
     "%s 已停止但卡在关闭中。请重启主机以清除。"},
    {"120Hz is on for %s", "已为 %s 开启 120Hz"},
    {"Pro mode could not be turned on; restart the console and try again",
     "无法开启 Pro 模式；请重启主机再试"},
    {"This display does not support 120Hz", "此显示器不支持 120Hz"},
    {"This firmware locks the code of %s, so %s was not applied",
     "此固件锁定了 %s 的代码，因此 %s 未应用"},
    {"Update failed: %s", "更新失败：%s"},
    {"Update not confirmed: %s", "更新未确认：%s"},
};

int console_lang() {
  static int lang = -1;

  if (lang < 0) {
    int value = 0;

    lang = sceSystemServiceParamGetInt(SYSTEM_SERVICE_PARAM_ID_LANG, &value) == 0
               ? value
               : 0;
  }

  return lang;
}

bool chinese_console() {
  const int lang = console_lang();

  return lang == 10 || lang == 11;  // Traditional / Simplified Chinese
}

void json_escape(const char *text, std::string &out) {
  for (const char *c = text; *c; c++) {
    switch (*c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if ((unsigned char)*c < 0x20) {
        char buf[8];

        snprintf(buf, sizeof(buf), "\\u%04x", (unsigned char)*c);
        out += buf;
      } else {
        out += *c;
      }
    }
  }
}

}  // namespace

const char *tr(const char *en) {
  if (!en || !chinese_console())
    return en;

  for (const Entry &entry : kTranslations)
    if (!strcmp(entry.en, en))
      return entry.zh;

  return en;
}

const char *nexhen_lang() {
  switch (console_lang()) {
  case 11:
    return "zh-CN";
  case 10:
    return "zh-TW";
  default:
    return "en";
  }
}

std::string tr_confirm_phrase() {
  return std::string(tr("OK")) + "," + tr("Cancel");
}

std::string i18n_table_json() {
  std::string out = "{\"lang\":\"";
  std::string key, value;

  out += nexhen_lang();
  out += "\",\"t\":{";

  bool first = true;

  for (const Entry &entry : kTranslations) {
    key.clear();
    value.clear();
    json_escape(entry.en, key);
    json_escape(entry.zh, value);

    if (!first)
      out += ',';

    first = false;
    out += "\"" + key + "\":\"" + value + "\"";
  }

  out += "}}";

  return out;
}
