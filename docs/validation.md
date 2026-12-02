# 验证记录

## 2026-12-02　ESP32-C3 直接蓝牙 OTA

Windows 电脑连接 `C3-GameBox-5B12`，通过 COM14 的 USB Serial/JTAG 控制台独立采样。设备为 4 MiB A/B 配置，固件使用 ESP-IDF 5.5.6 和已有 RSA-3072 发布密钥。旧固件上建立的系统配对在升级后仍然有效。实机协商 ATT MTU 247，协议自动化测试另覆盖 MTU 23 和 64。

| 场景 | 实测结果 |
| --- | --- |
| 首次安装 | 通过已有 Wi-Fi 路径从 `1.3.3 / ota_1` 更新到 `1.4.0 / ota_0`，作业 `3956027491` 首启确认。保留原管理特征句柄 15/17，能读到新增 OTA 服务。 |
| 传输中断 | 使用 cf-gui 原生蓝牙后端，在设备确认写入 1,024 字节后主动断开 GATT。作业 `1299961801` 进入 `canceled`，释放写入器，运行版本和槽位保持在 `1.4.0 / ota_0`。 |
| 正常升级 | 重连后新作业 `4251653326` 从零开始写入 **1,576,960 字节**。391.9 秒进入重启，400.2 秒后客户端确认 `1.4.1 / ota_1`。315 次接收阶段串口采样均为 `wifi=0`；采样中最小可用堆为 54,768 B，本次启动的内部堆低水位为 30,416 B。 |
| 首启失败 | 从实际 cf-gui 桌面界面选择单独签发的 `1.4.2 test_only` 文件。设备接收完整镜像后按测试配置触发首启失败，桌面显示作业 `3965228201`、`rolled_back / boot_validation`，再次读取和串口核对均为 `1.4.1 / ota_1`。285 次接收阶段采样均为 `wifi=0`，内部堆低水位为 39,044 B。 |
| Windows 重连 | 回滚后首次刷新曾遇到系统报告断开。桌面端已对写入前的连接与状态读取增加一次同设备重新发现。修复后，连续四次读取同一系统设备身份，均返回作业 `3965228201`、`rolled_back`、`1.4.1 / ota_1`。 |
| 桌面发布成品 | Windows Release 可执行文件能选取内置签名 1.4.1，并通过蓝牙读回掌机当前的 1.4.1。界面提示选择更高版本，安装按钮禁用。 |
| 独立移植 | 在仓库外只复制示例和两个组件，项目改名为 `portable_sensor`。使用独立临时密钥分别自动签出 1.0.0 与 1.0.1，两份签名应用各 593,920 B，均通过公钥验签及客户端产品检查。 |

结束时亮度、动效和主页设置与测试前一致。掌机按原启动策略恢复 Wi-Fi。桌面内置签名镜像版本为 1.4.1，其 SHA-256 为 `a2f0872984569a43aff83abf5e373e783fa36ab1a9c39c7e0ba6ad265592fd72`。固件主机回归 14 项、桌面前端 396 项及 Rust 216 项均通过；另已完成默认配置、配置 HTTPS 发布源、独立示例构建及离线签名发布回归。[协议与重跑步骤](ble-ota.md)

## 2026-11-30　GameBox 签名 Wi-Fi OTA

测试设备为 COM14 上的 ESP32-C3 rev 0.4，Flash 4 MiB。迁移前运行 1.2.0、使用单个 factory 分区。使用 ESP-IDF 5.5.6 和外部 RSA-3072 签名，在 USB 写入前核对整片 Flash 备份与芯片摘要，写入后单独校验原始 24 KiB NVS。基线从 `ota_0` 启动，自动重新连接原来的 Wi-Fi。

