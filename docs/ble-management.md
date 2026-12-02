# GameBox 蓝牙管理

管理服务继续提供配网、设置和 Wi-Fi 升级控制。支持 BLE OTA 的固件还会提供第二个 GATT 服务，可在关闭 Wi-Fi 时直接传输签名镜像。[蓝牙升级协议与桌面操作](ble-ota.md)

## 用微信配置掌机

1. 打开 CF Studio 小程序，在产品首页选择 **GameBox 掌机**，点击「搜索附近掌机」。掌机开机后广播 `C3-GameBox-XXXX`，末四位用于区分附近设备。每台掌机同时连接一台手机。
2. 点击目标设备。若系统弹出蓝牙配对窗口，输入掌机 OLED 上的六位数字，保留开头的零。配对成功后，手机与掌机通过已保存的密钥重连。配对等待时间为 60 秒。
3. 点击「扫描 Wi-Fi」，选择掌机附近的 2.4 GHz 网络，或手动输入隐藏网络名称。开放网络留空密码。点击「连接此 Wi-Fi」后等待配网结果，页面显示掌机当前使用的网络和 IP。
4. 在「个性化设置」选择屏幕亮度、菜单动效和主页顶部内容，点击「保存显示设置」。点击「刷新设备状态」可从掌机重新读取。离开前可点「断开连接」或「切换产品」，小程序进入后台也会断开蓝牙。

BLE 使用 LE Secure Connections、六位动态 Passkey、MITM 认证和 128 位链路密钥。默认可保存三个配对记录。配网凭据提交到设备的 NVS，小程序不将 Wi-Fi 密码写入本机存储。当前固件的 NVS 未启用静态加密。

在 USB Serial/JTAG 控制台输入 `pairing` 可查看本次配对进行中的 PIN。空闲时返回 `No pairing in progress`。转交掌机或需要撤销信任时，先断开所有蓝牙客户端，再输入 `pairing forget`。此命令清除掌机上全部蓝牙配对记录。手机系统仍有旧记录时，在系统蓝牙设置中忽略该设备，再从小程序搜索并重新配对。

## 构建与升级

项目基线为 ESP-IDF 5.5.4，本次实板使用 5.5.6，目标为 `esp32c3`。`sdkconfig.defaults` 配置了 NimBLE 外设、GATT 服务端、单连接、持久化配对和 Wi-Fi/BLE 共存。蓝牙仅作为外设广播和接受连接，控制器代码放在 Flash 中，为局域网控制、游戏和桌宠留出内部 SRAM。已有 `sdkconfig` 会保留其中显式设置的旧值，包括原先关闭的蓝牙选项。

已有接线定制的工程可保留原 `sdkconfig`，在单独的构建目录由项目默认值生成新版配置，再通过 `menuconfig` 恢复本板原有的 GPIO、外设和网络选项。以下命令在已激活 ESP-IDF 5.5.4 环境的 PowerShell 中从固件根目录执行。

```powershell
$bleConfig = Join-Path (Get-Location) 'build/gamebox-ble/sdkconfig'
idf.py -B build/gamebox-ble "-DSDKCONFIG=$bleConfig" reconfigure
idf.py -B build/gamebox-ble menuconfig
idf.py -B build/gamebox-ble build
```

