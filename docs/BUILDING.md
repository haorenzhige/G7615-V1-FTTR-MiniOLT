# 构建与刷写指南

本仓库只包含适配源码、补丁、脚本与配置，不包含 ZTE 闭源运行时和每机校准数据。下面以 ZWRT 仓库的 **G7615 V1** 构建为例说明如何把本仓库的修改集成成一个可刷写的 `sysupgrade.bin`。

> 这是嵌入式底层适配，涉及 U-Boot、UBI、FPGA 和下行激光器。请先在可恢复的设备上操作，并保留完整的原厂 Flash / `mtd2` 备份。

## 1. 准备基础源码与工具链

- 推荐系统：Ubuntu 24.04（WSL2 也可以），至少 16 GB 内存和约 30 GB 空闲磁盘。
- 获取 ZWRT：

```sh
git clone https://github.com/fxfall/ZWRT.git
cd ZWRT
git checkout b3bbdd69ff3f9d1de95e8ab4d20d217a054fbe67
```

该提交对应系统显示版本 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6`，内核 **Linux 7.3.10**，目标板型 `zte_g7615`（ZX279132）。

按 ZWRT/OpenWrt 的常规流程安装 feeds、生成配置并完成第一次完整编译（至少编译出交叉工具链和内核构建树）。本项目实机验证过的关键配置项包括：

```text
CONFIG_TARGET_zte=y
CONFIG_TARGET_zte_zx279133=y
# 设备 profile: zte_g7615（具体符号名以所选 ZWRT .config 为准）
CONFIG_PACKAGE_luci-base=y
CONFIG_PACKAGE_luci-theme-design=y
CONFIG_PACKAGE_rpcd-mod-ucode=y
CONFIG_PACKAGE_ucode-mod-fs=y
CONFIG_USE_SSTRIP=y
```

本文假设构建树在 `~/ZWRT`，本仓库在 `~/G7615-V1-FTTR-MiniOLT`，请按实际路径替换。

## 2. 应用补丁

```sh
cd ~/ZWRT
git apply ~/G7615-V1-FTTR-MiniOLT/patches/0002-g7615-v1-dts-config.patch
cp ~/G7615-V1-FTTR-MiniOLT/patches/741-net-zx279133-zx279132-miniolt.patch \
   target/linux/zte/patches-7.3/
