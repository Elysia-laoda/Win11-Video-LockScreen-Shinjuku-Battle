# LogonVideo 1.2

把 Windows 11 登录界面的背景换成一段视频。

不同场景能拿到的东西不一样，这是实测结果，不是设计目标：

| 场景 | 视频 | 声音 |
|---|---|---|
| 开机 · 未登录的登录界面 | ✅ | ❌ 环境不允许，见「已知限制」 |
| 已登录后按 `Win+L` 的锁屏 | ✅ | ✅ |
| 登录后的桌面 | ✅ | ✅ |

渲染、音频、以及登录界面上"让开与恢复"的行为都在虚拟机里实测过。

---

## 1.1 相对 1.0 的变化

**播放列表。** `--file` 可以给多个；登记在 `HKLM\SOFTWARE\LogonVideo\VideoPaths`
（`REG_MULTI_SZ`）里的每个文件播一遍，播完最后一个**交还画面**，而不是无限循环。
`PlayOrder` 为 `random`（默认）或 `listed`；随机顺序在启动时洗牌一次并写进日志，
以便事后核对当天放的是哪一支。只有一个文件时保持原来的循环行为。

**应急停用不再是一次性的。** `Ctrl+Alt+F11` 现在把场景**停放 15 分钟**
（`HoldMinutes` 可改，1-1440 分钟），到点自动恢复。1.0 里它写的是永久标志
`Disabled = 1`：一次误触、或一次测试期间的停用，会让场景在此后每次开机、每次锁屏
都不再出现，而唯一的线索只是日志里的一行。需要永久关闭时用
`scripts\config.cmd disable` —— 那是唯一会写这个标志的路径。

**一个命令行配置入口。** `scripts\config.cmd`：

| 命令 | 作用 |
|---|---|
| `config.cmd status` | 注册状态、两个开关、播放列表逐项是否存在、正在运行的进程、日志尾巴 |
| `config.cmd enable` / `disable` | 永久开关（管理员） |
| `config.cmd hold [分钟]` | 手动停放一段时间（管理员） |
| `config.cmd videos <文件夹或文件>` | 把该目录下的 `.mp4`/`.m4v`/`.mov` 登记成播放列表（管理员） |
| `config.cmd order random\|listed` | 播放顺序（管理员） |
| `config.cmd exit-when-done 0\|1` | 播完是否交还画面（管理员） |
| `config.cmd still [毫秒]` | 从视频里烘一张静帧并设为锁屏界面图片（管理员） |
| `config.cmd still-clear` | 撤回上面的改动（管理员） |
| `config.cmd logs [文件]` | 把状态、屏幕、媒体与日志汇总成一个文件 |

**锁屏界面图片跟上。** 场景合成之前、以及场景离开之后，屏幕上是 Windows 自己的
锁屏图；两者不是同一张图时，切换看得出来。`config.cmd still` 用与实时画面**同一个
取景函数**把视频里的一帧烘成整屏 JPEG，再写 `PersonalizationCSP` 把它设为锁屏图片。
默认从 6 个位置里挑最亮、颜色最多的一帧，因为视频第一帧常常是淡入的黑场。
`config.cmd still-clear` 还原成改动前的设置。

**启动路径更结实。** 提供程序在拉起场景前核对 overlay 是否存在、视频文件是否真的在
（缺的那一项会在日志里点名，而不是静默少播一支）；场景在启动后 20 秒内异常退出时
最多重拉 3 次、每次间隔 5 秒并逐次记日志，而三种**有意**的退出（LogonUI 消失、
播放列表播完、应急停放）不会触发重拉。

**日志改成 UTF-8（带 BOM）。** 1.0 的日志是 UTF-16LE 且没有 BOM，`Get-Content`、
`Select-String`、`grep`、记事本读出来都是错位的一串；现在直接可读。

**新选项。** `--order random|listed`、`--exit-when-done`、`--loop`、
`--extract-still <bmp>`（烘静帧后退出，不建窗口、不建 D3D 设备）、`--still-scan`、
`--still-size WxH`。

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