| 实板检查 | 观测结果 |
|---|---|
| 升级授权与输入 | 无 OTA 令牌、重复兑换一次性码、同版、降级、超大镜像、错误偏移和提前结束均遭拒绝。 |
| 中断写入 | 写入 8,192 字节后硬复位，仍运行 1.3.0/`ota_0`，原任务报告 `failed/interrupted`。 |
| 签名破坏 | 改动签名区并重新计算上传 SHA-256，完整接收后报告 `failed/image_verification`，运行槽保持 `ota_0`。 |
| 首次无线升级回滚 | 签名正确的故障版 1.3.1 试运行失败，任务 1544106087 报告 `rolled_back/boot_validation`，实际回到 1.3.0/`ota_0`。 |
| 小程序业务客户端 | 编译后的微信业务代码通过桌面网络适配器分块上传 1,773,568 字节，任务 2660521686 经重启报告 `confirmed`，实际运行 1.3.1/`ota_1`。该测试使用真实 Wi-Fi 和掌机。 |
| 浏览器回滚显示 | Chrome 在手机宽度视口打开实板的 `/ota`，上传签名正确、首启自检故意失败的镜像。任务 3544072512 显示回滚，设备重新运行 1.3.1/`ota_1`。 |
| Windows 桌面客户端 | 工作台内置固件读取、分块上传和重启查询均经过实际编译的 Tauri/Rust 请求接口。任务 551301966 完整写入 1,773,568 字节，经实板重启确认 1.3.2/`ota_0`。 |
| Windows 最终程序 | 从最终 EXE 内提取的资源与正式 1.3.3 签名镜像一致。通过原生窗口实际选择内置固件，页面显示 1.3.3 和 1,773,568 字节。点击“读取设备状态”，显示“当前版本 1.3.3 · ota_1 · 新版本已确认”。 |
| 1.3.2 故障复测 | 可复用实板脚本完成 11 项检查。写入 8 KiB 后硬复位，任务 2872489421 记为 `interrupted`。签名受损的任务 3580273041 被拒绝。签名正确的故障任务 1805790108 首启失败并回到 1.3.2/`ota_0`。显示设置逐项一致。 |
| 正式 1.3.3 | 手机宽度的真实 Chrome 从掌机自带网页上传，任务 1803139937 依次出现 `receiving → reboot_pending → confirmed`，实板运行 1.3.3/`ota_1`，上一个正式版本 1.3.2 位于 `ota_0`。SHA-256 为 `6278762546b0fe0974c12035a7469d72828ab3f0264cf3fb23e3f4148dc47ebd`。 |
| 双槽和用户数据 | 芯片摘要分别匹配 1.3.2 与 1.3.3 两份签名文件。最大桌宠包在 1.3.3 首启后仍可读，随后恢复用户原来的 4,160 字节 PET1 包及 style 0。对比迁移前整片备份与最终 NVS，原有 26 个键均在，25 个类型和值完全一致，涵盖显示、Wi-Fi、桌宠和 7 条蓝牙绑定记录。变化的是 ESP-IDF 的 `phy/cal_data` 射频校准数据；新增一个 OTA 作业结果。 |
| 最终蓝牙管理 | 编译后的小程序 `GameboxClient` 通过 Windows 临时认证配对及真实 GATT 完成 `settings.get`、`ota.status`、`ota.open`、`ota.close`，共 8 次写入、27 次通知。设备返回 1.3.3/`ota_1` 及六位维护码。清除临时绑定后，Windows 蓝牙恢复原先的关闭状态。设备端恢复蓝牙测试前的 24 KiB NVS，芯片回读摘要匹配，再次启动仍报告任务 1803139937 为 `confirmed`。 |
| 资源与功能 | 在 1.3.1 和最终 1.3.3 上均完成八款游戏的开始、输入、暂停、恢复、退出与重进。最终版刚重启且同时查询 Wi-Fi 状态的首轮回归，Piano 页面测得可用堆 49,784 B，低于脚本 50,000 B 门槛；Wi-Fi 稳定后按原门槛重跑 11/11 通过。结束时可用堆 50,152 B，最大连续内部堆 40,960 B，连续 40 次菜单输入无丢失，OLED SPI 错误为 0。 |

HTTPS 拉取曾使用含测试 CA 和服务器地址的单独固件。实板报告 `https_connection`，串口记录连接本机 9443 端口超时。Windows 防火墙保持原配置。使用同一测试 CA 在 PC 回环验收发布服务时，客户端经 TLS 取到完整清单和镜像，SHA-256 一致，未知路径返回 404，对错误主机名和不受信任证书均拒绝连接。正式固件的发布源留空，局域网升级可直接使用。微信本地编译及桌面网络适配器的实测范围未覆盖 Android/iOS 上的微信权限弹窗、触屏操作或手机直连掌机热点。

软件发布工具已校验固件签名、构建来源和 USB 恢复包，也验证了损坏的引导程序与签名会被拒绝。常规 IDF 构建、签名发布构建和主机 CTest（12/12）均通过。微信正式本地编译包中的压缩镜像解压后与发布镜像完全一致，小程序测试 241/241。桌面前端测试 395/395，Rust workspace 测试通过。首装、更新与恢复见[OTA 手册](ota.md)。

## 2026-11-26　蓝牙与局域网控制共存

在远端主线 `9d66c99` 上集成蓝牙后，使用 ESP-IDF 5.5.6 构建并烧录 COM14 上的 ESP32-C3。应用大小为 1,481,104 字节，烧录校验通过。启动日志确认 OLED 的 CS 为 `-1`。

