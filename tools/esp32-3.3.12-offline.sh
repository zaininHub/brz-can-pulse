#!/bin/bash
# ESP32 3.3.12 离线安装（Apple Silicon / Mac M 系列，19 个文件约 1.6 GB）
# 用法：先 Cmd+Q 完全退出 Arduino IDE，然后:  bash esp32-3.3.12-offline.sh
# 注：URL 由官方索引 3.3.12 条目程序化生成并改写为 dl.espressif.cn/github_assets 代理
#     （CN 镜像索引尚未同步 3.3.12，但代理对全部 18 个文件已验证 200）
set -u

STAGING="$HOME/Library/Arduino15/staging/packages"
PREFS="$HOME/Library/Arduino15/preferences.txt"
OFFICIAL="https://espressif.github.io/arduino-esp32/package_esp32_index.json"

if pgrep -f "Arduino IDE.app" >/dev/null 2>&1; then
  echo "!! Arduino IDE 正在运行。请先 Cmd+Q 完全退出，再重新运行本脚本。"
  exit 1
fi

mkdir -p "$STAGING" || exit 1
cd "$STAGING" || exit 1

# 下载（目标文件已存在且大小一致则跳过；.part 断点续传；残缺文件自动重下）
dl() {
  local f="$1" u="$2" want have
  want=$(curl -sIL --max-time 20 "$u" | tr -d '\r' | awk 'tolower($1)=="content-length:"{v=$2} END{print v}')
  have=$([ -f "$f" ] && stat -f%z "$f" || echo 0)
  if [ -f "$f" ] && [ -n "$want" ] && [ "$have" = "$want" ]; then
    echo "OK   $f (已存在，大小校验通过)"
    return
  fi
  [ "$have" != "0" ] && echo "..   ${f} 大小不符（本地 ${have} 字节 / 应为 ${want}），重新下载"
  curl -fsSL --retry 3 --retry-delay 2 -C - -o "$f.part" "$u" \
    && mv -f "$f.part" "$f" && echo "OK   $f" \
    || echo "FAIL $f 下载失败，重跑本脚本可续传"
}

dl 'esp32-core-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32-core-3.3.12.zip'
dl 'xtensa-esp-elf-14.2.0_20260121-aarch64-apple-darwin.tar.gz' 'https://dl.espressif.cn/github_assets/espressif/crosstool-NG/releases/download/esp-14.2.0_20260121/xtensa-esp-elf-14.2.0_20260121-aarch64-apple-darwin.tar.gz'
dl 'xtensa-esp-elf-gdb-17.1_20260402-aarch64-apple-darwin24.5.tar.gz' 'https://dl.espressif.cn/github_assets/espressif/binutils-gdb/releases/download/esp-gdb-v17.1_20260402/xtensa-esp-elf-gdb-17.1_20260402-aarch64-apple-darwin24.5.tar.gz'
dl 'riscv32-esp-elf-14.2.0_20260121-aarch64-apple-darwin.tar.gz' 'https://dl.espressif.cn/github_assets/espressif/crosstool-NG/releases/download/esp-14.2.0_20260121/riscv32-esp-elf-14.2.0_20260121-aarch64-apple-darwin.tar.gz'
dl 'riscv32-esp-elf-gdb-17.1_20260402-aarch64-apple-darwin24.5.tar.gz' 'https://dl.espressif.cn/github_assets/espressif/binutils-gdb/releases/download/esp-gdb-v17.1_20260402/riscv32-esp-elf-gdb-17.1_20260402-aarch64-apple-darwin24.5.tar.gz'
dl 'openocd-esp32-macos-arm64-0.12.0-esp32-20260424.tar.gz' 'https://dl.espressif.cn/github_assets/espressif/openocd-esp32/releases/download/v0.12.0-esp32-20260424/openocd-esp32-macos-arm64-0.12.0-esp32-20260424.tar.gz'
dl 'esptool-v5.3.1-macos-arm64.tar.gz' 'https://dl.espressif.cn/github_assets/espressif/esptool/releases/download/v5.3.1/esptool-v5.3.1-macos-arm64.tar.gz'
dl 'mkspiffs-0.2.3-arduino-esp32-osx.tar.gz' 'https://dl.espressif.cn/github_assets/igrr/mkspiffs/releases/download/0.2.3/mkspiffs-0.2.3-arduino-esp32-osx.tar.gz'
dl 'aarch64-apple-darwin-mklittlefs-db0513a.tar.gz' 'https://dl.espressif.cn/github_assets/earlephilhower/mklittlefs/releases/download/4.0.2/aarch64-apple-darwin-mklittlefs-db0513a.tar.gz'
dl 'esp32-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32-libs-3.3.12.zip'
dl 'esp32c3-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32c3-libs-3.3.12.zip'
dl 'esp32c5-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32c5-libs-3.3.12.zip'
dl 'esp32c6-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32c6-libs-3.3.12.zip'
dl 'esp32h2-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32h2-libs-3.3.12.zip'
dl 'esp32p4-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32p4-libs-3.3.12.zip'
dl 'esp32p4_es-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32p4_es-libs-3.3.12.zip'
dl 'esp32s2-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32s2-libs-3.3.12.zip'
dl 'esp32s3-libs-3.3.12.zip' 'https://dl.espressif.cn/github_assets/espressif/arduino-esp32/releases/download/3.3.12/esp32s3-libs-3.3.12.zip'
dl 'dfu-util-0.11-arduino5-darwin_amd64.tar.gz' 'https://downloads.arduino.cc/tools/dfu-util-0.11-arduino5-darwin_amd64.tar.gz'

# 板管理索引只留官方（幂等，已设过则无变化）
python3 - "$PREFS" "$OFFICIAL" <<'PYEOF'
import sys, io
path, official = sys.argv[1], sys.argv[2]
try:
    lines = io.open(path, encoding='utf-8').read().splitlines()
except FileNotFoundError:
    lines = []
key = 'boardsmanager.additional.urls'
out, done = [], False
for ln in lines:
    if ln.startswith(key + '='):
        urls = [u.strip() for u in ln[len(key)+1:].split(',') if u.strip()]
        keep = [u for u in urls if 'jihulab' not in u and '_cn.json' not in u]
        if official not in keep:
            keep.insert(0, official)
        out.append(key + '=' + ','.join(keep))
        done = True
    else:
        out.append(ln)
if not done:
    out.append(key + '=' + official)
io.open(path, 'w', encoding='utf-8').write('\n'.join(out) + '\n')
print('PREFS-OK 板管理索引已设为仅官方')
PYEOF

echo ""
echo "ALL-DONE 全部就绪（缓存目录: ${STAGING}）"
echo "下一步: 打开 Arduino IDE - 开发板管理器 - esp32 by Espressif - 版本选 3.3.12 - Install（不会出 GitHub）"
