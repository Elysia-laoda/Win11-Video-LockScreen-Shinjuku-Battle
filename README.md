# LogonVideo 1.0 · Windows 11 登录界面视频锁屏

**简体中文** | [English](README.en.md)

把 Windows 11 登录界面的背景换成一段视频。

> **关于仓库名**：`Win11-Video-LockScreen-Shinjuku-Battle` 里的 "Shinjuku Battle"
> 指开发时用于验证的演示视频，程序本身与视频内容无关，任何 H.264 的 MP4 都可以。
> **本仓库不含任何视频素材**，见「素材与版权」。

## 功能概览

| 场景 | 视频 | 声音 |
|---|---|---|
| 开机 · 未登录的登录界面 | ✅ | ❌ 环境限制，见「已知限制」 |
| 已登录后按 `Win+L` 的锁屏 | ✅ | ✅ |
| 登录后的桌面 | ✅ | ✅ |

渲染、音频、登录界面上「让开与恢复」的行为均在虚拟机中实测，数据见「实测结果」。

---

## ⚠️ 安全提示

**本组件未签名。它属于凭据提供程序，加载在登录界面进程内 —— 这是 Windows 上
权限最高的一类组件，理论上可以接触用户输入的明文密码。**

`bin\x64\` 中的两个二进制**未签名、无版本信息、无法验证作者身份**。因此本仓库
附带完整源码：**可自行阅读、自行编译是唯一的缓解手段**，`build\build.cmd`
一条命令即可重建两个二进制。

**不打算读代码，就不应安装。**

代码层面可复核的约束：

- 提供程序**枚举 0 个凭据**，不读写密码、不接收键盘输入。它唯一的职责是被
  LogonUI 加载，从而让子进程继承登录桌面。
- **无第三方依赖**：静态链接 CRT，导入表只含 Windows 系统 DLL（清单见 `NOTICE.txt`）。
- **无网络访问**：两个二进制中都没有 URL、遥测或回连。
- **应急停用**：登录界面按 `Ctrl+Alt+F11`，禁用标志**持久化**，重启不复原。
- **不依赖登录界面的撤销通道**：`scripts\guest-stop-overlay.cmd` 经 vmrun 执行，
  即使登录界面被覆盖或失去响应也能执行。

## 需求

- Windows 11（家庭版与专业版行为一致）
- 视频必须是 **H.264 / MP4**。这是 Media Foundation 系统级提供的编解码器，
  也是登录上下文中唯一可靠可用的。HEVC / MKV / AV1 依赖按用户安装的
  Store 扩展包，在登录上下文中不可见。

## 安装

二进制必须位于**非普通用户可写**的目录（登录路径上任何可被替换的文件都等价于
SYSTEM 代码执行），安装脚本使用 `C:\Program Files\`。

1. 将 `bin\x64\` 与 `scripts\` 复制到目标机器
2. 准备视频（见「更换视频」），放到 `C:\ProgramData\LogonVideo\video.mp4`
3. 进入 `scripts\`，**以管理员身份**运行 `install.cmd`
4. 锁定屏幕（`Win+L`）或重启

## 更换视频

视频路径在**每次锁定**时由提供程序读取，因此更换视频**无需重装、无需重启**：
下一次锁定（或开机进入登录界面）即生效。已在屏幕上的场景会继续播放旧文件，
直到它自己退出。

**方式一：替换默认位置的视频**（需管理员权限，`C:\ProgramData\LogonVideo\`
由安装流程创建，普通用户无权写入）

```
copy /y D:\clips\myvideo.mp4 "C:\ProgramData\LogonVideo\video.mp4"
```

**方式二：指定其它路径**，注册表值优先级高于默认位置

```
reg add "HKLM\SOFTWARE\LogonVideo" /v VideoPath /t REG_SZ /d "D:\clips\myvideo.mp4" /f
```

恢复使用默认位置：

```
reg delete "HKLM\SOFTWARE\LogonVideo" /v VideoPath /f
```

**换视频后自动跟随的项**

| 项目 | 是否自动跟随 |
|---|---|
| 硬兜底交还时间 | 自动，等于 `2 × 视频时长` |
| 画面缩放与黑边 | 自动，按视频宽高比适配屏幕 |
| 目标显示器 | 否，由启动参数 `--monitor` 决定，默认第 1 块屏 |

**注意事项**

- 视频位于登录路径上，会被登录上下文中的 Media Foundation 解码，因此该文件及其
  目录应保持**仅管理员可写**。
- 视频没有可读取的时长时，硬兜底不生效，此时唯一退出方式是输入检测；换源后可在
  `overlay.log` 中确认 `media duration ... ms; handback window ... ms`。
- 高码率或高分辨率会增加每帧上传量（解码走系统内存软解），必要时先转码为
  720p 附近的 H.264。
- 转码示例（需本机有 ffmpeg）：

  ```
  ffmpeg -i input.mkv -c:v libx264 -profile:v high -pix_fmt yuv420p -crf 20 ^
         -c:a aac -b:a 128k -movflags +faststart myvideo.mp4
  ```

## 配置项

全部位于 `HKLM\SOFTWARE\LogonVideo`（写入需管理员权限）。

| 值 | 类型 | 作用 |
|---|---|---|
| `VideoPath` | `REG_SZ` | 视频的完整路径。不存在时使用 `%ProgramData%\LogonVideo\video.mp4` |
| `Disabled` | `REG_DWORD` | 非 0 时提供程序拒绝启动场景。由 `Ctrl+Alt+F11` 写入，`install.cmd` 会清除 |
| `TestSound` | `REG_DWORD` | 非 0 时场景额外用 winmm 播放一个 Windows 自带 `.wav`，用于区分「音频通路故障」与「该环境本就无声」，属诊断用途 |

## 应急停用与卸载

| 手段 | 作用范围 | 依赖登录界面可用 |
|---|---|---|
| 登录界面按 `Ctrl+Alt+F11` | 停用并持久化，重启不复原 | 是 |
| `scripts\guest-stop-overlay.cmd`（经 vmrun） | 置抑制标志并结束进程 | **否** |
| 管理员运行 `scripts\uninstall.cmd` | 完全移除 | **否** |
| 不做任何操作 | 硬兜底：`2 × 视频时长` 后自动交还画面 | 否 |

最后一项与输入检测无关，是独立于其余逻辑的兜底：无论如何画面都会自行交还。

`Ctrl+Alt+F11` 写入 `HKLM\SOFTWARE\LogonVideo\Disabled = 1`，在登录界面被覆盖、
鼠标键盘均无响应时同样有效。**重新运行 `install.cmd` 会清除该标志**，避免一次
停用导致后续安装静默无效。

卸载时若 DLL 仍被 LogonUI 占用，脚本会将其登记为下次开机删除，**因此卸载后
需要重启一次**。

## 日志

两个进程均写入 `C:\ProgramData\LogonVideo\logs\`：

| 文件 | 内容 |
|---|---|
| `provider.log` | 提供程序被加载、`SetUsageScenario`、场景启动或被拒绝 |
| `overlay.log` | 解码与呈现帧数、音频采样数、媒体时长、退出原因 |

排查时使用 `grep` 而非 `tail`：残留进程的 `presented N frames` 会刷屏，把关键
行挤出 `tail` 的窗口。

## 从零构建

```
git clone https://github.com/Elysia-laoda/Win11-Video-LockScreen-Shinjuku-Battle.git
cd Win11-Video-LockScreen-Shinjuku-Battle
build\build.cmd
```

产出 `build\out\overlay.exe` 与 `build\out\LogonVideoProvider.dll`。需要 Visual
Studio 的 C++ 工具集（脚本用 `vswhere` 定位），x64。

构建脚本会打印两个二进制的导入表与导出表，作为每次构建的自动核对：导入表
**不应出现 vcruntime / msvcp**，导出表应包含未修饰的 `DllGetClassObject` 与
`DllCanUnloadNow`。

`bin\x64\` 是同一份代码的预编译产物，供不便安装 Visual Studio 的使用者直接使用；
重建产物可与其逐字节比对，以确认发布的二进制确实由该源码编译而来。

## 设计说明

**选择凭据提供程序而非屏保。** 登录界面运行在 winlogon 的安全桌面上，普通进程
无法访问。凭据提供程序被加载进 LogonUI 进程，而 LogonUI 就在该桌面上，因此它
启动的子进程天然继承登录桌面。屏保不具备这一条件：其配置按用户作用域生效，且
登录界面不启用 Direct3D（实测：将系统自带的 `ssText3d.scr` 设为登录屏保会直接
报 "Direct3D 9.0 is needed"，而同一屏保在已登录状态下正常）。这也是必须由
提供程序而非计划任务启动场景进程的原因。

**场景独立成进程。** 提供程序在 LogonUI 布局中只占据一小块，无法覆盖整屏；
同时 DLL 位于登录流程的必经路径上，应尽可能少做事。

**使用 DirectComposition。** 登录界面由 DWM 合成，交给 DComp 的交换链走与普通
窗口相同的合成路径，无需驱动层面的特殊处理。

**使用软解而非 DXVA。** 硬件解码在已登录桌面与登录桌面之间可能行为不同，而
系统内存解码在两者中一致。720p / 22.5fps 下每帧上传约 3.7 MB，不值得为此引入
不确定性。

**静态链接 CRT。** 动态链接会给必须加载进登录界面的 DLL 增加 `vcruntime140.dll`
依赖，而登录上下文中不保证存在该运行时。

**输入检测使用 `GetAsyncKeyState` 而非 `GetLastInputInfo`。** 后者只提供单一的
「最后输入时刻」，无法区分鼠标移动与按键；而锁屏需要长时间静止展示，鼠标被碰
即结束是不可接受的。逐键扫描（`0x01`–`0xFE`，含鼠标键）后，纯鼠标移动没有虚拟
键码，从构造上被排除。

**输入时隐藏而非退出。** 退出会使场景在被注视时失效（有注视就有输入，视频只能
存活一两秒）。当前行为是隐藏画面，安静 3 秒后自动恢复。

**以父进程句柄判断场景是否该在场。** 不使用 `OpenInputDesktop` 的桌面名比对：
按 `Win+L` 时被显示的桌面在切换瞬间仍是用户会话的 `Default`，而场景位于
`Winlogon`，桌面名比对会把正常切换误判为「不应在场」。现由提供程序将自己的
PID 传给场景，场景以线程 `WaitForSingleObject` 监听父进程句柄，父进程
（LogonUI）退出即退出，无轮询、无判断分支。

## 实现要点

- `CopyResource` 要求源与目标尺寸完全一致，且尺寸不匹配时静默失败，而 `Present1`
  仍返回成功。因此交换链按视频尺寸创建，缩放交由 DComp 变换矩阵完成。
  **帧计数上升不代表像素已上屏**，验证需依赖抓屏像素统计。
- 音频队列深度必须在 `OnBufferEnd` 中递减，否则深度只增不减，达到阈值后不再
  读取新数据。判断音频是否真的在播放应看 `SamplesPlayed`（设备实际消费的采样数），
  而不是已提交包数。
- 场景进程的存活期必须与其「是否该在场」对齐，实例互斥锁由场景自身持有
  （寿命等于场景寿命），提供程序仅以 `OpenMutex` 做非占有式检查。
- `.def` 文件的注释使用 `;`，`//` 会产生 LNK4017 并被忽略。