- 设备广播 `C3-GameBox-5B12`。使用 Windows 蓝牙适配器和本机临时 WPA2 热点完成认证、扫描、配网及 DHCP 验证。不存在的 SSID 返回 `ap_not_found`，密码错误返回 `auth_failed`，两次失败后均重新连回已保存的热点。
- 复位后保留蓝牙配对、亮度和 STA 凭据。在同一条 GATT 连接期间，通过 BLE 写入亮度，HTTP 和 USB 均读到新值；通过 HTTP 恢复亮度，BLE 和 USB 均读到原值。主页六张卡片环绕并反向切换，捕获到进行中的动画，按键丢失和 OLED SPI 错误增量均为零。三个接口并用时，采样可用堆为 53,324 字节。
- 在扫描尚未回复时断开蓝牙，观察到设备重新广播后再连接。新会话未收到旧请求的通知，认证设置读取成功，重新扫描返回 12 个网络。
- 主线游戏回归使用原有内存门槛，八款游戏均通过启动、输入、暂停、恢复、退出和重新进入。连续 40 次菜单输入后未发现按键丢失或 SPI 错误。
- 主线 `control_smoke.py --exercise-recovery` 的七组实板检查通过，含 UDP 发现、独立 HTTP 会话、40 组桌宠造型与动作、并发设置写入和配对撤销。HTTP 试连不存在的网络后，47.4 秒恢复原连接；套件结束时可用堆为 51,644 字节。
- 桌宠专项验证了 6,208 字节的满容量 PET1 上传、替换及复位后的回读。
- 固件主机测试 12/12、小程序测试 234/234、TypeScript 类型检查和微信开发者工具的 WXML/WXSS 编译均通过。编译后的小程序 `GameboxClient` 经桌面蓝牙适配器与实板通信，完成设置读写、状态查询、扫描、配网和 DHCP 确认，合计 20 次 GATT 写入和 85 个通知。

测试完成后，在同一块板上恢复并逐字节校验了原有 24 KiB NVS。设备保留新固件，重启后重新广播并回到原主页和亮度。

## 2026-11-25 GameBox 蓝牙配网与显示设置

使用 ESP-IDF 5.5.6、COM14 上的 ESP32-C3 rev 0.4、Windows 蓝牙适配器与临时 2.4 GHz WPA2 热点。应用分区写入 1,297,504 字节，烧录后校验通过。实际广播名为 `C3-GameBox-5B12`。

| 检查 | 实测结果 |
| --- | --- |
| 发现与认证 | Windows 发现配置服务，使用设备端动态 PIN 完成系统配对。重启后复用配对记录并订阅通知。物理 USB 的 `pairing` 提供了本次测试所用的 OLED 同源 PIN。 |
| Wi-Fi | 扫描返回 12 个网络。测试热点分配 DHCP 地址。不存在的 SSID 返回 `ap_not_found`，错误密码返回 `auth_failed`。两次失败后均重新连回已保存热点，重启后 STA 再次联网。 |
| 个性化 | 通过蓝牙修改亮度，读回成功；硬件复位后，USB 状态和 GATT 都返回所保存的档位。 |
| 小程序业务客户端 | 实际编译的 `GameboxClient` 通过桌面 GATT 桥完成设置读写、状态读取、扫描、配网与同一任务的 DHCP 确认，合计 20 次写入、86 个通知。 |
| 兼容性 | 八款游戏完成启停与输入回归，满容量 6,208 字节桌宠完成上传、替换与重启回读。游戏回归结束时可用堆为 53,084 字节，按键丢失与 OLED SPI 错误均为 0。经配网后的 STA 接口发送五个有效 PC Monitor 数据报，五个均收到对应确认。 |
| 自动化 | 固件主机 CTest 11/11，小程序检查 234/234，微信开发者工具本地 WXML/WXSS 编译通过。 |

小程序联调使用编译后的 `GameboxClient`，由桌面 BLE 适配器转发其真实分包和设备通知。手机微信的系统权限弹窗、系统配对弹窗和页面点按仍需在 Android/iOS 真机验收。[使用说明与协议](ble-management.md)

测试结束后，已恢复并逐字节校验实板测试前的 NVS，保留新应用固件。最终重启再次广播 `C3-GameBox-5B12`，空闲可用堆为 53,152 字节。

## 2026-11-19　局域网控制和桌宠联动

使用 Docker `esp-dev` 中的 ESP-IDF v5.5.4，为 `/dev/ttyACM0` 上的 4 MiB ESP32-C3 烧录应用分区。Linux 主机通过局域网发现 `C3GB-4D5B10`，地址为 `172.18.6.151`。板上已有的 4160 字节 PET1 动画继续可用。