生成的配置应包含 `CONFIG_BT_ENABLED=y`、`CONFIG_BT_NIMBLE_ENABLED=y`、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1`、`CONFIG_BT_NIMBLE_NVS_PERSIST=y`、`CONFIG_BT_NIMBLE_SM_SC_ONLY=1`、`CONFIG_BT_NIMBLE_SM_LVL=4` 和 `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y`，并关闭 Legacy Pairing 和 SC 调试密钥。当前固件使用带签名的应用和双 OTA 分区。构建后先签名，再按设备当前分区布局选择 USB 迁移或 Wi-Fi 安装。迁移沿用 NVS 地址，保留配对记录。[签名和迁移命令](ota.md) · [项目配置默认值](../sdkconfig.defaults)

## GATT 与分帧 v1

| 用途 | UUID | 操作 |
| --- | --- | --- |
| 配置服务 | `7f510001-1b15-4c63-9e37-7bd1c340c300` | 主服务，UUID 在广播包中 |
| RX，手机 → 掌机 | `7f510002-1b15-4c63-9e37-7bd1c340c300` | 已认证加密连接上的 Write With Response |
| TX，掌机 → 手机 | `7f510003-1b15-4c63-9e37-7bd1c340c300` | Notify，客户端先订阅 |

一次 GATT 写或通知承载一个 4～20 字节的片段。每片前三字节依次为 `flags`、`requestId`、`seq`，后接 1～17 字节数据。

- `flags` 的位 0 表示 START，位 1 表示 END。首片为 1，普通中间片为 0，末片为 2，单片消息为 3。其余位保留为 0。
- `requestId` 取 1～255，回复沿用请求 ID。`seq` 自 0 连续递增，每条请求或回复重新计数。默认 ATT MTU 23 即可使用。
- 请求是最多 512 字节的 UTF-8 JSON 扁平对象，回复最多 3072 字节。先把完整 JSON 编码为 UTF-8 再切片，收齐 END 后解码。客户端串行发送，每次等待当前 GATT 写入回执，再写下一片。收到完整业务回复后再开始下一请求。
- 链路认证失败、片段乱序、超限等底层问题由 GATT 或连接状态报告。固件会丢弃超过 5 秒未续传的请求。取消订阅或断开后会话失效，应重新订阅并读取状态。写操作回执丢失时，先查状态再决定是否重试。

请求带 `v: 1`、`op` 和操作字段。例如 `{"v":1,"op":"settings.get"}` 的成功回复可以是 `{"v":1,"ok":true,"data":{"brightness":2,"motion":2,"header":0}}`。业务失败使用相同的请求 ID，例如 `{"v":1,"ok":false,"error":"busy"}`。

## 操作与回执

| `op` | 请求字段 | 成功回复的 `data` |
| --- | --- | --- |
| `settings.get` | 无 | 当前的 `brightness`、`motion`、`header` |
| `settings.set` | 上述三个整数均必填 | 本次提交到 NVS 的三个值 |
| `wifi.scan` | 无 | `networks` 数组，每项含 `ssid`、`rssi`（dBm）与 `security` |
| `wifi.join` | `ssid`、`password` 字符串 | `job`，本次启动期间的非零任务 ID |
| `wifi.status` | 无 | 最近配网任务的 `job`、`state`、`reason`、`ssid`，当前 IP 和 `station` 快照 |
| `ota.open` | 无 | 开启 Wi-Fi 和维护窗口，返回六位字符串 `code`、`ap_ip`、`sta_ip` 和 `expires_in` 秒 |
| `ota.close` | 无 | 空对象，关闭维护窗口 |
| `ota.status` | 无 | 固件版本、槽位、检查结果、作业状态和字节进度 |
| `ota.check` | 无 | `job`，后台开始从设备配置的 HTTPS 源检查版本 |
| `ota.install` | 无 | `job`，安装上次检查后处于 `available` 的版本 |

打开维护窗口后，手机可将升级码用于掌机的 HTTP 上传接口，保留六位中的前导零。升级作业允许手机断开 BLE 后继续。重启后重新通过 BLE 读取 `ota.status`，核对原作业编号、目标版本和 `confirmed` 状态。未配置发布源时在线操作返回 `https_unconfigured`，已有作业返回 `busy`，缺少可安装版本返回 `no_update`。[HTTP 协议和状态字段](ota.md)

**显示设置**　`brightness` 为 0～3，从暗到亮。`motion` 为 0 关闭、1 减弱、2 完整。`header` 为 0 时间、1 日期、2 桌宠、3 标题。UI 任务先应用设置，存储任务随即执行 NVS 提交。`settings.set` 收到本次提交成功的确认后才回复成功。本地按键编辑仍使用 750 ms 合并写入。`storage_error` 或 `timeout` 时屏幕上可能已经显示新值，`settings.get` 读取当前 UI 值。需要确认持久化时可以再保存并等待成功回执。

**Wi-Fi 扫描与连接**　`wifi.scan`、`wifi.join` 均会开启 Wi-Fi。扫描按 SSID 和安全类型合并同名热点，按信号强弱返回最多 12 项，名称为非空 UTF-8。`security` 为 `open`、`psk` 或 `unsupported`。小程序允许手动输入隐藏网络名。SSID 长度 1～32 个 UTF-8 字节，开放网络传空密码，需要密码的网络传 8～63 个 UTF-8 字节。扫描与配网互斥。

`wifi.join` 返回任务 ID 后，设备工作线程尝试连接目标 SSID，取得 IP 并成功提交新凭据后才将该任务标为 `connected`。失败时继续使用之前保存的配置，尝试恢复其连接。已受理的任务可以在手机断开蓝牙后继续运行。客户端使用 `wifi.status` 查询并核对 `job`，小程序在跟踪任务时约每秒轮询一次。重启或其他入口受理新的配网请求后，原蓝牙任务记录会重置。

```json
{
  "v": 1,
  "ok": true,
  "data": {
    "job": 42,
    "state": "failed",
    "reason": "auth_failed",
    "ssid": "New-2G",
    "ip": "192.168.1.23",
    "station": { "enabled": true, "connected": true, "ssid": "Previous-2G", "ip": "192.168.1.23" }
  }
}
```

示例中，新任务因密码验证失败而结束，掌机已连回原网络。`state` 取 `idle`、`joining`、`connected` 或 `failed`。有任务时，顶层 `ssid` 指任务目标。`job=0` 表示当前启动期间还没有配网任务，此时 `state`、`ssid` 描述 STA 状态。顶层 `ip` 取当前 STA 地址。展示当前联网情况时使用 `station.connected`、`station.ssid`、`station.ip`。`station.enabled` 表示 Wi-Fi 是否开启。

| 字段 | 值及处理 |
| --- | --- |
| 业务 `error` | `invalid_request` 为请求结构无效，`unsupported_version` 为版本不支持，`unknown_operation` 为操作未知，`invalid_arguments` 为字段无效 |
| 运行 `error` | `busy` 可等待后重试，`storage_error` 表示存储失败，`timeout` 表示操作超时，`wifi_error` 和 `internal_error` 分别表示无线或内部处理失败 |
| 配网 `reason` | 正常时为空，失败时可能是 `auth_failed`、`ap_not_found`、`unsupported_security`、`disconnected`、`timeout`、`wifi_disabled`、`storage_error` 或 `wifi_error` |

## 扩展与验证

`components/ble` 管理 NimBLE 生命周期、认证、固定 GATT 服务和有界收发缓冲区。业务命令由 `device_app` 的 `ManagementTask` 消费，传输层按会话、请求 ID 交付回复。网络线程拥有 Wi-Fi 驱动，UI 线程拥有显示模型，存储线程负责显示设置的 NVS 写入。[分帧编解码](../components/ble/include/c3/ble_frames.hpp) · [传输接口](../components/ble/include/c3/ble_transport.hpp) · [命令分发](../components/device_app/src/ble_management.cpp)

例如扩展一个只读的 `device.info`，可以在 `ManagementTask::dispatch` 增加该操作，从设备模块快照填充 `data`，并在小程序 `miniprogram/services/gamebox.ts` 添加对应方法与返回字段校验，再由页面调用。新的可写操作应交给状态所属任务，并明确回执代表「已受理」还是「已提交」。在 v1 增加新操作可沿用现有特征及分帧。变更已有字段的含义时增加协议版本。

- **固件主机测试**　在带 CMake、Ninja、GCC/Clang 和 Python 的 Linux 环境，从固件根目录运行 `bash tools/check.sh`。其中 `ble_frames_tests` 覆盖分片边界、乱序、中英文跨片与尺寸上限。`wifi_scan_tests` 检查扫描结果合并和 UTF-8 名称。
- **桌面蓝牙联调**　在系统中与掌机配对并断开其他客户端，在已安装 Bleak 的 Python 环境从固件根目录运行 `python tools/ble_smoke.py --name C3-GameBox-XXXX`，替换实际广播名称。默认流程读取设置和网络状态、扫描 Wi-Fi、检查错误回复。完整选项见脚本的 `--help`。
- **小程序检查**　从小程序根目录运行 `npm ci`、`npm run check`。原生模板编译使用 `npm run check:templates -- --devtools <微信开发者工具安装目录>`。手机验收包括首次 PIN 配对、重连、配网成功与失败回退、重启后的显示设置和切到后台后的断线回收。
