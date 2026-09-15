# LogonVideo 1.0 · Windows 11 登录界面视频锁屏

**简体中文** | [English](README.en.md)

把 Windows 11 登录界面的背景换成一段视频。

> **关于仓库名**：`Win11-Video-LockScreen-Shinjuku-Battle` 里的 "Shinjuku Battle"
> 指的是我做验证时用的那段演示视频。程序本身与具体视频无关，任何 H.264 的 MP4 都可以。
> **本仓库不含任何视频素材**，原因见「素材与版权」。

不同场景能拿到的东西不一样，这是实测结果，不是设计目标：

| 场景 | 视频 | 声音 |
|---|---|---|
| 开机 · 未登录的登录界面 | ✅ | ❌ 环境不允许，见「已知限制」 |
| 已登录后按 `Win+L` 的锁屏 | ✅ | ✅ |
| 登录后的桌面 | ✅ | ✅ |

渲染、音频、以及登录界面上"让开与恢复"的行为都在虚拟机里实测过。

---

## ⚠️ 安装前请先读这一段

**这是一个未签名的凭据提供程序。凭据提供程序加载在登录界面进程内，
是 Windows 上权限最敏感的一类组件 —— 理论上能接触你输入的明文密码。**

`bin\x64\` 里的两个二进制**未签名、无版本信息、无法验证作者身份**。
这正是本项目仍然附带完整源码的原因：**这是唯一的缓解手段 —— 你可以自己读、
自己编译**。`build\build.cmd` 一条命令即可重建两个二进制。

如果你不打算读代码，就**不该安装它**。

已经做到的自我约束，每一条都可复核：

- 提供程序**枚举 0 个凭据**、完全不碰密码、不接收键盘输入。它唯一的作用是
  "被 LogonUI 加载"这一件事，从而让子进程继承登录桌面。
- **零第三方依赖**：静态链接 CRT，导入表只有 Windows 系统 DLL（清单见 `NOTICE.txt`）。
- **零网络访问**：全部二进制里没有任何 URL、没有遥测、没有回连。
- **应急停用**：登录界面按 `Ctrl+Alt+F11`，会**持久化**禁用标志，重启不复原。
- **后台撤销通道**：`scripts\guest-stop-overlay.cmd` 经 vmrun 执行，
  **不依赖登录界面能否工作** —— 万一登录界面被遮住也能撤销。

风险本身没有被消除，只是被摊开在你面前。装到真机上是你的决定。

---

## 安装

二进制必须放在**非普通用户可写**的位置（登录路径上任何可被替换的文件
都等于 SYSTEM 代码执行）。安装脚本用的是 `C:\Program Files\`。

1. 把 `bin\x64\` 与 `scripts\` 放到目标机器上
2. 准备视频：**H.264 的 MP4**（见「需求」），放到
   `C:\ProgramData\LogonVideo\video.mp4`
3. 进 `scripts\`，**以管理员身份**运行 `install.cmd`
4. 锁定屏幕（`Win+L`）或重启，即应看到视频

卸载：管理员运行 `scripts\uninstall.cmd`。若 DLL 仍被 LogonUI 占用，
脚本会把它登记为下次开机删除 —— **卸载后需要重启一次**。

## 应急停用

| 手段 | 作用范围 | 依赖登录界面可用？ |
|---|---|---|
| 登录界面按 `Ctrl+Alt+F11` | 停用并持久化，重启不复原 | 是 |
| `scripts\guest-stop-overlay.cmd`（经 vmrun） | 置抑制标志 + 杀进程 | **否** |
| 管理员运行 `uninstall.cmd` | 彻底移除 | **否** |
| 什么都不做 | 13 分 25 秒后自动交还画面 | 否 |

最后一条是**与输入检测无关的硬兜底**：无论如何，画面都会自己回来。
它的值由媒体时长自动算出（播放两遍），换视频后自动跟随。

`Ctrl+Alt+F11` 写的是 `HKLM\SOFTWARE\LogonVideo\Disabled = 1`，
在登录界面上被遮住、鼠标键盘都没反应的情况下也能生效。**重新运行 `install.cmd`
会清除这个标志** —— 否则一次误触停用就会让后续每次安装都静默无效。

## 日志

两个进程都往 `C:\ProgramData\LogonVideo\logs\` 写日志：

| 文件 | 内容 |
|---|---|
| `provider.log` | 提供程序被加载、`SetUsageScenario`、拉起/拒绝拉起场景 |
| `overlay.log` | 解码帧数、呈现帧数、音频采样数、退出原因 |

排查时用 `grep` 而不是 `tail`：遗留进程的 `presented N frames` 会刷屏，
把关键行挤出 `tail` 的窗口。**帧数上升不等于像素真的上屏**，这一条吃过亏，
详见「踩过的坑」。

## 需求

- Windows 11（家庭版与专业版行为一致）
- 视频必须是 **H.264 / MP4**。这是 Media Foundation 系统级提供的编解码器，
  因此也是登录上下文里唯一可靠可用的。HEVC / MKV / AV1 依赖按用户安装的
  Store 扩展包，在登录上下文里**看不见**。
- 视频放置路径：`C:\ProgramData\LogonVideo\video.mp4`
  （也可用注册表 `HKLM\SOFTWARE\LogonVideo\VideoPath` 指定别处）

---

## 已实测结果

全部为虚拟机实测数据，非推断。

**渲染**（1280×720 视频，2560×1600 屏幕）

```
D3D11 device ok featureLevel=0xB000 warp=0        ← 硬件 D3D11，未降级到 WARP
visual transform scale=2.0000 offset=0.0,80.0     ← 16:9 视频在 16:10 屏上居中，上下各 80px
run end: decoded=683 presented=683 presentFailures=0
```

缩放数学正确：1280→2560 是 2 倍。（另注：曾出现"日志报 547 帧已呈现、
屏幕却全黑"的情况，根因是 `CopyResource` 要求源与目标尺寸一致，
详见「踩过的坑」。帧计数上升**不等于**像素真的上屏。）

**音频**（已登录桌面，35 秒运行）

```
audio: playing 2ch 44100Hz 16bit
audioSamplesPlayed=1553644   → 1553644 / 44100 = 35.2 秒
```

音频在 35 秒运行里播了 35.2 秒，实时、无欠载。`SamplesPlayed` 按帧计数
（40 个包 × 1024 采样 = 40960，与早期读数吻合）。

**凭据提供程序**（登录界面日志）

```
SetUsageScenario scenario=CPUS_LOGON desktop=Winlogon
SetUserArray users=1
GetCredentialCount -> 0 (provider is idle by design)
```

提供程序确实被 LogonUI 加载；返回 0 个凭据后 LogonUI 正常继续；
安装后**密码登录照常工作**（人工验证）。`desktop=Winlogon` 是关键信息 ——
它决定了子进程该继承哪个桌面。

---

## 已知限制

- **登录界面（认证前）不会有声音，这是环境边界。** 实测：在登录界面同时用
  两条完全不同的通路播放 —— winmm 的 `PlaySound` 播 `Alarm01.wav`（循环、
  音量大）与 XAudio2 播视频音轨。两条都成功打开设备
  （`PlaySound -> 1`，端点 `volume=1.00 muted=0`，`audioSamplesPlayed` 按实时递增），
  **两条都听不见**；而两条**都在登录那一刻响约一秒**。两条独立通路同时被压制，
  只能是环境因素：登录会话里进程的音频要到用户会话建立后才被路由到扬声器。
  Windows 自己在登录时响的那一声，正是同一个开关合上的时刻。
  因此**声音只在已登录后的锁屏上可期**。
- **多显示器未实现。** 场景只铺在选定的一块屏上，其余保持 Windows 原样。
- **重启后可能先出现 Windows 聚焦锁屏**（随机风景 + 资讯）。原因是 Windows 的
  "重启后自动登录并锁定"（ARSO）默认开启：重启后它先自动登录再锁上会话，
  于是你面对的是 `LockApp` 的锁屏，而不是登录界面。想直接进登录界面，
  可设 `HKLM\SOFTWARE\Policies\System\DisableAutomaticRestartSignOn = 1`。
- **音画同步未量化。** 机制上存在两个隐患：画面由系统计时器配速、声音由声卡
  自己的时钟播放（两个独立时钟）；启动时先灌入约 900 ms 音频而后第一帧才出现
  （固定初始偏置）。**实测观感同步，但没有量出偏移曲线**，因此不知道是固定偏置
  还是持续漂移。要修必须先量。

---

## 从零构建

```
git clone https://github.com/Elysia-laoda/Win11-Video-LockScreen-Shinjuku-Battle.git
cd Win11-Video-LockScreen-Shinjuku-Battle
build\build.cmd
```

产出 `build\out\overlay.exe` 与 `build\out\LogonVideoProvider.dll`。
需要 Visual Studio 的 C++ 工具集（脚本用 `vswhere` 自动定位），x64。

构建脚本会打印两个二进制的导入表与导出表 —— 导入表**不应出现 vcruntime / msvcp**，
导出表应包含未修饰的 `DllGetClassObject` 与 `DllCanUnloadNow`。
这两项是每次构建的自动核对，不是一次性的检查。

`src\` 与 `bin\x64\` 是同一份代码的两个形态：`bin\x64\` 是发布用的预编译产物，
给不想装 Visual Studio 的人；两者可互相印证。重建后与 `bin\x64\` 逐字节比对，
可以确认发布出来的二进制确实由这份源码编译而得。

## 关键设计决策

**为什么用凭据提供程序，而不是屏保。**
登录界面运行在 winlogon 的**安全桌面**上，普通进程够不着。凭据提供程序被
LogonUI 加载进自己的进程，而 LogonUI 就在那个桌面上 —— 因此它启动的子进程
天然继承登录桌面。屏保做不到：它的配置按用户作用域生效，且登录界面
**不启用 Direct3D**（实测报告：把系统自带的 `ssText3d.scr` 设为登录屏保会直接弹
"Direct3D 9.0 is needed"，而同一屏保在已登录状态下正常）。这也是必须由
**提供程序**拉起场景进程、而不能用计划任务的原因。

**为什么场景是独立进程。** 提供程序在 LogonUI 布局里只占一小块，盖不住整屏；
而且 DLL 应该尽可能少做事 —— 它在登录流程的必经路径上。

**为什么用 DirectComposition。** 登录界面由 DWM 合成，交给 DComp 的交换链走的是
和普通窗口一样的合成路径，不需要驱动层面的技巧。

**为什么软解而不是 DXVA。** 硬件解码在"已登录桌面"和"登录桌面"之间很可能行为不同，
而系统内存解码在两边一致。720p/22.5fps 每帧上传约 3.7 MB，不值得为它冒不确定性。

**为什么静态链接 CRT。** 动态链接会给一个必须加载进登录界面的 DLL 加上
`vcruntime140.dll` 依赖，而登录上下文里不保证有它。

**为什么输入检测不用 `GetLastInputInfo`。** 它只给一个"最后输入时刻"，
分不出鼠标移动和按键 —— 而锁屏的意义就是长时间静止展示，鼠标被碰一下就结束
是不可接受的。现在用 `GetAsyncKeyState` 逐键扫描（`0x01`–`0xFE`，含鼠标键），
纯鼠标移动没有虚拟键码，从构造上被排除。

**为什么输入时"让开"而不是退出。** 退出会让场景在被人注视时变得毫无用处
（有注视就有输入，视频只能存活一两秒）。现在是隐藏画面、安静 3 秒后自动恢复。

**为什么不用 `OpenInputDesktop` 判断"我还在不在显示中"。** 试过，删掉了。
按 `Win+L` 时被显示的桌面暂时仍是用户会话的 `Default`，而场景在 `Winlogon` 上，
于是正常转换被误判成"我已经不该在场"，场景 0.6 秒自杀。
现在改用**父进程监听**：提供程序把自己的 PID 传给场景，场景起一个线程
`WaitForSingleObject` 在父进程句柄上 —— 父进程（LogonUI）一消失立刻退出。
没有轮询、没有"判断失败"的分支，是确定性的。

---

## 踩过的坑

按"如果不记下来就会再踩一次"的顺序排列。

**`CopyResource` 要求源与目标尺寸完全一致。** 最初交换链按屏幕尺寸建、
上传纹理按视频尺寸，该调用每次静默失败，后台缓冲区留在黑色，而 `Present1`
照样返回成功 —— 日志于是理直气壮地报"365 帧已呈现"，屏幕上却是一块黑板。
修法：交换链改用视频尺寸，缩放交给 DComp 变换矩阵（GPU 合成时顺便做），
并把 `CopyResource`/`Present1` 的 HRESULT 查起来。
**教训：只看帧计数会以为成功了，必须验证像素真的上屏。**

**音频队列深度必须由完成回调递减。** `OnBufferEnd` 里漏掉这一步，
队列深度只增不减，涨到阈值后再也不读新数据 —— 表现为 20 秒只播了 0.9 秒声音。
**只看"已提交包数"会以为正常**，是 `SamplesPlayed`（设备真正消费掉的采样数）
把它暴露出来的。

**进程存活期必须与"该不该在场"对齐。** 场景在登录后存活了下来：窗口在已不显示的
桌面上（无画），但继续解码并推音频（有声）。而实例互斥锁当时由提供程序持有、
寿命是整个 LogonUI —— 于是场景被误杀后再也拉不起新的。
两条一起修：父进程监听负责退出，互斥锁改由**场景自己**持有（寿命 = 场景寿命），
提供程序只用 `OpenMutex` 做非占有式检查。

**"我加的保护"反过来伤主流程，出现了两次。** 一次是"判断不了就不退出"，
一次是桌面名比对在 `Win+L` 上误判。教训：给主流程加的冗余保险，
必须能说明它覆盖的、主机制覆盖不到的**具体**场景，否则它带来的风险大于收益。

**`vmrun` 的 guest 操作会静默失败。** 传带参数的 `.exe` 不可靠（多次报
"A file was not found" 或退出码非零、零输出）；`.cmd` 配 `-interactive` 也会
报文件不存在。可靠做法一律是**零参数的 `.cmd` 包装**。
另外**拷贝会被运行中的进程占用而静默失败** —— 部署后必须用哈希核对，
不要相信命令回显。

**`.def` 文件的注释用 `;`**，用 `//` 会出 LNK4017 并被忽略。