| 检查 | 实测结果 |
| --- | --- |
| ASan/UBSan 主机测试 | 10/10 通过，含控制请求解析、UTF-8 边界、非法取值、部分设置更新及配对按键 |
| HTTP 桌宠联动 | 4 个内置造型和 1 个已安装造型各执行全部 8 个动作。USB 在请求期间独立核对实际动作和序号，共 40 组。4 种内置造型的 1024 字节桌宠帧各不相同 |
| 配网和恢复 | 用已配置的网络重新关联，确认 DHCP 和 NVS 成功。试连不存在的随机 SSID 后，48.0 秒恢复原网络。重启后成功联网，显示设置和桌宠造型恢复 |
| 多端同时使用 | 4 个独立会话保持 4 条 HTTP 连接期间，能查询 DAP 探针身份并收到 PC Monitor 的 UDP ACK。也验证了 USB/HTTP 并发操作、单会话退出、五次错误码失效和设备端统一撤销 |
| 真实浏览器 | Linux Chromium 的桌面及 390 px 手机视口均通过配对、像素猫跳舞、帧预览、亮度调整、刷新、临时离线恢复和退出。完整网页 gzip 载荷 5294 字节 |
| 微信示例适配层 | 在 Node 中对接 wx.request 兼容调用，向实板配对、切换月兔、跳舞、更新显示并注销。微信真机运行、原生手机 App 和 macOS/Windows 客户端仍待相应平台验收 |
| 旧功能回归 | 电脑监控 8 组、USB 控制台 6 组通过。桌宠联网专项结束时按键丢失和 OLED SPI 错误均为 0 |

本次 HTTP 往返走 STA。USB 回归验证了热点凭据重启保留；独立终端关联热点和物理 OLED 目视检查仍待验证。测试后设备返回主页，原显示设置、造型与 STA 配置已恢复。

复测命令见[跨平台连接说明](local-control.md)。原始报告位于 `build/hardware/local-api/`，其中 `browser/` 保存两种视口的实机网页截图。最终应用为 1047632 字节，SHA-256 为 `8d10bb814931129f780244a2ea0a055ff081b112b275597bf882e9077d7072e8`。

## 2026-10-19：无线电脑监控与 wl1-studio 轻量核心

ESP-IDF 5.5.4 / Docker `esp-dev` 构建和 `/dev/ttyACM0` 烧录成功，
设备通过 STA `172.18.6.151` 接收 UDP 4443。原 STA 凭据、显示设置与 USB 桌宠功能保留。

| 检查 | 结果 |
| --- | --- |
| ASan/UBSan 主机 CTest | 9 项全部通过，包含限长 JSON、Unicode、字段范围、空值、序号与时钟回绕、过期及新页面导航/渲染 |
| pc_monitor_smoke.py 实板 | 8 组通过；完整/缺失数据、错误/超长/乱序包、ACK、3 秒断流、Wi-Fi 恢复、菜单/游戏并发、DAP 共存及持续收包健康 |
| 真实 Rust 核心 → MCU | 20 秒共发送 40 份真实 CPU/RAM/NVIDIA 样本，20 次观测均 connected=true、无错误；最后序号、容量、GPU 和温度与串口快照一致 |
| serial_smoke.py | 6 组通过；计时器、菜单、NVS 两次重启、Wi-Fi/DAP 生命周期，原显示设置恢复 |
| exit_smoke.py | 13 组通过；包含新增 PC Monitor 的单级返回、全部游戏准备/进行/暂停、桌宠及 DAP 退出 |
| wl1-studio 前端 | lint、类型检查、210 项测试、生产构建通过；桌面/窄屏浏览器布局无异常，桌面桥 fixture 检查启停与切页保持运行 |
| wl1-studio Rust | 核心 7 项、应用 157 项通过；既有 13 项硬件测试默认忽略；全 workspace Clippy 严格检查通过 |
| 完整桌面程序 | Tauri debug / no-bundle 构建通过，129 项动态依赖可解析，包含最终前端 |
| OLED 布局 | 使用相同固件渲染器导出总览、详情、过期状态并查看；未以相机确认物理屏幕内容 |

本机为 Linux，NVIDIA GeForce RTX 5070 Ti Laptop GPU。
独立采集核心 10 秒短时测量：稳态约占单核 CPU 0.12%，最高驻留内存 24960 KiB（包含 NVML）；
该结果取决于主机和显卡驱动，原始数据在 `core-profile.json`。
真实样本测试时空闲堆 131408 B，接收任务栈最低余量 4108 B，UI 栈最低余量 3396 B；
专项持续收包与 USB/Back 回归均无按键丢失或 SPI 错误。Windows 本轮没有实机运行验证。

