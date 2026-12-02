# GameBox 签名固件升级

Windows 桌面端可通过蓝牙直接安装同一份签名固件。支持 BLE OTA 的 A/B 基线从 1.4.0 开始。已有 1.3.x 的掌机可先按下文通过 Wi-Fi 更新基线，再用蓝牙安装更高版本。[蓝牙升级与移植指南](ble-ota.md)

已有 A/B 固件的掌机可以通过 Wi-Fi 安装新的签名应用。电脑、手机和掌机连同一局域网即可；也可以让电脑或手机直连掌机热点。出厂旧版使用单个 factory 分区，需要先用一次 USB 安装支持 OTA 的基线固件。

## 在掌机上升级

1. 从发布方取得本机型的 `firmware.bin`。在掌机进入 **Settings → Firmware Update** 并按 **Enter**。屏上显示六位升级码和带 `/ota` 的地址，开头的零也属于升级码。可用 USB 命令 `ota open` 获得相同信息。
2. 用浏览器打开屏上的地址。使用掌机热点时，打开 `http://192.168.4.1/ota`，热点名称和密码可在 **Network** 页查看。使用局域网时，在浏览器输入 `http://掌机的STA地址/ota`。本地上传使用 HTTP，应在自己控制的网络上操作。
3. 选择签名固件，核对运行版本和文件版本，输入升级码并点击 **确认并升级**。升级码 120 秒有效，可尝试五次，兑换成功后立即失效。在传输结束前可以取消。
4. 掌机收到完整文件后校验、切换启动槽并重启。直连热点的手机或电脑可能需要重新连接掌机 Wi-Fi。网页确认新版本已通过首启自检后才显示成功。USB 的 `ota status` 也能查看运行版本、槽位和作业结果。

配置 HTTPS 发布源后，在同一掌机页面按 **Up** 检查版本。出现新版本时按住 **Down** 安装。USB 分别使用 `ota check` 和 `ota install`。在线检查要求 STA 可访问发布服务器，并有可用于验证证书的系统时间；收到 `clock_not_synced` 时，等待 SNTP 校时后重试。本地上传可在完全离线的热点上完成。

**微信小程序。** 在产品首页打开 **GameBox 掌机 → Wi-Fi 固件升级**，选择 **使用内置固件** 或 **选择聊天中的 .bin**。如要直连掌机热点，先在手机联网时打开 GameBox 页面并准备好固件，再切换 Wi-Fi。填写掌机 IPv4 地址和屏幕上的升级码，点 **安装所选固件**，保持微信在前台直至显示首启确认。通过蓝牙连接且已配对的手机也可点 **从已配对掌机获取升级码**。

**Windows 桌面端。** 在 **ESP-C3 桌宠 → 固件升级** 中填写相同的地址和升级码，选择内置固件或本机的签名文件。进度到达 100% 表示传输完毕，窗口会继续等待设备重启确认。

## 签名和发布