1. 把整个包解压到目标机器上（`install.cmd` 会在 `scripts\` 旁边、
   以及 `..\bin\x64\` 两处找二进制）
2. 准备视频：**H.264 的 MP4**（见「需求」）。一个文件时放到
   `C:\ProgramData\LogonVideo\video.mp4`；要按播放列表放，把一个或多个文件
   放进 `C:\ProgramData\LogonVideo\videos\`，然后
   `scripts\config.cmd videos C:\ProgramData\LogonVideo\videos` 登记
3. **以管理员身份**运行 `scripts\install.cmd`（它同时会清掉两个停用开关、
   核对媒体并打印武装状态）
4. 锁定屏幕（`Win+L`）或重启，即应看到视频

任何时刻用 `scripts\config.cmd status` 看：注册状态、两个开关、播放列表逐项是否
存在、正在运行的进程，以及日志尾巴。

卸载：管理员运行 `scripts\uninstall.cmd`。若 DLL 仍被 LogonUI 占用，
脚本会把它登记为下次开机删除 —— **卸载后需要重启一次**。

## 应急停用

| 手段 | 作用范围 | 依赖登录界面可用？ |
|---|---|---|
| 登录界面按 `Ctrl+Alt+F11` | 立即移开，并**停放 15 分钟**（`HoldMinutes` 可改），到点自恢复 | 是 |
| `config.cmd hold N`（管理员） | 停放 N 分钟，到点自恢复 | **否** |
| `config.cmd disable`（管理员） | 永久关闭，直到 `config.cmd enable` | **否** |
| `scripts\guest-stop-overlay.cmd`（经 vmrun） | 置永久标志 + 杀进程 | **否** |
| 管理员运行 `uninstall.cmd` | 彻底移除 | **否** |
| 什么都不做 | 播放列表播完即交还画面 | 否 |

`Ctrl+Alt+F11` 与永久关闭是**两件不同的事**：前者是“现在别挡着我”，后者是“以后都不要”。
1.0 把两者合成一个永久标志，于是登录界面上的一次误触、或测试期间的一次停用，会让
场景在此后每次开机与每次锁屏都不再出现。停放的到期时间写在
`HKLM\SOFTWARE\LogonVideo\HoldUntil`（Unix 秒），`config.cmd status` 会把它翻成
剩余分钟与到期时刻。

交还画面这一侧仍是硬兜底、与输入检测无关：播放列表模式下是「所有条目时长之和 + 60 秒」，
循环模式下是「条目时长 × 2」；换视频后自动跟随。

## 需求

- Windows 11（家庭版与专业版行为一致）
- 视频必须是 **H.264 / MP4**。这是 Media Foundation 系统级提供的编解码器，
  因此也是登录上下文里唯一可靠可用的。HEVC / MKV / AV1 依赖按用户安装的
  Store 扩展包，在登录上下文里**看不见**。
- 视频放置路径：`C:\ProgramData\LogonVideo\video.mp4`
  （也可用注册表 `HKLM\SOFTWARE\LogonVideo\VideoPath` 指定别处）

---

## 更换视频与配置项

全部设置在 `HKLM\SOFTWARE\LogonVideo`（`config.cmd` 会替你写）：

| 值 | 类型 | 作用 |
|---|---|---|
| `VideoPaths` | `REG_MULTI_SZ` | 播放列表，逐项一个文件 |
| `VideoPath` | `REG_SZ` | 单个视频（没有 `VideoPaths` 时使用） |
| `PlayOrder` | `REG_SZ` | `random`（默认）或 `listed` |
| `ExitWhenDone` | `REG_DWORD` | 1 = 播完列表交还画面；0 = 循环。缺省：多条目为 1，单条目为 0 |
| `Monitor` | `REG_DWORD` | 铺在哪块屏（0 = 主屏；>0 = 第 N 块，不存在则回落主屏） |
| `Disabled` | `REG_DWORD` | 永久关闭；只有 `config.cmd disable` 会写它 |
| `HoldUntil` | `REG_QWORD` | 应急停放的到期时刻（Unix 秒）；到点自动恢复 |
| `HoldMinutes` | `REG_DWORD` | 停放的默认时长，缺省 15 |
| `TestSound` | `REG_DWORD` | 诊断：同时用 winmm 播一段系统提示音 |

提供程序在每次 `SetUsageScenario` 时重读列表，所以**换视频、改顺序、改列表，下次锁屏即生效**
（不必重装、不必重启）。只改 `HoldMinutes` 之外的计时类选项同理。

---

## 日志

`C:\ProgramData\LogonVideo\logs\provider.log` 与 `overlay.log`，UTF-8（带 BOM），
一行一次事件，含 pid / tid / 会话号。要一份汇总（含屏幕、媒体清单、状态）用
`config.cmd logs`，它把结果写成一个文件。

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

**播放列表与常驻（2026-10-11，虚拟机实测）**

```
provider: SetUsageScenario scenario=CPUS_LOGON desktop=Winlogon
provider: launching 2 entries: order=random exitWhenDone=1
provider: launched overlay pid=3616
overlay : playlist: 2 entries, order=random, exitWhenDone=1, total 477717 ms:
          ...\b-shinjuku.mp4 -> ...\a-kuxia.mp4      <- 随机顺序，事后可核对
