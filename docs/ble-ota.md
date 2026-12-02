# ESP32-C3 蓝牙固件升级

在 cf-gui 打开 **ESP32-C3 工作台 → 固件升级 → 蓝牙**，搜索附近掌机，按广播名末四位选择目标并读取状态。首次连接按系统提示输入 OLED 上的六位配对码。选择内置签名固件或本地 `.bin`，核对设备和递增版本后确认安装。掌机和电脑可以全程关闭 Wi-Fi。

进度表示设备已写入备用槽的字节数。传输中取消、断开或掉电，原应用仍能启动。再次安装会从偏移零开始。传输完成后请等待设备重启。桌面端重连原设备，核对作业号、`confirmed` 和运行版本。若状态为 `rolled_back`，可读取恢复后的版本与槽位。其他升级入口有活动作业时返回 `busy`。

1.3.x 固件支持蓝牙管理和 Wi-Fi 升级。首次安装支持 BLE OTA 的 1.4.0 或更高版本时，A/B 设备可使用现有 Wi-Fi 入口。更早的单 factory 分区设备需先做一次 USB 迁移。两条无线升级路径使用同一份签名应用，单槽最大 `0x1F0000` 字节。[签名与迁移](ota.md)

在已配对的 Windows 电脑上首次切换到新 GATT 布局时，系统刷新服务缓存可能取消一次旧管理服务的通知订阅。若看到此错误，断开后重新连接同一台掌机即可沿用原配对记录。

## 在新工程复用

1. 复制 `components/ble_ota`、`components/ota` 到新工程的 `components`，在宿主组件的 CMake 中声明依赖。配置双 OTA 槽、NVS、RSA 签名验证和首启回滚。在 ESP-IDF 项目中设置应用名和三段数字版本。
2. 初始化 NVS、`c3::ota::initialize()` 和 NimBLE port。在启动 host 任务前调用 `c3::ble_ota::register_service()`。通过宿主 GAP 回调转发 `on_gap_event`，在 host 重置时调用 `reset_link()`。配对要求 Secure Connections、MITM、bonding、128 位密钥和动态六位码。已有广播的产品可以连接后发现服务，独立示例直接广播 OTA UUID。
3. 默认后端独占设备写入器，核对完整签名文件的长度、SHA-256、签名、运行应用的产品名及递增版本。自有写入器可通过 `register_service(const Backend&)` 提供状态、开始、写入、提交和取消函数。状态回调须及时返回线程安全的快照，其余回调在工作任务中执行。后端上下文须存活至 `shutdown()` 返回。
4. 宿主在首次启动时自检，调用 `c3::ota::confirm_boot(healthy)`。关闭时先停止 NimBLE host，再调用 `ble_ota::shutdown()`，最后关闭写入后端。GameBox 的在线发布源由独立的 `ota_https` 组件提供。

示例目录可独立构建。复制到仓库外时，将上述两个组件放入其本地 `components` 目录。示例带签名配置、串口配对码、首启自检和参考上传器。[从首次 USB 安装到第一次 BLE 升级](../examples/ble_ota/README.md)

## GATT 协议 v1

UUID 尾部均为 `-1b15-4c63-9e37-7bd1c340c300`。GameBox 沿用 `7f510001` 管理服务广播。

GameBox 默认请求 MTU 247；设备和客户端按双方支持的大小分片。Windows 桌面端使用实际协商值。Linux 桌面端使用 ATT MTU 23 的保守写入大小，以兼容不提供 MTU 属性的 BlueZ。

| UUID 首段 | 用途 | GATT 操作 |
| --- | --- | --- |
| `7f510010` | OTA 主服务 | 服务发现 |
| `7f510011` | 控制命令 | Write With Response |
| `7f510012` | 二进制镜像 | Write With Response |
| `7f510013` | 作业快照和上次控制回执 | Read / Read Blob |

多字节整数均为小端。单次写入最多 `min(ATT_MTU - 3, 512)` 字节。MTU 23 时可传 20 字节属性值。每次控制写入包含五字节头和至少一个载荷字节。头部依次为协议版本 1、操作号、请求 ID、分片标志、分片序号。ID 取 1–255，串行使用，相邻命令 ID 不同。序号从零递增。标志位 0 表示首片，位 1 表示末片，单片为 3。

| 操作号 | 命令 | 拼接后的载荷 |
| --- | --- | --- |
| 1 | BEGIN | 文件长度 u32、原始 SHA-256 的 32 字节、1–31 字节 ASCII 三段版本 |
| 2 | FLUSH | 作业号 u32、本块起始绝对偏移 u32 |
| 3 | FINISH | 作业号 u32 |
| 4 | CANCEL | 作业号 u32 |

1. 读状态，发送 BEGIN，轮询状态至 `req` 匹配且 `result="ok"`，取得非零 `job`。
2. 每个数据写入依次包含作业号 u32、文件绝对偏移 u32、镜像片段。每个逻辑块为 1024 字节，最后一块取剩余长度。写满一块后发送 FLUSH，收到同一作业、对应请求和预期的累计 `received` 后再发送下一块。ATT 写成功表示服务收到了分片。
3. FLUSH 的回执不确定时重新读状态。若连接已断开，重新 BEGIN。临时数据和写权限绑定当前安全连接，其他连接使用旧作业号会被拒绝。
4. 所有字节确认后发送 FINISH。重启可能先于回执到达。重连同一台设备后，读取原作业最终状态。已提交的镜像继续完成首启自检。

状态为最多 512 字节的 UTF-8 JSON，长读返回同一次属性读取的快照。字段包括 `req`、`result`、`job`、`received`、`size`、`state`、`error`、`version`、`running`、`slot`、`busy`、`https_configured`。新连接的 `req` 为 0。非法分片由 ATT 拒绝，完整控制命令的业务错误通过 `result` 返回。固件与 Rust 客户端使用相同的报文向量测试编码。[协议样例](../tests/ble_ota_v1.txt)

## 重跑实板验收

准备基线以上的正常签名版本，再准备一个更高的专用故障版本，开启 `CONFIG_C3_OTA_TEST_FAIL_SELFTEST` 并用发布脚本的 `--test-only` 签名。故障注入只用于测试机。正常包和故障包分目录存放。

1. 通过 USB 控制台记录 `ota status`，执行 `wifi off`。在 cf-gui 读取同一设备的运行版本和槽位。
2. 在固件根目录启动只读采样，再从 cf-gui 安装。将示例端口、目标版本与输出路径换成本次参数。每次运行使用新的 JSONL 文件；每行包含时间、作业号、已写字节、Wi-Fi 状态及本次启动的最低内部堆。

   ```powershell
   python tools/ble_ota_trace.py --port COM14 --target 1.4.1 --out build/ble-success.jsonl
   ```

3. 在接收中断开蓝牙，确认作业终止。重连后重新安装，核对新作业从零开始，最终进入另一槽位且为 `confirmed`。在新启动的控制台再次检查 Wi-Fi 状态。掌机现有启动策略会在重启时重新启动网络模块，测试前可再次执行 `wifi off`。
4. 上传故障版本，采样命令使用对应 `--target` 并添加 `--expect rolled_back`。核对失败作业的目标版本、回滚原因、实际运行版本和原槽位。再次连接原管理服务检查显示设置。测试结束后可通过 `wifi on` 恢复此前打开的网络。
