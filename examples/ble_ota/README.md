# ESP32-C3 签名 BLE OTA 示例

此示例使用 ESP-IDF 5.5.x、4 MiB Flash 和原生 USB Serial/JTAG 控制台。设备广播 `C3-BLE-OTA`，首次配对时在串口显示六位 PIN。固件通过 BLE 写入备用槽，重启后通过 NVS、签名 OTA 后端和 BLE 广播自检才确认新版本。

## 构建与安装

在已激活的 ESP-IDF 环境中进入本目录，运行 `idf.py build` 可验证默认配置。要在专用示例板上安装可更新的基线，先准备本示例的 RSA-3072 签名私钥。已有设备使用原密钥。建立一条新的测试信任链时，可在 PowerShell 生成密钥，环境变量 `OTA_DEMO_KEY` 应指向仓库外的私有文件路径。

```powershell
python -m espsecure generate_signing_key --version 2 --scheme rsa3072 $env:OTA_DEMO_KEY
idf.py '-DPROJECT_VER=1.0.0' menuconfig
```

在 **Security features** 中启用 **Sign binaries during build** 并在 **Secure boot private signing key** 填写该文件的绝对路径。保留示例的签名验证与回滚配置，保存后运行下面的命令。将 `COM7` 替换为示例板的端口。首次 USB 安装会写入本示例的引导程序、分区表和应用。

```powershell
idf.py build
idf.py -p COM7 flash monitor
```

退出 monitor 后，使用同一份配置和密钥生成下一版本。可通过 BLE 客户端上传生成的 `build/c3_ble_ota_demo.bin`。首次配对需要查看 PIN 时，再运行 `idf.py -p COM7 monitor`。最终成功状态为原作业进入 `confirmed`，运行版本为 `1.0.1`。

```powershell
idf.py '-DPROJECT_VER=1.0.1' build
```

在带 BLE 适配器的电脑上，用单独的 Python 3.10+ 环境运行附带的客户端。先扫描，再将第二条命令列出的设备标识填入 `--device`。只提供设备标识会读取状态，同时提供 `--image` 会安装固件并等待首启结果。

```powershell
python -m pip install "bleak>=1,<4"
python upload.py
python upload.py --device "<设备标识>" --image build/c3_ble_ota_demo.bin
```

## 接入其他工程

将仓库中的 `components/ble_ota` 和 `components/ota` 复制到新工程的 `components`，将它们加入使用方的 `PRIV_REQUIRES`。可沿用此示例的 `sdkconfig.defaults` 和 A/B 分区表。参考 `main/main.cpp` 注册 GATT 服务、转发 GAP 事件，以及按本产品的自检条件调用 `confirm_boot`。使用新工程自己的 `project(...)` 名称、三段递增版本及发布密钥。运行参考客户端时用 `--product` 指定新项目名，设备仍独立核对镜像内嵌的产品名和签名。
