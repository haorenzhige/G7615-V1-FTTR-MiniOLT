# G7615 V1 下行 FTTR mini-OLT（开源源码）

面向 **ZTE ZXHN G7615 V1（ZX279132 + Xilinx XC7A100T FPGA + UX3326 BOSA）** 的 OpenWrt/ZWRT 下行 GPON mini-OLT 适配与 **G7615AV5 风格「FTTR 全光组网」LuCI 页面**。

本项目基于 [fxfall/ZWRT](https://github.com/fxfall/ZWRT) `next` 分支
`b3bbdd69ff3f9d1de95e8ab4d20d217a054fbe67`（系统版本 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6`，Linux 7.3.10）开发，
并在 G7615 V1 + ZTE G1610 实机上验证。

> 这是一个社区逆向 / 实验性项目，不是 ZTE 官方固件。请先阅读“硬件与固件前提”和“已知限制”。

## 已实现功能

- **FPGA mini-OLT**
  - 从原厂 `g7615_gpio_probe` 诊断模块临时读取真实 `DONE`；
  - 通过 `g7615_bitbang_loader` 使用原厂 slave-serial 时序加载 `fpga_firmware_zg.bin`；
  - 内核网络补丁启用 `XMAC0/XPCS0/Uni-SerDes lane0`，对接 FPGA 的 `hw_port5`。
- **下行数据面**
  - `mini-olt` netdev 承载 `0x0701/OMCI` 与控制面；
  - `fttr0` netdev 使用 `0x0702/GEM256` 软件桥接，并自动加入 `br-lan`；
  - G7610/G1610 从光猫 LAN/管理流量与主网关 LAN 二层互通。
- **UX3326 光模块**
  - 启动时从本机 `mtd2`（parameter tags）提取设备唯一的 1344 B UX3326 校准数据，不走网络、不嵌入他机校准；
  - 分阶段写入静态校准参数，读取真实 DDM（温度、电压、偏置、1490nm 光功率）；
  - 通过内核兼容层提供 TX 安全租约：心跳或 `xpondrv` 退出后约 5 秒内强制关光。
- **原厂 ARM32 xpondrv**
  - 在 G7615 V1 上运行原厂 `xpondrv`，负责 OMCI/PLOAM 与 G1610 注册；
  - 自动发现从光猫，G1610 实测进入 `O5 · OMCI 就绪`。
- **FTTR 全光组网 LuCI 页面**
  - `概览与光纤拓扑`：总览统计、端到端 SVG 拓扑（局端 OLT → G7615 V1 → 分光器 → 从光猫）、从光猫列表、节点详情/别名/型号编辑；
  - `从光猫准入与业务`：V1 服务启停、`fttr0` 自动桥接与功能边界说明；
  - `光路遥测与诊断`：真实 UX3326 DDM 与从光猫状态表。
  - 只读状态采集器 `g7615-fttr-statusd` 每约 5 秒刷新 `/tmp/g7615-miniolt/ui_status`。
- **下行服务自启动**
  - `g7615-miniolt` procd 服务：加载 FPGA → 提取校准 → 初始化 UX3326 → 加载兼容层 → 桥接 `fttr0` → 启动心跳与 `xpondrv`；
  - 任一步失败不会启动 `xpondrv`，也不会打开下行 TX。

## 架构概览

```text
上行 PON（运营商 OLT）
        │
        ▼
G7615 V1（ZWRT / Linux 7.3.10）
  ├─ ZX279132 主控
  ├─ XC7A100T FPGA ── XMAC0 / XPCS0 / Uni-SerDes lane0 ── NPPT hw_port5
  ├─ UX3326 OLT BOSA ── I2C1 0x60（1490nm 下行 + DDM）
  ├─ ARM32 xpondrv（OMCI/PLOAM） ── mini-olt（0x0701）
  └─ fttr0（0x0702/GEM256） ── 软件桥接 ── br-lan
        │
        ▼
分光器 → 中兴 G1610 等从光猫
```

## 仓库结构

| 路径 | 内容 |
|---|---|
| `patches/741-net-zx279133-zx279132-miniolt.patch` | ZX279132 mini-OLT 内核网络补丁（XMAC0/XPCS0、mini-olt/fttr0 数据面） |
| `patches/0002-g7615-v1-dts-config.patch` | G7615 V1 DTS 与内核配置差异（相对 ZWRT `b3bbdd69`） |
| `src/kernel/` | 内核模块源码：GPIO 诊断、GPIO 位操作 FPGA 加载、warm recovery、peripheral 兼容层及调试模块 |
| `src/tools/` | AArch64 用户态工具源码：UX3326 初始化/DDM、FPGA 关光、TX 心跳、校准提取、PTY 日志包装等 |
| `src/probes/` | 调试/探测工具源码（非生产必选，供进一步逆向参考） |
| `src/ui/luci-app-zte-fttr/` | 适配后的 LuCI 包（前端 + ucode 后端 + 菜单/ACL + 测试） |
| `overlay/` | 可直接叠加到 ZWRT 构建树的根文件系统文本文件（启动脚本、配置、网页/ucode） |
| `docs/BUILDING.md` | 从 ZWRT 源码构建完整固件的步骤 |
| `docs/TECHNICAL_NOTES.md` | 逆向与实机验证技术记录（已脱敏，较长） |
| `docs/PROBES.md` | 早期探测工具说明 |
| `scripts/` | 辅助测试脚本（浏览器验证、首次启动设置 root 密码） |

## 硬件与固件前提

- 目标硬件：**ZTE ZXHN G7615 V1（ZX279132，256 MiB SPI-NAND，外置 XC7A100T FPGA + UX3326 BOSA）**。
- 完整持久固件要求：
  - 已安装 **Syzygy M6.19-OPEN（或兼容版本）U-Boot**；
  - 分区布局 **`prod-single-104`**（kernel FIT + rootfs UBI + 独立 rootfs_data UBI）。
- 不要在原厂 U-Boot / 原厂分区的机器上直接刷本项目构建的 sysupgrade 镜像。
- 刷写前请自行备份整片 Flash 以及 `parameter tags`（mtd2）等工厂数据；**不要擦除或覆盖 mtd2**，里面包含每机唯一的 UX3326 校准和序列号信息。

## 重要：本仓库不包含的内容

为了不重新分发第三方闭源软件和个人设备数据，本仓库**不包含**：

- ZTE 原厂 ARM32 `xpondrv`、`minioltdebug`、`lib/` 下的 vendor 运行库；
- ZTE 原厂固件、`fpga_firmware_zg.bin` 位流文件、UX3326 原厂固件/配置工具等二进制；
- 任何设备的 Flash 备份、`bob_ux3326.bin` 校准、序列号/密码；
- 从原厂固件提取的 rootfs 和内核。

构建完整固件时，需要从**你自己设备对应的原厂固件**中提取这些文件，或自行实现替代实现。详见 [docs/BUILDING.md](docs/BUILDING.md)。

## 构建与刷写

完整构建步骤（克隆 ZWRT、应用补丁、放置 overlay、准备本机原厂运行时、编译工具、生成 sysupgrade）见：

- [docs/BUILDING.md](docs/BUILDING.md)

刷写方式：

1. 已安装 Syzygy U-Boot 的设备进入 Web Recovery（`http://192.168.113.1/`），使用 `/upload` 上传 `sysupgrade.bin`，再用 `/flash-combo?confirm=<sha256前8位>&reset_data=1` 刷入并重启；
2. 或设备已经正常运行本系列 ZWRT 固件时，在 LuCI「备份与更新 → 更新固件」中选择 `sysupgrade.bin` 进行标准 `sysupgrade` 升级（本类设备的 `platform.sh` 支持 `prod-single-104` 双 UBI 布局；首次刷写前建议先做 `sysupgrade -T` 校验）。

刷后首次启动 root 密码为空，请立即设置密码。G1610 无需刷机，接上下行光口后会自动发现并注册；从连接/上电到进入 O5 通常约 30–60 秒。

## 已验证事实与已知限制

**已实机验证：**

- FPGA 位流加载成功、`DONE=1`；
- UX3326 每机校准从本机 mtd2 提取并初始化成功，DDM 读数正常（约 24 mA / +3.6 dBm，具体随温度和校准变化）；
- `fttr0`（0x0702/GEM256）软件桥接可用；
- G1610 注册进入 O5/OMCI 就绪并可双向转发（约 1 ms 内延迟）；
- 断电重启后整套服务自动恢复。

**已知限制：**

- 当前仅验证单台下挂 ONU、固定 `GEM 256`；多从光猫/GEM 动态映射尚未实现；
- 当前 V1 mini-OLT 软件栈不提供每从光猫收光、OLT 突发收光、光纤测距读取，页面明确显示 `--`；
- AV5 页面的 LOID 认证、SN 白名单、管理 VLAN、DBA 策略、IPTV VLAN、从光猫隔离/重启等功能在 V1 固件中未实现；
- 开发机没有接入运营商上行光纤，因此“上行 PON + 下行 mini-OLT 同时工作”的场景未实机验证；
- OMCI 状态中 `almSyncSucc=0`，但 O5、MIB、业务转发和冷启动均正常；
- 测试中 `xpondrv` 仍会周期性输出 `ioctl failed!`（兼容层未模拟 SFP EEPROM 0x17/0x18 访问），不影响 O5/OMCI/数据转发；
- 原厂 ARM32 `xpondrv` 与运行库仅用于硬件兼容研究；对外分发前请自行确认授权与当地法律。

## 致谢与许可

- 基础系统与构建框架：[fxfall/ZWRT](https://github.com/fxfall/ZWRT)（基于 ImmortalWrt/OpenWrt，GPL-2.0-only）；
- 上游 FTTR 页面包：ZWRT 仓库内 `package/zte/luci-app-zte-fttr`；
- 本项目源码采用 **GPL-2.0-only**，见 [LICENSE](LICENSE) 与 [NOTICE.md](NOTICE.md)。

欢迎提交 Issue / PR 改进：多 ONU、动态 GEM/T-CONT、光链路遥测、原厂运行时接口完善等。