结果在 `build/hardware/pc-monitor/`：`pc-monitor-smoke.json`、`real-validation.json`、
`real-samples.jsonl`、`real-device.json` 和 `regression/{serial,exit}-smoke.json`。
固件 bin 为 977632 字节，SHA-256：

```text
4d350042a88b1272ac196245013e07209267d0ceeb365bfb16a4218cf7021caa
```

## 2026-10-19：独立单击退出键，固件 1.2.0

已读取 NAS 原始引脚图，与 `docs/hardware/pinout.png` 的 SHA-256 一致。
保留 OLED、Up=0 / Down=1 / Enter=3、SWD=20/21 和原生 USB 接线，
将原先空闲的 GPIO2 分配给低电平有效的 Back / Exit 常开按键，另一端接 GND。
GPIO2 建议通过 10 kΩ 上拉至 3V3，上电和复位时松开按钮；GPIO8/9 保留给板载 LED/BOOT。
只有 Back 输入获得 GPIO2 例外，全局启动配置脚覆盖选项仍关闭，冲突检查继续有效。

普通页面、八款游戏及桌宠统一在 Back 的去抖 Pressed 上返回一级；
长按、重复及尾随 Click/DoubleClick/Released 不再造成跨页面连续返回。
移除 Up+Down 组合返回及普通页面长按 Enter 返回，保留游戏长按暂停和桌宠长按睡觉。
同步屏幕提示、接线及操作文档，并重新导出检查了菜单和游戏预览。

| 检查 | 结果 |
| --- | --- |
| ESP-IDF v5.5.4 / Docker esp-dev | 最终编译通过；目标 ESP32-C3，固件 1.2.0 |
| /dev/ttyACM0 烧录 | ESP32-C3 rev0.4，4 MB Flash；写入哈希校验通过，正常复位运行 |
| ASan/UBSan 主机 CTest | 全部 8 项通过；覆盖全部页面、20 ms 去抖、持续按住不连退、再次按下返回、旧快捷键移除及 DAP 停止效果 |
| 实际 board.hpp 引脚编译检查 | 14 种配置通过预期断言；默认 GPIO2 可用，拒绝 GPIO8/9、USB、SWD、屏幕、蜂鸣器冲突及其他用途绕过 GPIO2 保护 |
| exit_smoke.py | 13 组通过；全部普通页面、About 两个来源、8 款游戏的准备/进行/暂停状态、清醒/睡眠桌宠、Back 尾随手势、DAP 退出停止及资源健康 |
| serial_smoke.py | 6 组通过；计时器、菜单、NVS 两次重启、Wi-Fi/DAP 生命周期，原设置恢复 |
| game_smoke.py | 11 组通过；8 款游戏开始、输入、暂停、继续、退出重进及 40 次菜单输入 |
| tetris_smoke.py | 6 组通过；单击旋转、双击硬降、长按暂停及开始/继续的尾随手势隔离 |

四套串口检查在同一最终固件上连续通过，共 36 组；
同时修正原 `serial_smoke.py` 对 Tools 初始选中项的假设，使其可接在退出专项之后运行。
最终设备停在 Games 主页卡片，DAP 关闭，Wi-Fi 与原显示设置保留；
空闲堆 141048 B、该次启动历史最低堆 137004 B，UI 栈历史最低余量 4428 B，
按键 drops=0、SPI errors=0。退出专项单独运行时 UI 栈最低余量为 4420 B。

串口测试注入已识别的事件，去抖和持续按住由主机真实 `ButtonBank` 采样序列验证。
尚不能据此确认实体退出按键的接线、触点抖动及按住复位的电气表现，需接线后实际按动验证。

最终应用 bin 为 958880 字节，SHA-256：

```text
58717b3bdf9654210882851755b3b6e99e29ee63a0f3f566f964bebf491e6385
```

构建及回归日志：`build-exit-host.log`、`build-exit-flash.log`、`build-exit-regression.log`。
串口日志与 JSON 结果：`build/hardware/exit/{exit,serial,game,tetris}-smoke.{log,json}`；
引脚检查结果：`build/hardware/exit/pin-policy.json`。

## 2026-10-16：全屏桌宠及 wl1-studio 编辑器

四种内置宠物、八种动作、物理按键互动与 PET1 自定义动画上传完成。
桌宠为第六张主页卡片，原有页面和游戏编号不变。