**看日志用 `grep` 而不是 `tail`。** 遗留进程的 `presented N frames` 会刷屏，
把关键行挤出 `tail` 的窗口 —— 我因此误判过一次"日志没写进去"。

**Windows 账户锁定会伪装成密码错误。** 反复失败的身份验证（包括 vmrun 的）
会触发锁定策略，而 VGAuth 把"账户已锁定"报成
`Invalid user name or password for the guest OS` —— 与真正的密码错误一字不差。
`net user <name>` 里的 `账户启用   已锁定` 才是判据。实验机上建议
`net accounts /lockoutthreshold:0` 直接关掉锁定策略。

---

## 目录

```
README.md              本文
README.en.md           英文版
NOTICE.txt             第三方与来源说明（含对先例的出处声明）
LICENSE                GPL-3.0
bin\x64\               预编译二进制（未签名）
  overlay.exe            场景渲染进程
  LogonVideoProvider.dll 凭据提供程序
build\build.cmd        构建脚本（含导入/导出表自动核对）
src\common\            共享日志
src\provider\          凭据提供程序
src\overlay\           场景进程：D3D11 + DirectComposition + Media Foundation
scripts\               安装、卸载、应急停用、以及验证用的探测脚本
tools\                 对两个二进制做逐字节/逐节比对的 PowerShell 脚本
```