```

- `741-net-zx279133-zx279132-miniolt.patch`：启用 XMAC0/XPCS0/Uni-SerDes lane0，注册 `mini-olt`/`fttr0` netdev，建立 0x0701/0x0702/0x0703 帧路径；
- `0002-g7615-v1-dts-config.patch`：G7615 V1 的 DTS（mini-OLT 节点、I2C1、XPCS0、spidev 等）与内核配置差异。

应用后可用 `git diff --stat` 确认 DTS 和 `config-7.3` 已修改。

## 3. 加入根文件系统 overlay

本仓库的 `overlay/` 中是最终验证固件使用的文本文件（启动脚本、配置、LuCI 页面、ucode 后端、菜单和 ACL）。把它们合并进 ZWRT 的 target base-files：

```sh
cp -a ~/G7615-V1-FTTR-MiniOLT/overlay/. ~/ZWRT/target/linux/zte/base-files/
```

它会加入：

- `etc/init.d/g7615-miniolt`、`etc/init.d/g7615-fttr-ui` 以及 `etc/rc.d/` 开机软链；
- `usr/sbin/g7615-miniolt-supervisor`、`g7615-fttr-statusd`、`g7615-fttr-scan`；
- `/usr/share/luci/menu.d`、`/usr/share/rpcd/acl.d`、`/usr/share/rpcd/ucode/luci.zte_fttr`；
- `/www/luci-static/resources/...` 三个页面及 `api.js`、CSS；
- `/etc/config/g7615_miniolt`、`/etc/config/zte_fttr` 默认配置。

`overlay/README.md` 列出了这些文件的作用。

## 4. 准备闭源运行时、位流与编译产物

以下文件**不随仓库分发**，需要从你自己的 G7615 V1 原厂固件/设备中获取，并放到 ZWRT 顶层 `files/` 覆盖层中。顶层 `files/` 目录会在 `prepare_rootfs` 阶段最后复制，在 sstrip 之后覆盖 rootfs，因此能保留 `xpondrv` 的 `.symtab`（`minioltdebug` 调试查询依赖它）。

目标路径（在 `~/ZWRT/files/` 下）：

```text
usr/libexec/g7615-miniolt/xpondrv
usr/libexec/g7615-miniolt/minioltdebug
usr/libexec/g7615-miniolt/lib/*        # ld-linux.so.3、libc、libctsgw 等 ARM32 运行库
lib/firmware/fpga_firmware_zg.bin       # 你的 G7615 V1 使用的 ZG 位流
```

> 注意：本机实测正确的 FPGA 位流是 `fpga_firmware_zg.bin`，不是无后缀的 `fpga_firmware.bin`。原厂运行时/位流来自你的设备固件，请自行确认来源合法性与版本。

### 4.1 编译内核模块

先按 ZWRT 流程完成一次内核构建，拿到内核目录和交叉编译器（例如 `staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin`）：

```sh
export PATH=~/ZWRT/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.3.0_musl/bin:$PATH
KDIR=~/ZWRT/build_dir/target-aarch64_cortex-a53_musl/linux-zte_zx279133/linux-7.3.10

# GPIO 诊断模块
make -C "$KDIR" M="$PWD/src/kernel" ARCH=arm64 CROSS_COMPILE=aarch64-openwrt-linux-musl- modules

# peripheral 兼容层
make -C "$KDIR" M="$PWD/src/kernel/peripheral_compat" ARCH=arm64 CROSS_COMPILE=aarch64-openwrt-linux-musl- modules
```

`src/kernel/Makefile.bitbang` 与 `Makefile.warm` 分别是 FPGA 位操作加载器和 warm recovery 模块的 `obj-m` 配置：把它们复制为临时内核模块目录中的 `Makefile` 构建，或用 `make -C ... M=...` 时替换 `Makefile` 选择对应模块。将生成的以下模块放入 `files/lib/modules/7.3.10/`：

```text
g7615_gpio_probe.ko
g7615_bitbang_loader.ko
g7615_peripheral_compat.ko
```

`g7615_warm_recovery.ko` 只在需要进入 Syzygy Web Recovery 时临时加载，不需要内置到系统。

### 4.2 编译 AArch64 工具

```sh
STAGING_DIR=~/ZWRT/staging_dir/target-aarch64_cortex-a53_musl \
make -C src/tools CC=aarch64-openwrt-linux-musl-gcc
mkdir -p ~/ZWRT/files/usr/bin
cp g7615_ux3326_init_stage g7615_ux3326_diag g7615_fpga_txoff \
   g7615_fpga_ploamd_deactivate g7615_tx_heartbeat g7615_i2c_tool \
   g7615_pty_run g7615_miniolt_cal_extract \
   ~/ZWRT/files/usr/bin/
```

必要时在工具链中确认静态 musl 库、`zlib` 与 `libm` 可用。`src/tools/README.md` 说明各工具用途。

### 4.3 关键模块与闭源文件放置清单

最终顶层 `files/` 覆盖层至少应包含：

```text
files/lib/firmware/fpga_firmware_zg.bin
files/lib/modules/7.3.10/g7615_gpio_probe.ko
files/lib/modules/7.3.10/g7615_bitbang_loader.ko
files/lib/modules/7.3.10/g7615_peripheral_compat.ko
files/usr/bin/g7615_ux3326_init_stage
files/usr/bin/g7615_ux3326_diag
files/usr/bin/g7615_fpga_txoff
files/usr/bin/g7615_fpga_ploamd_deactivate
files/usr/bin/g7615_tx_heartbeat
files/usr/bin/g7615_pty_run
files/usr/bin/g7615_miniolt_cal_extract
files/usr/libexec/g7615-miniolt/{xpondrv,minioltdebug,lib/...}
```

此外，内核/网络模块（如 `npu.ko`、`npu-pon.ko`、`fnoffload.ko`、`zx279133-ge.ko`）必须与本项目的内核补丁、内核配置和 7.3.10 内核一致。不要混用其他版本的内核模块；如果修改了内核/网络源码，请让构建系统重新编译对应模块。

> 最终实机固件中，为了避免默认 `sstrip` 破坏原厂 `xpondrv`/`minioltdebug` 符号表，`files/` 中放置的是旧版可工作镜像里未 strip 的原厂二进制；其余通用内核模块也与该可工作镜像保持一致。重新从干净上游构建时，请以你能够启动并注册 G1610 的基础固件模块为基准进行对比验证。

## 5. 编译完整固件

首次构建用：

```sh
cd ~/ZWRT
env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    FORCE_UNSAFE_CONFIGURE=1 make -j$(nproc)
```

产物位于：

```text
bin/targets/zte/zx279133/zwrt-zte-zx279132-zte_g7615-squashfs-sysupgrade.bin
bin/targets/zte/zx279133/zwrt-zte-zx279132-zte_g7615-initramfs.itb
```

验证镜像内是否包含 overlay、C 工具、模块、vendor 运行时：

```sh
# 解包 sysupgrade tar
tar -tf ...-sysupgrade.bin
# 解包 root（UBI）并列出 rootfs 内容可用 ubireader_extract_images + unsquashfs
```

必要时在设备上只校验、不写入：

```sh
sysupgrade -T -v /tmp/your-sysupgrade.bin   # 期望退出码 0
```

## 6. 刷写

### 方式 A：Syzygy Web Recovery（实机验证路径）

前提：设备已安装 Syzygy M6.19-OPEN 或兼容 U-Boot，分区布局为 `prod-single-104`。

1. 进入恢复页（可用设备现有系统的 warm recovery 或其他已授权方式），把电脑设置为 `192.168.113.108/24`，打开 `http://192.168.113.1/status`，确认 `layout=prod-single-104`；
2. 上传镜像：
   ```sh
   curl -sS -F "file=@your-sysupgrade.bin" http://192.168.113.1/upload
   ```
   确认返回 `kind=SYSUPGRADE-TAR`、`bundle_valid=true`、SHA256 与本地一致；
3. 原子刷写并重置 overlay：
   ```sh
   curl -sS -X POST "http://192.168.113.1/flash-combo?confirm=<sha256前8位>&reset_data=1"
   ```
   期望返回 `ok:true`，并核对 `rootfs.pages_verified`、`kernel.pages_verified`；
4. `curl -sS -X POST http://192.168.113.1/reboot`，将电脑改回 `192.168.1.246/24` 或 DHCP；等待约 30–40 秒后访问 `http://192.168.1.1/`。

### 方式 B：LuCI「备份与更新 → 更新固件」

对于已运行本系列 ZWRT 且 U-Boot 为 Syzygy 的设备，可直接在 LuCI 的固件更新页选择 `sysupgrade.bin`。此路径调用标准 `sysupgrade`，平台脚本支持 `prod-single-104` 双 UBI 布局。首次使用前建议在设备上用 `sysupgrade -T -v` 验证镜像；是否保留配置取决于页面选项（不保留配置会清空 overlay 与 root 密码）。

## 7. 启动后验证

```sh
cat /tmp/g7615-miniolt/service.log
cat /tmp/g7615-miniolt/ui_status
ubus -S call luci.zte_fttr get_dashboard
ping -c 3 192.168.1.190
```

期望看到：

- `service.log` 有 `cal_extract` 成功、`xpondrv started`；
- `ui_status` 中 `xpondrv=1`、`heartbeat=1`、`supervisor=1`、`online=1`、`cal_ok=1`、`ddm_ok=1`；
- `onus[0].online=true`，状态为 `O5 · OMCI 就绪`；
- `fttr0` 已加入 `br-lan`，G1610 可 ping 通；
- 浏览器打开 `http://192.168.1.1/cgi-bin/luci/admin/network/zte-fttr/overview` 正常显示。

## 8. 安全停止与恢复

- 临时停止下行：`/etc/init.d/g7615-miniolt stop`（会关闭 1490nm 下行 TX 并停止 supervisor/xpondrv/心跳）；
- 只查看参数/状态：`ubus -S call luci.zte_fttr get_dashboard`、`/usr/bin/g7615_ux3326_diag ...`；
- 恢复上一个可用固件：进入 Syzygy Web Recovery 重新上传并刷写你之前备份的 sysupgrade；原厂完整备份不要覆盖 `parameter tags`（mtd2）。
- 不要手动改 `p0-9/p0-10` 为 PWM mux，不要盲写未知寄存器，不要在未加载 TX lease/心跳保护的情况下让原厂 xpondrv 直接控制激光。