| 检查 | 结果 |
| --- | --- |
| ESP-IDF 5.5.4 / Docker esp-dev 编译和烧录 | 通过；ESP32-C3，/dev/ttyACM0，写入哈希校验通过 |
| ASan/UBSan 主机 CTest | 全部8项通过，独立目录 /tmp/c3-pet-host 避免已有容器路径缓存冲突 |
| pet_tests | 包校验和旧包保留、最大24帧、逐像素2倍放大、动作回退、手势隔离、休眠唤醒、计时回绕、全屏生命周期通过 |
| pet_smoke.py 实机 | 全部7组通过；4样式×8动作、按键、错误包、最大6208B连续替换、NVS重启恢复、运行健康 |
| 原功能实机回归 | serial_smoke 6组、game_smoke 11组、tetris_smoke 6组全部通过 |
| wl1-studio 前端 | 类型检查、lint、202项测试和生产构建通过 |
| wl1-studio Rust | 全量157项测试通过、13项硬件/环境测试默认忽略；全targets/features Clippy无警告 |
| Rust真实串口通道 | hardware_console实际执行通过，覆盖握手、动作、分块ACK、CRC、保存和重连 |
| 跨端数据 | 直接运行真实TypeScript编码器生成4160B猫咪包，经Rust通道上传到设备成功 |
| 界面检查 | Chrome真实页面无运行异常，产品导航、八动作、拖绘、本地保存、帧增删及预设通过 |
| 视觉 | 真实固件渲染器导出四种宠物和八动作，已查看；工作台实际截图已保存 |

最终实机回归 OLED SPI errors=0、按键 drops=0。
UI任务8192B栈的历史最低余量4428B；回归结束空闲堆140692B，历史最低132136B。
桌宠模式测试结束空闲堆141176B，动画包在堆上，Model不含大块位图存储。

应用bin为959088字节，SHA-256：

```text
83d0c9c5ae875a15dc9692d1fd2f490e37d3ccfbddc208014fcf0b4c4ed3f88f
```

实机日志和结果在 `build/hardware/{pet,serial,game,tetris}-smoke.{log,json}`。
最终安装并打开了上位机猫咪自定义包。草稿和自定义包操作见
[桌宠模式](pet-mode.md)，图片见 `docs/previews/pets.png`、`pets.gif` 和 `pet-studio.png`。

## 2026-10-15：俄罗斯方块单击延迟缩短，固件 1.1.2

Tetris 的 Enter 单击/双击判定窗口从 280 ms 缩短到 150 ms，
其余页面和按键保持 280 ms。输入任务从 UI 快照选取窗口，首次释放时锁存，
避免切页改变已开始手势的判定时限；单双击保持互斥。

- 七组 ASan/UBSan CTest 全部通过：真实 ButtonBank 在释放后 149 ms 不产生单击、
  150 ms 产生一次单击；覆盖其他按键仍为 280 ms、跨页锁存、双击及计时回绕。
- `/dev/ttyACM0` 烧录及哈希校验通过。
- 新固件 `tetris_smoke.py` 六项串口功能检查通过，单击、双击、长按和继续行为正确，
  drops=0、SPI errors=0，结束回 Games 主卡。串口注入最终手势验证动作，
  判定耗时由主机 ButtonBank 采样序列验证。

应用 bin 为 948528 字节，SHA-256：

~~~text
fd133544b27c725232c38f1083a89e1d347a379cac9efa108072d5bc7b99e394
~~~

日志 `build-tetris-latency-host.log`、`build-tetris-latency.log`、
`build-tetris-latency-flash.log`；实机结果在 `build/hardware/tetris-latency/`。

## 2026-10-15：俄罗斯方块单双击修复，固件 1.1.1

修正 Enter 在 Pressed 时提前旋转、双击硬降夹带两次旋转的问题。
现在单击确认后旋转一次（默认松开后等待 280 ms），双击只硬降并保持朝向，
长按只暂停；开始和继续的尾随点击不会操作方块。

- 完整七组 CTest，ASan/UBSan 全部通过。
- 新增 `tetris_input_tests` 使用真实 ButtonBank 去抖和手势序列：
  旧引擎在双击第一次按下后的画面不变断言失败，新引擎通过；
  覆盖单双击互斥、硬降画面与 Function 基准一致、长按、开始/继续边界、
  等待中的单击与下一次按下/释放交错、连续手势及计时回绕。
- `/dev/ttyACM0` 烧录成功，哈希校验通过。
- `tetris_smoke.py` 六项实机串口检查通过；双击的四次按下/释放均未旋转，
  只在最终 DoubleClick 时硬降；单击、长按及继续的朝向检查通过。
  SPI errors=0、drops=0，结束回 Games 主卡，设置与 Wi-Fi 保持。

应用 bin 为 948352 字节，SHA-256：

