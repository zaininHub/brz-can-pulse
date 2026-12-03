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
# LOG_LOCAL_LEVEL（IDF 编号，0=NONE 1=ERR 2=WARN 3=INFO 4=DEBUG 5=VERBOSE）：板包
# sdkconfig 默认 CONFIG_LOG_DEFAULT_LEVEL_ERROR=y，IDF5 编译期会裁掉低级别日志
# (esp_log_level.h 的 ESP_LOG_ENABLED 检查 LOG_LOCAL_LEVEL)。注意别用 NimBLE 注释里
# 「0=DEBUG」的反向编号——设 0 会把草图全部 ESP_LOGx 编译没了（2026-12-03 踩坑）。
# 5=VERBOSE 全保留，运行期再由 brz-can.ino 的 esp_log_level_set 控制实际输出。
# 诊断期（RaceChrono 连接排查）：NimBLE 栈 DEBUG——CONFIG_BT_NIMBLE_LOG_LEVEL=0
# （NimBLE host，值越大越安静，5=NONE）+ CONFIG_NIMBLE_CPP_LOG_LEVEL=4（wrapper，
# 0=NONE 与 host 方向相反）+ 两个 *_TEXT 宏让事件/返回码带可读名字。
LOGFLAG='-DUSE_ESP_IDF_LOG -DLOG_LOCAL_LEVEL=5 -DCONFIG_BT_NIMBLE_LOG_LEVEL=0 -DCONFIG_NIMBLE_CPP_LOG_LEVEL=4 -DCONFIG_NIMBLE_CPP_ENABLE_RETURN_CODE_TEXT -DCONFIG_NIMBLE_CPP_ENABLE_GAP_EVENT_CODE_TEXT'
# 防呆：arduino-cli 增量编译对 --build-property 变化不可靠（曾出现库重编、草图用旧缓存
# 导致 -DUSE_ESP_IDF_LOG 丢失、全部固件日志静默消失）。LOGFLAG 变化时强制全量重编。
CACHE_DIR="$HOME/Library/Caches/arduino/sketches"
STAMP_FILE="$ROOT/.build_stamp"
if [ ! -f "$STAMP_FILE" ] || [ "$(cat "$STAMP_FILE")" != "$LOGFLAG" ]; then
  echo "[build.sh] LOGFLAG 变化，清空编译缓存全量重编"
  rm -rf "$CACHE_DIR"/* 2>/dev/null
  echo "$LOGFLAG" > "$STAMP_FILE"
fi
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