## 已知限制

- **登录界面（认证前）没有声音，这是环境限制。** 实测中在登录界面同时使用两条
  独立通路播放：winmm 的 `PlaySound` 循环播放 `Alarm01.wav`（系统提示音，音量
  较大）与 XAudio2 播放视频音轨。两条通路都成功打开设备（`PlaySound -> 1`，
  端点 `volume=1.00 muted=0`，`audioSamplesPlayed` 按实时递增），且都听不见；
  两者都在登录瞬间响约一秒。两条独立通路被同时抑制，指向环境因素：登录会话中
  进程的音频要到用户会话建立后才被路由到扬声器。因此**声音只在已登录后的锁屏
  上可用**。
- **多显示器未实现。** 场景只铺在选定的一块屏上，其余屏幕保持 Windows 原样。
- **重启后可能先出现 Windows 聚焦锁屏**（随机风景与资讯）。原因是 Windows 的
  「重启后自动登录并锁定」（ARSO）默认开启：重启后先自动登录再锁定会话，于是
  面对的是 `LockApp` 锁屏而非登录界面。如需直接进入登录界面，可设置
  `HKLM\SOFTWARE\Policies\System\DisableAutomaticRestartSignOn = 1`。
- **音画同步未量化。** 机制上存在两处隐患：画面由系统计时器配速、声音由声卡
  自身时钟播放（两个独立时钟）；启动时先灌入约 900 ms 音频，第一帧才出现
  （固定初始偏置）。实测观感同步，但未测出偏移曲线，因此无法判断是固定偏置
  还是持续漂移。