overlay : playlist finished: 2 entries played; handing the screen back
overlay : run end: decoded=1322 presented=1321 presentFailures=0 exit=playlist-complete
```

开机后自动出现、两支各播一遍、播完自己退出并把画面交还 —— 上面几行出自同一轮日志。
在已登录会话里按 `Win+L` 同样出画（`CPUS_UNLOCK_WORKSTATION` 路径）；
`config.cmd still` 烘的那一帧在场景接管之前显示，两者是同一张图。

**应急停放（同一批实测）**

```
overlay : input: scene hidden ... keys=0x11,0xA2 chord=[ctrl=1 alt=0 f11=0]
overlay : EMERGENCY STOP: Ctrl+Alt+F11 seen; parking the scene and handing back
overlay : emergency stop: scene parked for 15 minutes (HoldUntil=1791712077)
provider: not launching: parked by the emergency stop until 1791712077 ...
          （重启后仍停在停放状态，Disabled 始终为 0）
```

停放期间不启动；到期或被 `config.cmd enable` 清除后恢复 —— 两条路径都实测过。

---

**音频子系统 v2（2026-11-19，移植自 AnimeLogon）**

先是一句纠正：1.0 时期“登录界面不可能出声”的结论**不完整**。参考项目
（`github.com/helloyork/AnimeLogon`，MPL-2.0）v1.0.0 的 `overlay/src/audio.*` 写明——
**认证前 Windows 只放行 `AudioCategory_SoundEffects` 这一类音频**。1.1 之前本项目用的是
`CreateMasteringVoice` 的默认类别（`GameEffects`），所以采样被引擎吃掉、到不了设备。

移植进 1.2 的四条（细节见各文件的注释）：

| 来源 | 内容 |
|---|---|
| `audio.*` | 主音声改为 `AudioCategory_SoundEffects`；结尾淡入淡出用同一套音量斜坡 |
| `audio.cpp` | 登录界面没有控制台用户时，用“上次登录时记下的输出设备”（`%ProgramData%\LogonVideo\audio-device`）；有人登录时顺手刷新它 |
| `soundyield.h` | 别的程序在出声时本音轨让位（设备电平 > −60 dBFS 即让位，安静 3 秒后回来）；淡入淡出用同一条 0.05/帧 的音量斜坡 |；本程序没有环回监听者，所以不需要它那套“回声会话”识别 |
| `soundloop.h` | 循环按视频长度对齐而不是按文件长度（本项目每轮会 flush+seek，漂移不累积，故只记录未实现） |
| `audio.h`（v1.2.0） | 输出设备断开后自动接回：看门狗发现采样不再前进即重开输出，每 2 秒重试；重开后丢弃落后于画面的音频，从当前画面位置接上 |

**用独立探针量出来的（`D:\dshproject\logonvideo\audiotest`，与产品代码无关）**：

| 状态 | 类别 | 设备电平（`IAudioMeterInformation`） |
|---|---|---|
| 已登录的锁屏 | `game` | **0.3662** |
| 已登录的锁屏 | `sound` | **0.5925** |
| 无人登录的冷登录界面 | `sound` | **0.3662**（设备在渲染） |

**2026-12-09 的结论（先错后对，值得记下来）**：这条音频设计的第一版实现里，主音声在启动时被
设成 0 之后就**再没有淡入**——`Pump()` 里漏了音量斜坡。于是 v1.2 起整个场景一直在“静音播放”：
引擎照吃采样、设备照渲染、日志照写 `audio: playing`，只有扬声器没有声音。同一天还有第二个干扰：
VM 的音频被 VMware 送进了 **ToDesk 虚拟音频**端点（`ALC885 Error in software mixer` 也出现过），
宿主扬声器上自然一直测不到。

两处都修正后的实测（宿主内置 Realtek 扬声器，VMware 声卡指定为该设备）：

| 状态 | 宿主环回 |
|---|---|
| 已登录的锁屏 | peak **0.43668** / RMS −24.4 dBFS（peak −7.2 dBFS） |
| **无人登录的冷登录界面** | peak **0.98509** / RMS **−7.66 dBFS**（peak −0.13 dBFS），连续 25 s 复测 RMS −7.19 dBFS |
| 宿主播 440 Hz（测量链自检） | peak 0.36624 / RMS −13.5 dBFS |

也就是说：**认证前的登录界面确实能出声**，前提是三个条件同时成立——`AudioCategory_SoundEffects`、
音量真的抬起来（斜坡）、以及 VM 的音频确实被送到扬声器。前两条是本项目的代码，第三条是运行环境。
这三次否定的经历本身也说明：**“设备在渲染”和“听得见”是两件事**，必须用外部环回量。


**设备断开/接回（2026-12-09 实测）**：在冷登录界面运行时停掉 guest 的音频服务，日志给出

```
audio: the output stopped consuming samples (played=3142126); reopening it
audio endpoint: no default render endpoint hr=0x80070490        (每 2 秒重试)
audio: output reopened on '扬声器 (High Definition Audio Device)'; the track resumes at the picture
audio: caught up with the picture at 84404 ms
```

重开输出、丢弃落后音频、从当前画面位置接上——三条都在日志里。

---

## 已知限制

- **登录界面（认证前）不会有声音，这是环境边界。** 实测：在登录界面同时用
  两条完全不同的通路播放 —— winmm 的 `PlaySound` 播 `Alarm01.wav`（循环、
  音量大）与 XAudio2 播视频音轨。两条都成功打开设备
  （`PlaySound -> 1`，端点 `volume=1.00 muted=0`，`audioSamplesPlayed` 按实时递增），
  **两条都听不见**；而两条**都在登录那一刻响约一秒**。两条独立通路同时被压制，
  只能是环境因素：登录会话里进程的音频要到用户会话建立后才被路由到扬声器。
  Windows 自己在登录时响的那一声，正是同一个开关合上的时刻。
  因此**声音只在有已认证会话时出现**。

  默认类别（GameEffects）在有会话时出声、认证前不出声；`AudioCategory_SoundEffects` 认证前也
  能出声——**2026-12-09 已在无人登录的冷登录界面实测到 peak 0.98509 / RMS −7.66 dBFS**。
  但这条结论成立有两个附加条件：主音声的音量必须真的抬起来（斜坡），且虚拟机的音频要确实
  送到扬声器（VMware 声卡指定、避开虚拟音频端点）。2026-10-11 用宿主 WASAPI
  环回复测过这条：认证前的登录界面在宿主混音器上是**数字静音**（四个回环设备
  peak 0.0 / -180 dBFS，而 guest 内采样数照涨）；同一份代码在已登录的锁屏上是
  peak 0.985 / RMS -7.4 dBFS。

  2026-11-19 出现的“登录界面竟然出声”**不是突破**：那台机器开着 **ARSO（自动重新
  登录）**——Windows 更新重启后，`AutoLogonSID` 被写下，之后每次开机都在十几秒内
  自动登录 `lab` 并立刻锁屏（安全日志里每次开机后 10-20 秒都有一次类型 2 登录、
  Winlogon 立刻发 Lock 通知）。屏幕上看到的是登录界面，背后其实已经有已认证会话，
  所以声音通了。关掉 ARSO（`DisableAutomaticRestartSignOn = 1`）就回到静音的纯登录
  界面；留着它，开机画面就是“有声锁屏”。

  顺带一条实用判据：`HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon`
  下的 `AutoLogonSID` 有值、而 `AutoAdminLogon` 为空，就是 ARSO 已武装的样子。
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
build\build.cmd
```

