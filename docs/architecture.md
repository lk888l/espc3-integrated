# 架构

保留 ESP-IDF 模板的 AppModule / AppManager / AppTask 生命周期。
主入口组合模块并监督试运行镜像。初始化顺序为 Storage → Network → OTA → Probe → PC Monitor → Input → UI → BLE Management → Console → Local API，
失败时反序清理。任务不能停止时保留模块及运行时存储，避免释放仍在使用的对象。

## 模式与边界

| 模式 | 使用位置 | 目的 |
| --- | --- | --- |
| 工厂 | create_* | 主入口不依赖具体模块类 |
| 模板方法/生命周期 | AppModule / AppManager | 初始化、回滚、失败保留 |
| 状态机 | ButtonBank / Model / TCP | 有界、可重复验证的事件处理 |
| 硬件适配器 | Oled / network / debug_probe | 核心不包含 ESP-IDF API |
| 消息队列 | 按键 64 项、共享 UI 请求与应答各 4 项、显示设置写入 4 项、蓝牙提交回执 1 项 | UI 串行应用，存储任务提交 NVS |
| 快照 | 网络、DAP、UI 状态、Runtime 统计 | UI 和控制台不共享可变业务对象 |
| 仓储 | NVS | 版本检查、提交、写入合并 |

按键采样路径无动态分配。设置按四字节 schema v1 序列化，避免保存 C++ 对象 ABI。
STA 凭据用有版本、定长字段的单个 blob；AP 密码单独保存。
NVS 初始化失败会报告错误，不自动擦除已有配置。

## OTA

`ota` 组件管理单个升级作业，持有目标分区、IDF 写入句柄、流式 SHA-256 和最近一次作业的 NVS 记录。`ble_ota` 在现有 NimBLE 实例中注册二进制上传服务，HTTP 接收局域网上传分块，`ota_https` 工作任务从配置的发布源下载镜像。三个入口共用同一写入任务和互斥规则。设备在分块成功写入后公布累计偏移，验证完整镜像后切换启动分区。OLED、USB 和 BLE 均可读取状态快照。[GATT 协议和组件生命周期](ble-ota.md)

本机按键、物理 USB 和已认证的 BLE 连接可以打开维护窗口。六位码兑换一个有时限的上传令牌，开始上传时绑定作业编号。开新窗口或显式关闭窗口会撤销尚未开始作业的旧令牌。通用网页会话和固件上传分别认证。

只有引导加载器标记为待验证的固件才执行首启自检。主入口在注册模块之前启动 30 秒截止计时。全部模块初始化后读取 NVS 状态，请存储、按键和 UI 各确认一次健康运行，最多等待 8 秒。UI 在一次成功的 OLED 提交后确认。用户启用了 Wi-Fi 时，还会确认本地 HTTP 服务已启动并注册路由。自检成功提交启动确认，失败则调用 IDF 回滚。初始化阻塞至截止时，由复位触发引导加载器回滚。用户路由器和互联网都可以离线。[分区、状态和恢复方式](ota.md)

## 任务

| 任务 | 优先级 | 栈字节 | 职责 |
| --- | ---: | ---: | --- |
| buttons | 6 | 3072 | 默认 5 ms，读取 GPIO 并识别事件 |
| oled_ui | 4 | 8192 | 默认 5 ms，唯一 UI/屏幕/游戏/Piano PWM 所有者 |
| network | 3 | 4096 | 25 ms，重连、凭据、SNTP |
| httpd | 3 | 6656 | 本地网页、客户端配对、请求解析、UI 请求回执 |
| ota_https | 3 | 8192 | 按需读取固定 HTTPS 清单或下载镜像，结束后释放 |
| ota_writer | 3 | 7168 | 按需串行处理 OTA 写入、验签和启动分区切换 |
| ble_commands | 3 | 6144 | 解析已认证会话的业务请求，等待网络与存储任务结果 |
| wifi_dap | 2 | 6144 | 2 ms 轮询，唯一 DAP/SWD 所有者 |
| pc_monitor | 2 | 6144 | 25 ms 轮询 UDP 4443、限长解析、最新值快照及 ACK |
| console | 2 | 4096 | 有限时 USB 读取，命令提交请求 |
| settings | 1 | 3072 | 合并 750 ms 内的按键和 HTTP 编辑，需要持久化回执的蓝牙写入立即提交 |

ESP-IDF Wi-Fi 和系统任务采用 SDK 自己的优先级，应用不修改它们。
NimBLE host 管理配对、广播及有界分片收发，独立于业务任务。接口、错误和任务完成语义见[蓝牙管理协议](ble-management.md)。
C3 单核：SWD 不禁用全局中断或跨传输持有临界区，UI 可抢占 SWD。
实际 GPIO 时钟可能停顿，需逻辑分析仪测量。

按键队列给 Pressed/Released/LongPress 预留八个位置，
拥塞时先拒绝 Repeat/Click/DoubleClick，并统计所有提交失败。
满队列仍可能丢事件，Input Lab/status 可查看 drops 和 late。
GPIO2 为独立 Back 输入，去抖后的 Pressed 在 Model 中统一返回一级。
Back 的 Released/Click/DoubleClick/LongPress/Repeat 均不导航，避免按住后跨页面连退。
Up+Down 保留为两个方向事件，不再合成返回；普通页面长按 Enter 不再返回。

## 动画

主页卡片沿水平方向首尾相接。相邻两张卡片同步滑出和滑入，使用两端缓动的三次曲线。
Full 用时约 288 ms，Reduced 用时约 144 ms，Off 立即切换。
连按和反向时从当前画面继续移动，Enter 立即打开最近选中的项目。