## 验证脚本

`scripts\` 里的 `guest-*.cmd` 是虚拟机验证用的探针，交付包里一并保留，
因为「已实测结果」那一节的每个数字都是它们量出来的：

| 脚本 | 用途 |
|---|---|
| `install.cmd` / `uninstall.cmd` | 安装 / 卸载（含回滚与残留检查） |
| `guest-probe.cmd` | 环境基线：身份、进程、注册状态、锁屏配置、ARSO |
| `guest-stop-overlay.cmd` | **应急停用**：置抑制标志 + 杀进程（不依赖登录界面） |
| `guest-lock.cmd` | 锁定控制台以触发登录界面 |
| `guest-capture.cmd` / `.ps1` | 截图并算像素统计（证明像素真的上屏） |
| `guest-audio-probe.cmd` | 音频端点与设备状态 |
| `guest-set-testsound.cmd` | 开关 winmm 诊断音（加 `off` 关闭） |
| `guest-inject.cmd` / `.ps1` | **默认失效**：注入合成输入。开着会在实验中途杀掉被测场景，所以留在盘上并注明原因，而不是删掉 |

`tools\` 里的四个脚本用于比对两次构建的产物（`compare-binary` / `compare-pe` /
`diff-detail` / `compare-logs`），是判断"重新编译出来的二进制是否等价"的工具。

## 素材与版权

**本仓库不包含任何视频、音频或图片素材。** 视频由使用者自行提供，
必须是 H.264 / MP4（原因见「需求」）。

演示用的那段视频是第三方影视作品，**不在开源范围之内，也不应被随手转发**。
仓库名里的 "Shinjuku Battle" 只是我用它做验证留下的痕迹，不代表该素材以任何形式
随本项目分发。程序本身与视频内容无关。

## 开源协议

[GPL-3.0](LICENSE)，全文见 `LICENSE`。

```
Copyright (C) 2026 Elysia-laoda

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.
```

选择 GPL-3.0 而非宽松协议，是因为这个项目提供的是**能接近用户明文密码的组件**：
任何人都应当能拿到源码自行核对、自行编译，且衍生物必须继续开放源码。

## 来源

架构来自对第三方项目 `shittim-logon 1.2.1` 的研究，**未包含它的任何代码或资源**，
所取用者均为架构层面，详见 `NOTICE.txt`。其中两条关键事实（已登录锁屏与登录界面
是两种不同情形；登录会话的音频在用户会话建立前到不了扬声器）来自它的文档与二进制 ——
那是在实测无法定论之后才去读的，这一点也记在 `NOTICE.txt` 里。