产出 `build\out\overlay.exe` 与 `build\out\LogonVideoProvider.dll`。
需要 Visual Studio 的 C++ 工具集（脚本用 `vswhere` 自动定位），x64。

构建脚本会打印两个二进制的导入表与导出表 —— 导入表**不应出现 vcruntime / msvcp**，
导出表应包含未修饰的 `DllGetClassObject` 与 `DllCanUnloadNow`。
这两项是每次构建的自动核对，不是一次性的检查。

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

**为什么应急停用是限时的、而永久关闭是另一条路径。** 停机开关一旦只能由人再打开，
它就会在最需要它自动恢复的场合失效：测试期间的一次停用、或登录界面上的一次误触，
此后每次开机都不再出画，而唯一的痕迹是日志里的一行。所以按钮停放 15 分钟自动回来，
永久关闭留给 `config.cmd disable`（要管理员、要打一条命令、`status` 里一眼看得见）。

**为什么静帧由场景自己烘、而不是截屏。** 锁屏图片与实时画面必须是同一张图，
而这要求两者用同一个取景函数 —— 一个 3:2 屏与 16:9 源的裁切方式不同，
独立缩放的渲染器只在一个宽高比上对得上。所以 `--extract-still` 走的是与实时路径同一个
`FitScale`，它是同一台“相机”的第二个渲染器，不是截图。