## 实测结果

以下为虚拟机实测数据，非推断。

**渲染**（1280×720 视频，2560×1600 屏幕）

```
D3D11 device ok featureLevel=0xB000 warp=0        ← 硬件 D3D11，未降级到 WARP
visual transform scale=2.0000 offset=0.0,80.0     ← 16:9 视频在 16:10 屏上居中，上下各留 80px
run end: decoded=683 presented=683 presentFailures=0
```

缩放计算正确：1280 → 2560 为 2 倍。

**音频**（已登录桌面，35 秒运行）

```
audio: playing 2ch 44100Hz 16bit
audioSamplesPlayed=1553644   → 1553644 / 44100 = 35.2 秒
```

35 秒运行中音频播放 35.2 秒，实时且无欠载。`SamplesPlayed` 按帧计数
（40 个包 × 1024 采样 = 40960，与早期读数一致）。

**凭据提供程序**（登录界面日志）

```
SetUsageScenario scenario=CPUS_LOGON desktop=Winlogon
SetUserArray users=1
GetCredentialCount -> 0 (provider is idle by design)
```

提供程序确实被 LogonUI 加载；返回 0 个凭据后 LogonUI 正常继续；安装后密码登录
照常工作。`desktop=Winlogon` 是关键信息，它决定了子进程应继承哪个桌面。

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
scripts\               安装、卸载、应急停用、验证用探测脚本
tools\                 二进制逐字节 / 逐节比对脚本
```

## 验证脚本

`scripts\` 中的 `guest-*.cmd` 是虚拟机验证用的探针，随仓库保留 ——「实测结果」
一节的每个数字都由它们产生：

| 脚本 | 用途 |
|---|---|
| `install.cmd` / `uninstall.cmd` | 安装 / 卸载（含回滚与残留检查） |
| `guest-probe.cmd` | 环境基线：身份、进程、注册状态、锁屏配置、ARSO |
| `guest-stop-overlay.cmd` | **应急停用**：置抑制标志并结束进程（不依赖登录界面） |
| `guest-lock.cmd` | 锁定控制台以触发登录界面 |
| `guest-capture.cmd` / `.ps1` | 截图并计算像素统计（证明像素确实上屏） |
| `guest-audio-probe.cmd` | 音频端点与设备状态 |
| `guest-set-testsound.cmd` | 开关 winmm 诊断音（追加 `off` 关闭） |
| `guest-inject.cmd` / `.ps1` | **默认失效**：注入合成输入。启用会在实验中途结束被测场景，因此保留在磁盘上并注明原因 |

所有 guest 脚本均为零参数 `.cmd` 包装：通过 vmrun 传递带参数的 `.exe` 或
`-interactive` 开关均不可靠（报文件不存在或退出码非零且无输出）。另外，Windows
账户锁定策略会被 VGAuth 报成 `Invalid user name or password for the guest OS`，
与密码错误无法区分，判据是 `net user <name>` 输出中的 `账户启用  已锁定`。

`tools\` 中的四个脚本用于比对两次构建的产物（`compare-binary`、`compare-pe`、
`diff-detail`、`compare-logs`），用于判断重新编译的二进制是否等价。

## 素材与版权

**本仓库不包含任何视频、音频或图片素材。** 视频由使用者自行提供，格式为
H.264 / MP4（原因见「需求」）。

开发时用于验证的演示片段属于第三方影视作品，**不在开源范围之内**。仓库名中的
"Shinjuku Battle" 只是该验证素材留下的痕迹，不代表该素材以任何形式随本项目分发。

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

选择 GPL-3.0 而非宽松协议的原因：本组件能够接近用户的明文密码，任何人都应能
取得源码自行核对与编译，且衍生物必须继续开放源码。

## 来源

架构来自对第三方项目 `shittim-logon 1.2.1` 的研究，**未包含其任何代码或资源**，
所取用者均为架构层面，详见 `NOTICE.txt`。其中两条关键事实 —— 已登录锁屏与登录
界面是两种不同情形、登录会话的音频在用户会话建立前无法到达扬声器 —— 来自该项目
的文档与二进制，查阅时间在实测无法定论之后，这一点同样记录在 `NOTICE.txt` 中。
