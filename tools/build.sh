#!/bin/bash
# build.sh — brz-can 固件编译/烧录一条龙（板子接 USB 后跑）
# 用法：
#   tools/build.sh compile   # 只编译
#   tools/build.sh upload [串口]  # 编译 + 烧录（默认 /dev/cu.usbmodem101）
ARDUINO_CLI="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SKETCH="$ROOT/brz-can"
FQBN="esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,PartitionScheme=fatflash,CDCOnBoot=cdc,USBMode=hwcdc,UploadSpeed=921600"
# USE_ESP_IDF_LOG：让 ESP_LOGx 走 IDF 原生日志（可在运行时重定向到 USB CDC，
# 且不受 CORE_DEBUG_LEVEL 影响）——不带它日志会打到没人接的 UART0 引脚上。
# LOG_LOCAL_LEVEL=3(INFO)：板包 sdkconfig 默认 CONFIG_LOG_DEFAULT_LEVEL_ERROR=y，
# IDF5 编译期会把 INFO/WARN 日志整个裁掉(esp_log_level.h 的 ESP_LOG_ENABLED 检查
# LOG_LOCAL_LEVEL)；命令行注入 -DLOG_LOCAL_LEVEL=3 覆盖默认值，日志才能编进固件。
# 运行期级别由 brz-can.ino 里 esp_log_level_set("*", ESP_LOG_INFO) 控制。
LOGFLAG='-DUSE_ESP_IDF_LOG -DLOG_LOCAL_LEVEL=3'
set -e
set -o pipefail  # compile 失败时管道退出码非零，脚本立即中止（否则会把旧固件烧进去）
case "${1:-compile}" in
  compile)
    "$ARDUINO_CLI" compile \
      --build-property "compiler.cpp.extra_flags=$LOGFLAG" \
      --build-property "compiler.c.extra_flags=$LOGFLAG" \
      --fqbn "$FQBN" "$SKETCH" | tail -3 ;;
  upload)
    PORT="${2:-/dev/cu.usbmodem101}"
    "$ARDUINO_CLI" compile \
      --build-property "compiler.cpp.extra_flags=$LOGFLAG" \
      --build-property "compiler.c.extra_flags=$LOGFLAG" \
      --fqbn "$FQBN" "$SKETCH" | tail -2
    "$ARDUINO_CLI" upload --fqbn "$FQBN" -p "$PORT" "$SKETCH" | tail -3 ;;
  *) echo "用法: $0 compile | upload [串口]"; exit 1 ;;
esac