~~~text
ef4ec60b423232d314c5fac7a1dd0999cacb70cd3635294a2da25c89dc790d2e
~~~

日志 `build-tetris-host.log`、`build-tetris-fix.log`、`build-tetris-flash.log`，
实机结果 `build/hardware/tetris-smoke.json` 与 `tetris-smoke.log`。

## 2026-10-15：八款游戏，固件 1.1.0

移植 Dino、Snake、Air Raid、Tetris、Pong、Piano，新增 Breakout 和 Flappy。
主页改为 Games / Tools / Network / Clock / Settings。

| 检查 | 结果 |
| --- | --- |
| ESP-IDF Docker 编译、目标 esp32c3 | 通过，原 sdkconfig 错选 esp32s3 已重新生成，旧配置备份在 build/sdkconfig.before-games |
| 完整六组 CTest，ASan/UBSan、警告作为错误 | 全部通过 |
| game_tests 真实玩法 | Dino 跳障碍/碰撞、Snake 吃食/碰墙、Air 射击/三命、Tetris 三块消行、Pong 终局、Piano 音符/时长、Breakout 打砖/三命、Flappy 过管/碰撞均通过 |
| game_tests 稳定性 | 八款共 48,000 次随机输入确定性重放，覆盖 uint32 时间回绕与转场偏移渲染；暂停画面、分数与模拟保持不变 |
| USB 烧录 /dev/ttyACM0 | 成功，esptool 哈希校验通过，芯片 ESP32-C3 |
| 最终镜像与设备 Flash | verify_flash 比对全部 948000 字节，digest matched |
| game_smoke.py | 11 项通过；八款开始、三键输入、暂停、恢复、退出与重进；40 次菜单输入无丢失 |
| serial_smoke.py | 原功能六组通过，计时器、五主页、设置与热点身份重启持久化、Wi-Fi/DAP 启停；原设置已恢复 |
| 画面 | 最终固件相同的 C++ 渲染器导出，游戏及操作提示 PNG 已生成并查看 |

游戏回归的空闲堆采样最低 147472 字节，结束 147816 字节；
UI 任务 8192 字节栈的历史最低余量 4524 字节。
按键队列 drops=0，SPI errors=0，Wi-Fi 与原设置保持。
GameSession / BonusSession 主机占用分别为 356 / 60 字节，游戏状态使用固定数组。

最终应用 bin 为 948000 字节，3 MiB 应用分区约剩 70%；
静态 DRAM 129990 字节（40.46%）。应用 bin SHA-256：

~~~text
0790d15d06052e3159e0544acdff1a2acd41bced722e39bf72a44441dc7322f9
~~~