以下 PowerShell 示例从工程根目录执行，使用已激活的 ESP-IDF 5.5.x Python 环境。将路径、版本、端口换成本次发布值。相同产品使用同一把 RSA-3072 发布密钥。首次 USB 安装时即建立后续升级所信任的公钥。设备使用 ESP-IDF 软件签名验证，保留现有 eFuse 设置和 USB 恢复能力。拥有整片 Flash 写入能力的人可以更换这条信任基线。已有部署应使用原发布私钥。发布者应在受控签名机上保存私钥，另存一份访问受限的加密离线备份，并记录公钥指纹。只向用户分发签名产物。[ESP-IDF 应用签名验证](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/security/secure-boot-v2.html#signed-app-verification-without-hardware-secure-boot)

首次建立一条新产品信任链时，在仓库以外的私有目录生成密钥。以下示例假定环境变量 `GAMEBOX_OTA_KEY` 和 `GAMEBOX_OTA_PUBLIC_KEY` 指向私钥和公钥 PEM 的完整路径。已部署设备只需准备原密钥和公钥。

~~~powershell
python -m espsecure generate_signing_key --version 2 --scheme rsa3072 $env:GAMEBOX_OTA_KEY
python -m espsecure extract_public_key --version 2 --keyfile $env:GAMEBOX_OTA_KEY $env:GAMEBOX_OTA_PUBLIC_KEY
Get-FileHash -Algorithm SHA256 $env:GAMEBOX_OTA_PUBLIC_KEY
~~~

使用新的构建目录，让项目默认配置生效。通过 `menuconfig` 恢复本机 GPIO、板型、网络和必要定制。发布包版本采用三段十进制整数 `major.minor.patch`，每段无多余前导零；安装版本必须高于当前运行版本。示例使用 1.4.0。

~~~powershell
$releaseVersion = '1.4.0'
$buildDir = "build/ota-$releaseVersion"
$releaseDir = "build/releases/$releaseVersion"
$usbPackage = "build/releases/GameBox-$releaseVersion-usb.zip"
$buildConfig = Join-Path (Get-Location) "$buildDir/sdkconfig"
idf.py -B $buildDir "-DSDKCONFIG=$buildConfig" "-DC3_RELEASE_VERSION=$releaseVersion" reconfigure
idf.py -B $buildDir menuconfig
idf.py -B $buildDir build
python tools/ota_release.py --build $buildDir --key $env:GAMEBOX_OTA_KEY --out $releaseDir --usb-out $usbPackage
~~~

发布脚本校验目标芯片、产品名、版本、A/B 布局、签名配置和镜像尺寸，使用 ESP-IDF 的 `espsecure` 签名并复验，然后在新目录内产出 `firmware.bin`、`manifest.json` 和记录构建来源与摘要的 `provenance.json`。`--usb-out` 另行生成可移交的 USB 安装 ZIP，包含引导程序、分区表、签名应用和已签名的文件清单。保留这些发布件和对应源码与配置，供复现和恢复。发布普通版本时保持 `CONFIG_C3_OTA_TEST_FAIL_SELFTEST` 关闭；专用测试构建可配合签名脚本的 `--test-only` 验证故障回滚。

**同步客户端内置版本。** 在微信小程序和桌面工程根目录分别执行 `node scripts/sync-gamebox-ota.mjs <发布目录的绝对路径>`，再按各自工程的正常方式构建。两个客户端共用同一份签名镜像。微信子包存放 Brotli 压缩的镜像，客户端在上传前解压并核对长度与 SHA-256。浏览器升级可直接使用发布目录里的 `firmware.bin`。

**在线发布源。** 在配置菜单 **GameBox firmware updates → HTTPS release manifest URL** 设置 `CONFIG_C3_OTA_MANIFEST_URL`。留空时使用本地签名包升级。发布服务器需使用设备证书包信任的证书，返回 HTTP 200，并直接提供清单和固件。清单最大 1536 字节，含 `product=espc3_integrated`、`target=esp32c3`、`version`、`size`、64 个十六进制字符的 `sha256` 和 `url`。默认 `firmware.bin` 相对于清单目录解析。若使用固定的最新清单，可在签名时传 `--url https://发布主机/版本号/firmware.bin` 指向同源的版本路径，实际 URL 使用 ASCII 域名和路径。先上传完整镜像，再原子替换固定清单。使用同一主机、端口和 HTTPS scheme；设备直接请求原地址，不跟随重定向。

在开发机验证发布源时，可用下面的命令在回环地址提供 `/manifest.json` 和 `/firmware.bin`。使用证书 SAN 中的主机名验证服务器，并选用单独的 TLS 服务器密钥。供掌机访问时，`--bind` 需要填写掌机可达的服务地址，设备配置的 URL 也应匹配服务器证书。

~~~powershell
python tools/ota_serve.py --release $releaseDir --cert $env:GAMEBOX_TLS_CERT --key $env:GAMEBOX_TLS_KEY --bind 127.0.0.1 --port 8443
~~~

## 一次性 USB 迁移与恢复

旧版 factory 在 `0x10000`，容量 3 MiB。新布局在同一 4 MiB Flash 上保留 NVS（`0x9000`，24 KiB）和 PHY（`0xF000`，4 KiB）。两个应用槽从 `0x10000` 和 `0x200000` 开始，每槽 `0x1F0000` 字节（1,984 KiB，含签名）；8 KiB 的 OTA 引导记录位于 `0x3F0000`。无线升级只写非运行槽和升级元数据。

在已签名的构建上，先预检发布包、公钥和写入地址。关闭其他串口客户端，并核对实际端口。第二条命令会读取整片 Flash、检查旧分区和应用、保存 **4 MiB 整板备份**，随后烧写引导程序、分区表、签名应用、初始 OTA 数据，回读比对这些区域和原 NVS 后重启。为 `GAMEBOX_FLASH_BACKUP` 指定一个新的备份文件路径；单机备份含 Wi-Fi 凭据和蓝牙绑定信息，按私有数据保管。

~~~powershell
python tools/ota_migrate.py --build $buildDir --release $releaseDir --public-key $env:GAMEBOX_OTA_PUBLIC_KEY
python tools/ota_migrate.py --build $buildDir --release $releaseDir --public-key $env:GAMEBOX_OTA_PUBLIC_KEY --port COM14 --backup $env:GAMEBOX_FLASH_BACKUP --apply
~~~

另一台电脑取得 USB 安装 ZIP 和经独立渠道确认的发布公钥后，可以使用 Python 3.10+、esptool 4.x 和 cryptography 直接预检和安装。运行受信任仓库中的脚本，或按包内 `README.txt` 验证 `migration.json` 的签名和三个 Python 脚本的 SHA-256。预检完成后，再选择与实际布局对应的安装方式。

~~~powershell
python tools/ota_migrate.py --package $usbPackage --public-key $env:GAMEBOX_OTA_PUBLIC_KEY
python tools/ota_migrate.py --package $usbPackage --public-key $env:GAMEBOX_OTA_PUBLIC_KEY --port COM14 --backup $env:GAMEBOX_FLASH_BACKUP --apply
~~~

首次迁移使用默认模式。已经使用本工程 A/B 布局的设备需要重装签名基线时，在第二条命令加 `--recover` 并指定新的备份文件。它将设备的配置保存在 NVS，把启动槽重置为 `ota_0`。若已有该设备当前的完整备份，可加 `--use-existing-backup`。工具会先对比当前设备全部 4 MiB 的内容。

迁移后通过 USB 执行 `ota status`，确认 `slot=ota_0` 和签名版本。依次检查原 Wi-Fi 凭据、蓝牙绑定、显示设置和桌宠。基础布局与签名正确后，再发布一个递增版本实际走一次 Wi-Fi 升级。

**升级中断。** 在 `receiving` 阶段断网或掉电，旧固件仍可启动。重连后先读取当前状态。如果已经是 `reboot_pending`、`validating` 或 `confirmed`，跟踪原任务等待结果；如果是 `failed` 或 `canceled`，重新开窗并从头传输。已通过签名验证但首次启动未确认的镜像，会在自检失败或复位时回滚到先前可用的版本。原作业显示 `rolled_back` 时，以 `running` 和 `slot` 核对正在运行的版本。[ESP-IDF 启动与回滚](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32c3/api-reference/system/ota.html#app-rollback)

**USB 恢复。** 若中断发生在首次 USB 改写引导程序或分区表期间，使用原机的完整备份恢复。先核对备份长 4,194,304 字节且 SHA-256 与备份时一致，再通过 BOOT + RESET 进入 ROM 下载模式。以下命令覆盖整片 Flash，会将配置还原至备份时刻。换用新密钥时，需重新通过可信 USB 安装由新密钥签名的基线。

~~~powershell
Get-Item $env:GAMEBOX_FLASH_BACKUP | Select-Object Length
Get-FileHash -Algorithm SHA256 $env:GAMEBOX_FLASH_BACKUP
python -m esptool --chip esp32c3 --port COM14 --after no_reset write_flash 0x0 $env:GAMEBOX_FLASH_BACKUP
python -m esptool --chip esp32c3 --port COM14 --after hard_reset verify_flash 0x0 $env:GAMEBOX_FLASH_BACKUP
~~~

## 可复用的验收工具

离线发布验收使用一次性密钥检查签名与验签、发布目录的防覆盖、USB 包预检，以及无线镜像和 USB 引导程序遭篡改时的拒绝行为。

~~~powershell
python tools/ota_release_test.py --build $buildDir
~~~

只读台架检查会记录原作业号、版本、槽位和状态。把示例地址替换成测试机的 Wi-Fi IPv4 地址，并为每次运行指定新的 JSON 路径。

~~~powershell
python tools/ota_hw_smoke.py --host 192.168.4.1 --out build/ota-status.json
~~~

在隔离测试机上做故障验收时，准备一个版本高于设备当前版本的独立构建，启用 `CONFIG_C3_OTA_TEST_FAIL_SELFTEST=y`，并用该测试机信任的密钥及 `ota_release.py --test-only` 签发到单独目录。故障模式会写入备用槽、执行 USB 复位并触发一次首启回滚。它会覆盖备用槽原有的回退镜像，保留当前运行镜像与用户配置。运行前关闭其他占用同一串口的程序。

~~~powershell
python tools/ota_hw_smoke.py --host 192.168.4.1 --port COM14 --test-release build/releases/fault-test --exercise-faults --out build/ota-fault-results.json
~~~

脚本核对未认证请求、升级码重放、等版与降版、超大镜像、错误偏移、提前提交、写入中复位、签名受损以及已签名镜像首启失败的结果。它会核对回滚后的作业号、原槽、原版本和显示设置。JSON 记录每项回执，便于在下一次版本发布时重跑。测试期间不要从其他客户端发起升级或修改设置。

## 客户端协议

浏览器与小程序都可在掌机 Wi-Fi 地址使用 HTTP v1。先通过会话兑换请求提交六位码，取得 OTA 专用 bearer，再用它授权上传请求。已认证 BLE 客户端也可以取得升级码。GET 状态不需要 bearer，便于重启后重新跟踪。USB、OLED 和 BLE 管理操作见[蓝牙管理协议](ble-management.md)。

| 方法与路径 | 请求 | 成功回执或用途 |
| --- | --- | --- |
| `POST /api/v1/ota/session` | JSON 对象，`code` 为六位字符串 | `token`，后续请求携带 `Authorization: Bearer <token>` |
| `POST /api/v1/ota/begin` | JSON 对象，`version`、`size`、`sha256` 描述完整签名文件 | 非零 `job`，绑定本会话 |
| `POST /api/v1/ota/chunk?job=…&offset=…` | `application/octet-stream`，每块 1～32768 字节 | 累计 `received`；下一块以此为偏移 |
| `POST /api/v1/ota/finish?job=…` | 空请求体 | 校验、切换并安排重启 |
| `POST /api/v1/ota/cancel?job=…` | 空请求体 | 停止接收当前作业 |
| `GET /api/v1/ota/status` | 无 | 最新进度与安装结果 |

单机同一时间只接收一个升级作业。维护窗口在新开、显式关闭或五次输错后失效，已兑换且尚未开始上传的令牌在新开或关闭窗口时失效。传输中按作业号和偏移严格顺序确认，会话空闲限时 120 秒。绑定令牌不能授权另一个作业。

`state` 描述当前阶段，`job` 关联一次操作，`running` 和 `slot` 来自实际运行的应用。在线检查经过 `checking`，结果为 `available` 或 `up_to_date`，`available` 和 `available_size` 字段描述服务器清单版本和大小。安装时的 `version` 是目标，`received/size` 是签名文件的字节进度，`error` 是可记录的失败原因。只有原作业进入 `confirmed` 且 `running` 等于目标版本，客户端才报告升级完成。
