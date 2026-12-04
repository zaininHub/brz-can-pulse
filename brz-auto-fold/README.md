# brz-auto-fold — 锁车自动收后视镜 + 自动升窗

2026 款 Subaru BRZ（ZD8 二代）锁车后自动收折后视镜 + 自动升窗。方案：**独立 ESP32-C3 小板**，装驾驶门板内，模拟原厂按键触点（3 线），一二代车型通用；**不走 CAN**（车身控制 CAN 不可迁移），与 `brz-can/` **电路完全独立**（施工窗口与 `brz-audio-soundproof`/`brz-can/display` 重叠，见方案书）。

- 完整方案书（BOM / 脚位 / 状态机 / 防夹安全要点）：[docs/brz-auto-fold-solution.md](docs/brz-auto-fold-solution.md)
- 状态：**M0 方案定稿**（2026-12-02）。固件未开始；M1 时创建 `brz-auto-fold.ino`（Arduino 草图与文件夹同名）、`config.h`、`wiring.md`。