构建/烧录日志 `build-game-flash.log`，资源统计 `build-game-size.log`，
主机测试 `build-game-host.log`，镜像比对 `build-game-verify.log`，
实机日志及 JSON 在 `build/hardware/`。设备最终停在 Games 主页，DAP 关闭。
操作说明与按键映射见 [README 游戏章节](../README.md#游戏)。
串口回归验证真实设备上的固件模型和驱动提交；实体按键手感、OLED 可见画面与
可选蜂鸣器声音未在本轮直接观察。Piano 默认未配置蜂鸣器，保持无声。

## 2026-10-08：原菜单、网络与无线调试

日期：2026-10-08。目标为用户通过 /dev/ttyACM0 连接的 ESP32-C3 Super Mini。
芯片 ESP32-C3 QFN32 rev v0.4，原生 USB Serial/JTAG；
esptool 读出的板载 Flash 为 XMC 4 MiB，晶振 40 MHz。

## 构建与主机检查

| 检查 | 结果 |
| --- | --- |
| 本地 ESP-IDF v5.5.4，ESP32-C3，C++20 | 构建通过；固件使用 SDK GPIO LL 所需的 GNU 扩展 |
| 全新 sdkconfig.defaults 配置 | reconfigure 通过，与用于编译的 sdkconfig 配置一致 |
| USB 主控制台、160 MHz CPU、1 kHz RTOS tick | 默认配置核对通过 |
| core_tests | 按键去抖/手势/组合返回、回绕计时、弹簧、快速导航、渲染、引脚规则通过 |
| lifecycle_tests | 初始化、反序回滚、失败资源保留通过 |
| dap_protocol_tests | 请求/响应边界、帧和发现协议通过 |
| dap_engine_tests | 本地 Arm 引擎、SWD 模拟 GPIO 与取消通过 |
| dap_client_tests | Python 客户端分片、EOF、无效报文与发现解析通过 |
| clang-format 18.1.8 | 自有 C++ 文件格式检查通过 |
| 菜单导出 | 使用实际 C++ 渲染器，PNG 与 GIF 已生成并查看 |

五组 CTest 全部通过。C/C++ 测试启用 ASan/UBSan、警告作为错误和断言；
Python 客户端测试使用标准库。固件构建无需下载组件。

## 实板 USB

最终固件写入及 esptool 哈希校验通过，启动与控制台正常。
运行 tools/serial_smoke.py 通过六组集成检查：

- 四主页与快速跳页，动画期间连续 40 个 Pressed 全部进入模型；
- 秒表启停/清零、倒计时启停；
- 临时修改 Motion/Brightness/Header，重启后读取正确，随后恢复原设置；
- 热点密码重启后保持一致；
- DAP 监听/停止、Wi-Fi 关闭联动停止 DAP、Wi-Fi 再开启；
- 未出现 SPI 驱动错误或按键队列丢事件。

USB status 的 UI 字段来自实际模型快照；注入事件经过同一菜单队列。
这项测试验证软件导航，不代表实体按键边沿、去抖延时或面板显示已实测。

## Wi-Fi 与 CMSIS-DAP

使用用户提供的测试网络，凭据写入设备 NVS。
当前 STA 地址 172.18.6.151，地址可能随 DHCP 租约变化。

| 实测 | 结果 |
| --- | --- |
| STA 连接、重启恢复凭据、获得 DHCP IP | 通过 |
| SNTP 自动校时、手动 ntp 重新同步 | 通过，UTC+8 时间与主机相差 0 秒 |
| UDP 4442 定向发现 | 序列号与 TCP 身份一致 |
| DAP_Info 连续查询 | 300 次通过，9.652 s，平均 32.174 ms/次 |
| TCP 逐字节分片 | 100 次通过 |
| 单客户端与 TransferAbort 无响应 | 通过 |
| 截短请求与非法长度 | 安全拒绝，随后可继续使用/重连 |
| 未完成帧 | 约 2.011 s 后关闭 |
| 无线请求与菜单并发 | 100 次分片查询期间，100 次菜单输入全部处理 |
| 并发统计 | UI 事件增加 100，队列 drops=0，采样 late 未增加，SPI errors=0 |
| OpenOCD 实际 TCP 后端 | init / cmsis-dap info / shutdown 通过 |

探针识别为 C3GameBox / C3 Wi-Fi CMSIS-DAP，CMSIS-DAP 2.1.2，
序列号 0C4EA04D5B10，包大小 64 字节，能力值 33（SWD、时间戳）。
测试使用 OpenOCD v0.12.0-esp32-20251215，配置上限 100 kHz。
没有配置 target，OpenOCD 因此提示不能启动 GDB target 服务；适配器初始化成功。

32.174 ms 是该网络环境中的 DAP_Info 往返测量，不是 SWD 位频率或 Flash 吞吐率。
并发测试时空闲堆 149408 字节；最低堆曾到 130852 字节。
SPI 软件调用样本约 1.1–1.2 ms，包含 IRQ 和抢占，不是面板刷新率。
开机和无线重启过程中 late 计数曾增加，5 ms 调度周期不构成硬实时保证。

实测发现的 DHCP 等待期间重复 connect 已修正：
分别跟踪连接中、已关联、已获得 IP；新版启动日志未再出现该连接报错。
串口脚本也已保留打开时的 DTR/RTS，避免读状态时意外复位。
退出探针时显式禁用输出和内部上下拉。

## 产物

应用 bin：928560 字节；3 MiB 应用分区剩余约 70.5%。
链接器 DRAM 静态占用 129228 字节（40.22%），这是静态占用，运行堆另见上文。

~~~text
build/idf/espc3_integrated.elf
build/idf/espc3_integrated.bin
build/idf/bootloader/bootloader.bin
build/idf/partition_table/partition-table.bin
~~~

应用 bin SHA-256：

~~~text
d3cf9a4809b18591ba35c109ec7dc4ab2e8f75013ca56bd1ad9ca416d2783bf9
~~~

构建/烧录日志：build-flash.log；大小统计：build-size.log。
主机测试在 build/host/；串口、无线、并发和 OpenOCD 记录在 build/hardware/。
测试后设备回到 Tools 主页卡片，Wi-Fi 开启、时间已同步，DAP 服务关闭。

## 尚需接线实测

当前只连接 USB。OLED、实体按键与外部 MCU 均未连接。
因此面板方向/亮度/可见动画、实体按键延迟、SWCLK 电气频率、
外部 MCU 识别/读写/烧录/断点、NRST 和引脚高阻电气状态仍需验证。
步骤见[实板验收清单](hardware-validation.md)及[无线调试说明](wireless-debug.md)。
