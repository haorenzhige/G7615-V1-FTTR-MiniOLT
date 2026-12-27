# Userspace tools

AArch64 static helpers used by the G7615 V1 mini-OLT stack:

| File | Purpose |
|---|---|
| `g7615_ux3326_init_stage.c` | 从已验证的 1344 B 校准数据初始化 UX3326，分阶段写入并读回校验，异常回滚；开启阶段不直接打开激光，激光由 xpondrv 控制 |
| `g7615_ux3326_diag.c` | 只读 I2C 诊断：打印 UX3326 寄存器、校准 CRC、DDM（温度/电压/偏置/光功率） |
| `g7615_fpga_txoff.c` | 通过 `/dev/spidev1.0` 读取/写入 FPGA `0x4400`，写入安全关光值 `0x05`（`pondis_soft=1, txen=0, scren=1`） |
| `g7615_fpga_ploamd_deactivate.c` | 诊断用：向 FPGA 写入 PLOAM deactivate 辅助操作 |
| `g7615_tx_heartbeat.c` | 每 200 ms 调用 `/dev/peripheral` ioctl `0x39` 续期内核 TX lease；退出即停止续期，5 秒后自动关光 |
| `g7615_i2c_tool.c` | 受控 I2C 读写实验工具（仅用于 `0x60` UX3326，勿做宽地址扫描） |
| `g7615_pty_run.c` | 用 PTY 包装原厂 xpondrv，避免 stdout 全缓冲，并在日志达到上限时截断 |
| `g7615_miniolt_cal_extract.c` | 从本机 `/dev/mtd2` 的 JFFS2 节点提取 UX3326 校准数据，校验 CRC 后输出到 `/tmp/g7615-miniolt/bob_ux3326.bin` |

交叉编译：

```sh
make -C src/tools CC=<zwrt-toolchain>/bin/aarch64-openwrt-linux-musl-gcc
```

产物放入 ZWRT 构建树的 `files/usr/bin/`，开机启动时由 `g7615-miniolt-supervisor` 调用。
本目录不包含预编译二进制。