**为什么启动前要核对、失败后要重拉。** 一个不能出画的场景与一个正常结束的场景，
在系统看来都是“进程没了”；不核对文件、也不区分退出原因的启动器，只能把这两种情况
都归到“静默地什么都不发生”。现在缺文件会点名，异常早退会重拉（最多 3 次、逐次记日志），
而三种有意的退出不触发重拉。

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

**一个“停用”标志把功能永久摁死了。** 1.0 的 `Ctrl+Alt+F11` 写的是永久标志，
而没有任何路径会把它清掉；部署之后场景再也没自动出现过，日志里只有一行
`overlay launch suppressed: Disabled flag is set`。教训不是“别写标志”，而是**任何只能由人
再打开的开关，都要在状态查询里一眼看得见、并且有一条不依赖登录界面的恢复路径**。

**Windows 子系统的进程，PowerShell 的 `&` 不等它、也不设 `$LASTEXITCODE`。**
静帧脚本第一版用 `& overlay.exe`，于是“执行失败”与“还没跑完”在脚本眼里一模一样：
`$LASTEXITCODE` 是上一条命令留下的，产物还没落盘就已被判定为失败。改用
`Start-Process -Wait -PassThru` 才有真正的退出码。

**会话 0 里的“显示器”是 1024×768。** 通过 WinRM 跑静帧时进程不在交互会话里，
`GetSystemMetrics(SM_CXSCREEN)` 与枚举显示器给出的都是占位值，烘出来的锁屏图尺寸全错。
尺寸要么由调用方给（`--still-size`），要么就得在交互会话里取。