页面切换、列表光标和滚动使用 STM-GameBox 的 Q24.8 弹簧。
Full 刚度/阻尼为 62/184，Reduced 为 34/206，Off 直接到目标。
每 8 ms 推进固定模拟步长，单轮最多追赶 64 ms，错过调度后从当前重新安排。
5 ms 是 UI 目标调度周期，不是实测可见帧率；面板扫描、渲染、
Wi-Fi、Flash 和 SPI 都会影响表现。

动画接受新的 Pressed，Released/Click 不重复确认。
主页六卡片为 Games / Tools / Network / Clock / Settings / Desktop Pet。
字体、布局和宠物两帧来自相同参考工程。

## 屏幕

SPI2_HOST、无 MISO、Mode 0、8 MHz、1024 字节 DMA。
同一设备只由 UI 访问，缓冲区分配在内部可 DMA 内存。
相同帧不传输，成功后才记录对比帧；错误时硬复位并退避重试。
1024 字节纯数据时间约 1.024 ms；spi_us 记录软件调用墙钟耗时，
包含命令、复制、IRQ 和抢占。

SSD1306 当前接线没有回读/ACK，SPI 成功不代表屏幕接好，
需实测 DC/RES/CS、供电和模块 SPI 跳线。

## 网络和时间

回调仅更新短快照和标志，耗时操作留给 network 任务。
电脑监控由独立 pc_monitor 任务收包，不在 UI 或 Wi-Fi 回调解析。
UiTask 每 250 ms 在网络快照赋值后合并电脑监控快照，统一绘制 Tools → PC Monitor。
监控与菜单/USB会话独立；Wi-Fi 关闭时释放 socket，恢复后重新监听，超过 3 秒数据标记过期。
STA 从 1 s 退避到最多 60 s，AP 保持可访问；RSSI 每秒更新。
HTTP 配网使用单个试连槽。network 任务验证新的关联和 DHCP 后提交原有 NVS 凭据记录，
失败、超时或关闭 Wi-Fi 时恢复上次配置。AppManager 的 process 轮询维护 HTTP 服务和 UDP 发现。
分别跟踪连接中、已关联、已获得 IP，避免 DHCP 等待期间重复调用 connect。
关联与 DHCP 分别有 15 s / 30 s 截止时间，过期后断开并退避重试。
SNTP 获得 IP 后启动，回调记录真实同步时间，按 POSIX 时区显示。
AP 本身不提供互联网。关闭 Wi-Fi 会同时关闭 DAP。
打开探针页会请求启用 Wi-Fi，返回/暂停只关闭 DAP。

UI 将页面、选择、设置和计时器状态发布为短临界区快照，
控制台可诊断真实模型，不直接读取或修改 UI 所有者的 Model。
串口测试脚本打开 USB 时保留 DTR/RTS，显式 reset 才改变控制线，
避免查询状态时意外复位并中断无线会话。

core 不依赖 FreeRTOS 或 ESP-IDF，可用于主机测试。
GameSession 保存六款参考游戏，BonusSession 保存新增 Breakout / Flappy，均使用固定数组。
仅当前游戏推进模拟；暂停冻结游戏状态，恢复重新安排时钟，退出后重新进入为新局。
原六款按各自周期推进，每次最多追赶六步；新增两款使用 16 ms 固定步长、
最多追赶 128 ms，避免阻塞后无限追帧。游戏输入在全局快捷键之前路由，
因此游戏长按 Enter 仍用于暂停。Back 在游戏、桌宠及普通页面路由之前统一处理，
准备、进行、暂停和结束状态都能单击退出；退出 DAP 页仍经 open 清理服务。
Tetris 的 Enter 只在最终 Click 时旋转、DoubleClick 时硬降，Pressed 不改变方块。
InputTask 根据 UI 快照为 Tetris 的 Enter 使用 150 ms 判定窗口，其余页面和按键
保留 280 ms；窗口在首次释放时锁存，已有手势不会因切页改变判定时限。
最多两个释放资格按 FIFO 归属，隔离菜单、开始、继续的延迟手势；
长按暂停清除待确认动作并吞掉对应释放，避免双击或长按夹带旋转。
Piano 的可选 LEDC 适配位于 device_app，core 只发布音符与单调递增弹奏序号。
UI 快照增加游戏状态及栈历史最低余量，控制台注入按下/释放/长按等事件仍走按键队列。
GPIO LL 访问限制在输入与 SWD 适配器，升级 SDK 后需复核。
不需要 LVGL、Arduino、下载字体或组件管理器。

## 桌宠

`PetSession` 位于 core；View::pet 追加在旧页面枚举之后，不改变游戏编号。
桌宠直接绘制全屏，进入与退出不进行双页拼接。内置宠物由几何图形绘制，
自定义 PET1 动画为 64×32 位图，以 2 倍像素显示；包最多 6208 字节、24 帧。
PetSession 借用 UI 所有者持有的 PetPack，Model 栈不包含大块动画存储。

USB `pet` 命令通过请求/结果队列将样式、动作和资源安装交给 UI 唯一所有者。
HTTP 桌宠和显示设置复用这条队列，发送方通过互斥量和请求 ID 匹配回执。
UI 在发布状态后确认命令，单独提供当前桌宠的 1024 字节画面供配对客户端读取。
包在 console 任务的暂存区顺序接收，验证大小、CRC32、schema 后一次写入 NVS，
再把所有权交给 UI；中断或无效上传不替换当前宠物。快照仅包含样式、动作、序号、
资源长度，console 不并发读取渲染中的包。选择样式由 storage 任务合并保存。
当前 NVS 分区可容纳最大包的反复替换，测试包含连续两次 6208 字节上传和重启读取。
Ctrl-U 丢弃未完成的控制台输入，供上位机重连时安全开始新的命令。