**视频第一帧常常是黑场。** 第一次烘出来的静帧是 46 KB 的纯黑加一个水印，
当锁屏图毫无用处。取样 6 个位置、按亮度与彩度选一帧之后是 229 KB 的正常画面；
“选最好的一帧”比“给一个默认 seek”省掉的正是这种默认值撞上黑场的时刻。

**vncdotool 的键名区分大小写，而且只有一份固定的 77 个名字。** `Return`、`BackSpace`、
`F11` 都会以 `ord() expected a character, but string of length N found` 失败 —— 
`return`、`bsp`、`f11` 才对（`python -c "from vncdotool import keys; print(sorted(keys.KEYMAP))"`
是唯一可靠的清单）。另外整把组合键在几毫秒内送达时，45 毫秒一帧的轮询可能一次都没
同时看到三个键；判定改成“按下或刚刚按过”，注入与手按就都能命中。

---

## 目录

```
README.md              本文
NOTICE.txt             第三方与来源说明（含对先例的出处声明）
bin\x64\               预编译二进制（未签名）
  overlay.exe            场景渲染进程
  LogonVideoProvider.dll 凭据提供程序
build\build.cmd        构建脚本（含导入/导出表自动核对）
src\common\            共享日志
src\provider\          凭据提供程序
src\overlay\           场景进程：D3D11 + DirectComposition + Media Foundation
scripts\               安装、卸载、应急停用、配置入口、以及验证用的探测脚本
  config.cmd / config.ps1  状态、永久开关、停放、播放列表、静帧、日志汇总
```

## 验证脚本

`scripts\` 里的 `guest-*.cmd` 是虚拟机验证用的探针，交付包里一并保留，
因为「已实测结果」那一节的每个数字都是它们量出来的：

| 脚本 | 用途 |
|---|---|
| `install.cmd` / `uninstall.cmd` | 安装 / 卸载（含二进制落位、武装、媒体核对、回滚与残留检查） |
| `config.cmd` | 状态查询与全部设置：永久开关、停放、播放列表、顺序、静帧、日志汇总 |
| `guest-probe.cmd` | 环境基线：身份、进程、注册状态、锁屏配置、ARSO |
| `guest-stop-overlay.cmd` | **应急停用**：置抑制标志 + 杀进程（不依赖登录界面） |
| `guest-lock.cmd` | 锁定控制台以触发登录界面 |
| `guest-capture.cmd` / `.ps1` | 截图并算像素统计（证明像素真的上屏） |
| `guest-audio-probe.cmd` | 音频端点与设备状态 |
| `guest-set-testsound.cmd` | 开关 winmm 诊断音（加 `off` 关闭） |
| `guest-inject.cmd` / `.ps1` | **默认失效**：注入合成输入。开着会在实验中途杀掉被测场景，所以留在盘上并注明原因，而不是删掉 |

## 来源

架构来自对第三方项目 `shittim-logon 1.2.1` 的研究，**未包含它的任何代码或资源**，
所取用者均为架构层面，详见 `NOTICE.txt`。其中两条关键事实（已登录锁屏与登录界面
是两种不同情形；登录会话的音频在用户会话建立前到不了扬声器）来自它的文档与二进制 ——
那是在实测无法定论之后才去读的，这一点也记在 `NOTICE.txt` 里。

1.1 又研究了它 2026 年的发行版 `shittim-logon 1.6.0`：读的是发行版随包的 `README.txt`
与授权文件，以及它公开的源码仓库 `github.com/helloyork/shittim-logon`（MIT）。
该仓库的说明给出两条对本项目有价值的结论：**锁屏界面图片要与实时画面同源**
（否则两者之间的切换看得出来），以及**在那张桌面上绘制与输入无法分离**（本项目用的是
“有输入就让开、安静后回来”，而不是在窗口区域上挖洞）。1.1 的静帧功能是前一条的落地，
取自概念而不取自代码；后一条记在这里，是为了说明为什么这里不做点穿透。
