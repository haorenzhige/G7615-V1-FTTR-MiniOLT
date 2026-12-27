# G7615 V1 下行 FTTR（XC7A100T + UX3326）离线逆向笔记

> 状态：第一阶段（离线取证与驱动流程还原）。尚未向当前 ZWRT 设备写入任何内容。

## 1. 原厂备份结构与提取结果

- `mtd7_kernel1.bin`（本机原厂 kernel1 槽，48 MiB）：
  - `0x000000..0x520000`：加密/压缩的原厂内核容器，无可直接识别的 FIT 头。
  - `0x520000..0x2AE0000`：JFFS2 rootfs1（与 sysfs `mtd12` 的 offset/length 完全对应）。
- `mtd9_framework.bin`：SquashFS LE，可正常 `unsquashfs`；内容主要是 `ufw` 前端资源，与 FPGA 无关。
- `mtd11_plugin_data_full.bin`（四块拼接，104 MiB）：UBI。`ubi_reader` 只提取出目录骨架，提取不完整；不影响下面 `kmodule` 的发现。
- rootfs 内 `/kmoduletmp/kmodule.img`：SquashFS XZ，解包后得到原厂实际内核模块目录。

提取工具与产物：

- `extracted/rootfs1/`：Jefferson 解包的 JFFS2。
- `extracted/kmodule/`：`kmodule.img` 解包结果，含固件位流和 `.ko`。
- `extracted/framework/`：mtd9 解包结果。
- `logs/artifacts_sha256.txt`：位流与关键模块 SHA-256。
- `logs/fpga_download.disasm.txt`：Capstone 反汇编 + 重定位注释。

## 2. 关键文件

| 文件 | 大小 | SHA-256 |
|---|---:|---|
| `fpga_firmware.bin` | 3,825,788 | `887b2c80aebcf624c77925ed047aaf30779729cad6ad0d832a436ed71f4d6706` |
| `fpga_firmware_zg.bin` | 3,789,476 | `fcf018af2582e83d19a56c2107a320d3cc4a9897491357b830a956ee4ac114d1` |
| `fpga_firmware_zg_5.bin` | 3,789,476 | `62c9cec616800a5a4b390a46bb32fa4502e6d91e9b88941db1521c2d0052cf5d` |
| `fpga_download.ko` | 12,528 | `ed78b09efedfb9da9cf752f891645023220adba5144ad27953b8b29a9b9606f3` |
| `UX3326.ko` | 35,488 | `b3d74dd315ae36cb6960a01cdd82e688643f1ea04bccd7115472a01f26229a7e` |

- `fpga_firmware.bin` 是原始 Xilinx 7-series `.bin`：`0x20` 为 `000000BB 11220044`，`0x2C` 起为 `FFFFFFFF AA995566` 同步字。
- `fpga_download.ko`、`UX3326.ko`、`peripheral.ko`、`gpondrv.ko` 等均为 **AArch64、Linux 4.19.136、未 strip** 的 ELF relocatable。
- 用户态是 ARM32 EABI5：`bin/fpga`、`bin/ux3326_proc`、`bin/bobolt_test`、`bin/minioltdebug`、`lib/libminiolt.so` 等。

## 3. 原厂启动顺序

`etc/rcS.d/S43BSPDriver`：

```sh
Xlinx2ZG=`setmac 2 2855 | busybox awk '{if(NR==2) print $1}'`
RegionCode=`cat /userconfig/flag_type | grep current | sed ...`
if [ "$Xlinx2ZG" == "31" ]; then
  if [ "$RegionCode" == "0" ] || [ "$RegionCode" == "309" ]; then
    insmod /kmodule/fpga_download.ko xlinx2ZG5=1
  else
    insmod /kmodule/fpga_download.ko
  fi
else
  insmod /kmodule/fpga_download.ko
fi
insmod /kmodule/bspdriver.ko
rmmod fpga_download.ko
```

`etc/rcS.d/S99modules` 随后先执行 `/bin/ux3326_proc`，再加载 `UX3326.ko`、`peripheral.ko` 等。

本机原厂区域码 `flag_type=332`，不满足强制 `xlinx2ZG5` 条件；板上是可编程的 Xilinx XC7A100T，因此推断走标准 `fpga_firmware.bin`（仍需实机 `/proc/capability/fpgatype` 或 `zte_get_fpga_type()` 返回值最终确认）。

## 4. `fpga_download.ko` 还原

模块参数：

- `xlinx2ZG5`：bool，位于 `.bss+0x18`；非 0 时强制选 `fpga_firmware_zg_5.bin`。
- `debugsw`：int，位于 `.bss+0x08`，默认 0。仅当 `debugsw == 1` 时 `SendDataByGpio()` 走另一条直接写 GPIO 映射寄存器逐位输出的调试分支；正常启动不走这条。

`.bss` 布局：

- `+0x00`：缓存的 `struct spi_device *`（`pspidev`）。
- `+0x08`：`debugsw`。
- `+0x10`：`fgpa_reg = get_gpio_base() + 0x40`。
- `+0x18`：`xlinx2ZG5`。
- `+0x20`：`fpga_gpio_ctrl = get_gpio_base()`。

### 4.1 `fpgadownload_init`

1. 对 GPIO 63 调用三次 `zte_gpio_set_value`：`1 → 0 → 1`，每次间隔约 `0x418958` 的 `__const_udelay` 计数。这与 Xilinx PROGRAM_B 复位/释放时序相似。
2. 记录 `get_gpio_base()` 及 `+0x40` 指针。
3. 调用 `FpgaUpdateFirm()`。
4. 若返回值非负，再读 GPIO 28（`zte_gpio_get_value(0x1c)`）；等于 1 打印 `download success`，否则 `download failed`。GPIO 28 很可能是 FPGA DONE。

### 4.2 `FpgaUpdateFirm`

1. `type = zte_get_fpga_type()`：
   - `type == 2` → `/kmodule/fpga_firmware_zg.bin`
   - `type == 3` → `/kmodule/fpga_firmware_zg_5.bin`
   - 其他 → `/kmodule/fpga_firmware.bin`
2. 若 `xlinx2ZG5 != 0`，强制 `/kmodule/fpga_firmware_zg_5.bin`。
3. `filp_open` + `kernel_read/vfs_read` 读入整份位流；大小上限 `0x800000`（8 MiB），用 `vmalloc` 分配。
4. 尾部补 0 后调用 `SendDataByGpio(buf, len)`。
5. 成功后 `vfree` 返回 0。

### 4.3 `spi_writebs(buf, len)`

- 首次调用通过 `sprintf(name, "spi%d.0", 1)` → `"spi1.0"`，再 `bus_find_device_by_name(&spi_bus_type, NULL, name)` 找 SPI 设备并缓存。
- 保存 `spi_device->max_transfer_size`（偏移 `0x2e8`），临时设为 `0x02000000`。
- 以每块最多 `0x400` 字节构造 `spi_transfer`（`tx_buf=buf+offset`、`len=chunk`、`speed_hz` 等），循环 `spi_sync()`。
- 恢复原 `max_transfer_size`。

**结论：正常路径并非逐位 GPIO 吐位流，而是先用 pinmux 配置 SPI1 引脚，再通过 Linux SPI 框架把整份位流发送给 FPGA。** `SendDataByGpio` 名称是历史命名；只有 `debugsw=1` 才走 GPIO 逐位调试路径。

### 4.4 `SendDataByGpio` 的 pinmux 操作

- `x19 = get_pinmux_base()`，即 pinmux 寄存器基址；`w21=len`，`x23=buf`。
- 先调用 `ns_counter_read()` 记起始时间。
- 读取全局 `product_vid`（原厂 bspdriver 导出；本机候选 117/0x75），用两段位掩码判断走哪组引脚：
  - 当内部比较 `w1 <= w0` 时，先编程 `pinmux[0]`：设置 `0x3618` 位（清 `~0x3618` 后 OR）。
  - `product_vid == 0x79` 或 `0x7f` 时跳过后续 pinmux[4] 调整。
  - 否则读 `pinmux[4]`，先清 `0xf01fffff` 位；SPI 发送完成后，再 OR `0x09600000` 写入，并恢复 `pinmux[0]` 原值。
  - `(product_vid & ~2) == 0x31`（即 0x31/0x33）时额外通过 GPIO 2 做一次约 101 次循环的延时/脉冲。
- 无论哪条正常分支，核心都是 `spi_writebs(buf, len)`。

`decode_fpga_vid.py` 可复现各 `product_vid` 的分支；对 117/0x75：`prog_pinmux0=True, skip_pinmux4=False, tail_gpio2=False`。

## 5. 其他相关组件

- `UX3326.ko`：未 strip，函数包括 `init_UX3326`、`bob_init`、`func_reset`、`func_read_reg(s)`、`func_write_reg(s)`、`func_iic_control`、`save_cfg_to_flash`、`WriteConfigFile`、`bob_ioctl` 等；依赖外部 `bob_i2c1_readb/writeb`、`bosa_i2c1_readb/writeb`、`bsp_ux3326_reset`。
- `peripheral.ko`：导出 `/dev/peripheral`，`pph_drv_ioctl` 支持 I2C/SPI/MDIO 读写，GPL。
- `libminiolt.so`：通过 `/dev/peripheral` ioctl 访问，读 `/proc/capability/fpgatype`、`/proc/tempsensor`；导出 `CM_GET_PONDRV_MiniOlt_Type/Status/Temp/Uid/TXDisable`、`miniolt_reg_read/write`、`miniolt_i2c_read/write`。
- 原厂 `bin/fpga`：打开 `/dev/fpga`，用法 `fpga -r|-w [module 0:pon 1:pp 2:switch 3:crm] [reg] [data]`，说明另有一个 `/dev/fpga` 寄存器访问驱动（可能为 bspdriver/plat_132 提供），是后续控制 FPGA 内部 OLT 模块的接口线索。
- 原厂 `etc/BOB_UX3326.bin` 1344 B；`bin/ux3326_proc` 字符串含 `bob_ux3326`，应与校准参数提取/加载有关。

## 6. 在 ZWRT 上复用的难点与候选方案

难点：

1. 原 `.ko` 针对 4.19.136，有 vermagic/内核 ABI/结构体布局差异，且依赖原厂导出符号（`get_pinmux_base`、`get_gpio_base`、`zte_gpio_*`、`product_vid`、`zte_get_fpga_type`、`ns_counter_read`、`spi_writebs` 等）。不能直接 insmod。
2. 需要确认 ZWRT 7.3 的 DTS 是否启用了对应 SPI1 控制器、pinmux 当前由谁管理、GPIO 63/28/2 的编号与可访问性。
3. 位流加载只是让 FPGA 配置成功；之后还要驱动 UX3326 并实现/移植 OLT 控制面（原厂 `libminiolt`/`cspd` 等或重写）。

候选 PoC 路线（按侵入性从低到高）：

- **P0（离线）**：完成 `UX3326.ko`/`peripheral.ko`/`libminiolt.so` 接口清单；检查 ZWRT 设备树与内核符号。
- **P1（用户态位流加载器）**：不改内核，在 ZWRT 上通过 `/dev/mem`/`gpiochip`/`spidev`（若可用）复刻 GPIO63 复位 + SPI1 写入 `fpga_firmware.bin`，观察 GPIO28 DONE、`/proc/capability/fpgatype`、下行光模块 I2C 是否出现。风险主要限于下行 FTTR 部分。
- **P2（内核 shim/重写）**：如无 spidev，则写一个面向 ZWRT 7.3 的 out-of-tree 小模块，只实现 pinmux/SPI 写位流和 DONE 检查，不加载原二进制，也不触碰启动/上行 PON。
- **P3（UX3326 控制）**：把 UX3326 的 i2c/寄存器初始化在 ZWRT 上跑通。
- **P4（OLT 协议）**：以 `libminiolt`/原厂驱动寄存器语义为参考，接入或重写 OLT 管理，最后实机用 G1610 验证。

## 7. 当前未完成/风险

- 尚未在 ZWRT 上执行任何 FPGA 配置、GPIO 写入或模块加载。
- 实机 root 登录凭据已变更，本轮只能离线推进；P1 开始需要当前 root 权限或用户在场配合。
- 原厂驱动依赖、SPI1 在 ZWRT 的可用性、UX3326 与 OLT 协议移植量都还是未知数，不能保证最终 G1610 稳定上线。

## 8. ZWRT 7.3 侧的有利条件（第二轮补充）

从上游 `fxfall/ZWRT` 的 `next` 分支核对到：

- `target/linux/zte/patches-7.3/110-pinctrl-zx279133.patch` 已包含 ZX279132/133 pinctrl，且定义了 `ssp0` 功能组，引脚为 **p1-0 ~ p1-4**（正好 5 根：CLK/CS/数据等），并明确禁止把 ZX279132 的 p0-9/p0-10 配成 PWM/I2C（会触发 PMIC UVLO 硬复位）。
- `target/linux/zte/patches-7.3/181-spi-zx279133-ssp.patch` 已包含一个 PIO 模式的 `spi-zx279133-ssp` 控制器驱动，compatible 为 `zte,zx279133-ssp`，支持 `spi_controller`、FIFO 16 深度、最大 100ms 超时等。
- 但当前 `zx279132-zte-g7615.dts` 里只看到 `&spifc`（SPI-NAND），没有 `ssp0`/FPGA 节点，也没有 `zte-fttrd` 资源。也就是说 ZWRT 内核已经具备部分底层积木，但板级 DTS 没把下行 SSP 引脚/控制器实例化。
- 已下载供核对的参考文件位于 `ref/`：`zx279132-zte-g7615.dts`、`110-pinctrl-zx279133.patch`、`120-gpio-zx279133.patch`、`181-spi-zx279133-ssp.patch`。

这提高了 P1/P2 的可行性：无需从零写一个 GPIO 位操作的 Xilinx 配置器，可以优先考虑把 FPGA 当作 `spi1.0` 的 SPI 从设备，用 ZWRT 已有 SSP 驱动的 PIO 路径或一个小内核模块发送 `fpga_firmware.bin`；原厂 `spi_writebs` 的逻辑本质上也是分块（≤0x400 字节）`spi_sync`。

仍需确认/已经确认的点：

1. **已确认当前固件配置未启用**：`next@b3bbdd69` 的 `target/linux/zte/zx279133/config-7.3` 中 `CONFIG_SPI_ZX279133_SSP` 和 `CONFIG_SPI_SPIDEV` 都是 `is not set`；`CONFIG_GPIO_SYSFS=y`、`CONFIG_GPIO_SYSFS_LEGACY=y`、`CONFIG_PINCTRL_ZX279133=y`、`CONFIG_GPIO_ZX279133=y`。所以官方当前固件不能直接做 SSP 位流加载，必须自编测试内核/固件。
2. G7615 V1 上 FPGA 的复位/配置引脚究竟是哪些 GPIO、是否与 `p1-0..p1-4` 一致仍未实机确认；目前只确定原厂代码操作了 GPIO63（复位候选）、GPIO28（DONE 候选）、GPIO2（个别 product_vid 的尾脉冲）。原厂延时参数已算清：`__const_udelay(0x418958)` 即约 1 ms/次，GPIO63 每段循环 10 次 = 10 ms；GPIO2 特例为 100 ms。
3. ZWRT 的 pinctrl/gpio 驱动没有原厂的 `get_pinmux_base` 等导出；最可能路线是自编 DTS/内核选项，而不是加载原厂 `.ko`。

## 9. 第三轮：自定义 PoC 源码与补丁（仍未实机刷写）

已在 `ref/ZWRT-src`（`next@b3bbdd69` 稀疏工作树）中做了实验性修改，并导出为可审阅补丁 `patches/0001-g7615-v1-experimental-ssp-spidev.patch`：

- `CONFIG_SPI_ZX279133_SSP=y`；
- `CONFIG_SPI_SPIDEV=y`；
- G7615 V1 DTS 末尾启用 `&ssp0`，挂 `rohm,dh2228fv` 的 `fpga_cfg: spidev@0`，`spi-max-frequency=<1000000>`，沿用 `ssp0_pins` p1-0..p1-4 与 mode0 默认。

配套用户态程序 `poc/g7615_fpga_loader.c`：

- 通过 sysfs 动态定位 ZX279132 gpiochip（避免硬编码动态 gpiolib base）；
- GPIO63 高/低/高各 10 ms（对应原厂）；
- 将 3.8 MB 位流以 ≤16 B 的 spidev 写循环发送（当前 SSP PIO 驱动 FIFO=16 B、单 transfer/message 限制）；
- 轮询 GPIO28 判定 DONE，返回 `PASS/FAIL`；
- 支持 `--check-only`、`--reset-only`、`--no-reset`、手动 GPIO 编号、速率覆盖。

编译验证：源码用 host gcc `-Wall -Wextra` 无警告；用 `aarch64-linux-gnu-gcc -Os -s -static` 生成 AArch64 静态 ELF `poc/g7615_fpga_loader`（597,944 B，SHA-256 `baff748e1fafbf1034d5d2d5af4770ec08a04bebf70dab6099e6b9e6c4d158f0`）。仅完成交叉编译与补丁 `git diff --check`，**未构建整机固件、未运行于实机**。

使用与假设详见 `poc/README.md`。下一个真正里程碑需要：把补丁合入自定义 ZWRT 构建（或代码合入上游构建工作流），得到带 SSP/spidev 的固件，实机先跑 `--check-only` / `--reset-only`，再试位流加载并看 DONE 是否拉高。

## 10. 第四轮：pinmux 常量对照（提高 p1 引脚假设可信度）

`decode_pinmux_constants.py` 按 ZWRT `110-pinctrl-zx279133.patch` 里 ZX279132 的 72 脚位域表解码了原厂 `SendDataByGpio` 对 pinmux word1（bank1 = p1-0..p1-9）的写操作：

- bank1 的 GPIO 默认复用值：p1-0..p1-4 为 `[3,3,1,1,3]`，p1-5..p1-7 为3，p1-8 为1，p1-9 为2；SSP0 功能对 p1-0..p1-4 的复用值是 **0**。
- 原厂在 SPI 发送前执行 `pinmux[1] &= 0xf01fffff`，即只清掉 bits21..27，也就是 **p1-7、p1-8、p1-9** 三个脚；发送完成后 `pinmux[1] |= 0x09600000`，解出的值恰好是 `p1-7=3, p1-8=1, p1-9=2`，**正好是这三个脚的 GPIO 复用值**，与“发送结束后恢复 GPIO 模式”吻合。
- 原厂没有显式改写 p1-0..p1-4 的低位域，这与它们上电/启动后已处于 SSP0 默认模式（复用值0）相符；ZWRT 的 `ssp0_pins` 在 `&ssp0` 启用时也会明确把 p1-0..p1-4 写成0。

这条证据显著增强（但不等于100%证明）原厂 `spi1.0` 位流通道就是 ZX279132 的 SSP0 / p1-0..p1-4。仍建议实机先只读核对 pinmux 寄存器、GPIO DONE，并最好用逻辑分析仪确认 SPI 信号再写 FPGA。

## 11. 下一阶段可复用的开源代码：`zte-fttrd/src/ux3326.c`

检查了同版本上游源码 `package/zte/zte-fttrd/src/ux3326.c`（约 34 KB）：

- 已经反向实现出与原厂 `UX3326.ko` 一致的 **reflected IEEE CRC32_LE**（`0xedb88320`），用于读取/校验 UX3326 校准文件。
- 有完整的用户态 I2C 寄存器读写、DDM 光功率/温度采样、LUT 温度补偿、静态初始化表加载、`ux3326_init()/poll_ddm_and_lut()/close()`。
- 它用 `linux/i2c-dev.h` 的 `I2C_RDWR` ioctl；校准数据读取有 `/etc`、`/tmp/bob_ux3326.bin` 等路径回退。
- 当前局限：`ux3326_find_i2c_bus()`/`ux3326_detect_chip()` 通过 ZX279201 伴随芯片的 DT phandle/子节点找 I2C 总线，复位也走 ZX279201 GPIO；G7615 V1 没有该 ASIC，需要让它在 V1 上直接使用原厂 UX3326 对应的 I2C1（原厂 `UX3326.ko` 使用 `bob_i2c1_readb/writeb`、`bosa_i2c1_*` 和 `bsp_ux3326_reset`），并核对 I2C 地址、复位 GPIO 和 p0 引脚复用。

因此后续工作可分成两个相对独立的移植面：

1. **XC7A100T 配置 + FPGA OLT 寄存器访问**（当前 PoC 的目标，无开源驱动可抄）；
2. **UX3326 光模块控制**（已有开源 C 代码，可去 ZX279201 依赖后移到 V1）。

即使第1步 DONE 拉高、I2C 能看到 UX3326，也还需要实现/适配 GPON OLT MAC 与 OMCI 管理协议；上游 `zx201_olt.c` 绑定 ZX279201 寄存器模型，不能假定可直接驱动 V1 FPGA 内的 OLT。

## 12. 原厂 `/dev/fpga` 网关：`zx_ponreg.ko` 反汇编

`grep` 确认原厂 `ethtool` 风格的调试命令 `bin/fpga` 所打开的 `/dev/fpga` 并非由 `fpga_download.ko` 提供，而是由 **`zx_ponreg.ko`** 提供。反汇编保存在 `logs/zx_ponreg.disasm.txt`，要点：

- 模块描述 `PON Driver`，GPL、ZTE、未 strip、vermagic4.19.136；只导入 `pon_base`、`pps_base`、`nppt_base` 三个由其他原厂模块导出的内存基址指针。
- `fpga_module_init()` 把三者放到 `.bss+0x00/+0x08/+0x10`，然后 `__register_chrdev(0xde, 0, 0x100, "fpga", ...)`；即主设备号 **222（0xde）**，设备名 `fpga`（通常 devtmpfs/mdev 生成 `/dev/fpga`）。
- `fpga_open/release` 基本为空；`fpga_ioctl` 从用户拷贝16字节请求结构。反汇编显示：
  - `cmd == 0`：批量读。请求里的字段布局可进一步还原；对模块0/1/2循环读多个32位字，每次打印 `fpga read:module:%d reg=0x%08x, value=0x%08x`，仅内核日志留下结果，不拷回用户？
  - `cmd == 1`：写。`fpga_write_reg_one_module(reg, data, module)`，向对应基址 `base + reg*4` 写一个32位字，打印 `fpga write:module:%d reg=0x%08x, data=0x%08x`。
  - `cmd == 0x4004de03`：读单个寄存器并 `copy_to_user` 返回16字节请求块（含原请求和读到的值）。
  - 仅接受 `module 0/1/2`，分别对应 `pon_base / pps_base / nppt_base`；寄存器字索引上限 `0x3fffff`（每窗口最多16 MiB of words）。
- `fpga_read_reg_one_module`/`fpga_write_reg_one_module`/`fpga_read_reg`/`fpga_write_reg` 这些函数还被 `EXPORT_SYMBOL` 导出，供原厂其他模块直接调用。

对适配的意义：

- 一旦 XC7A100T 配置成功，V1 原厂用户态/协议代码访问下行 FPGA OLT 寄存器，很可能就是经 `/dev/fpga`（或 `fpga_read_reg*` 内核API）访问 `pon_base` 窗口。
- `zx_ponreg.ko` 本身很小，逻辑是纯32位 mmio 读写；若知道三个 `*_base` 在 V1 上的物理地址，可以在 ZWRT 上非常容易地重写等价驱动/用户态 `/dev/mem` 工具。**真正的工作量在确定 `pon_base` 对应窗口、复位/时钟，以及 OLT 寄存器协议**，不是这个转发壳。
- 下一步离线可做：分析 `np.ko`/`plat_132.ko`/`bspdriver.ko` 中 `pon_base`、`pps_base`、`nppt_base` 的赋值来源（设备树 reg/ioremapped 地址或固定偏移），以及 `xpondrvARM32.bin`/`libminiolt.so` 对这些寄存器的调用语义。

### 12.1 `plat_132.ko`：三个基址来自设备树 `of_iomap`

已生成 `plat_132.ko` 的符号注释反汇编 `logs/plat_132.disasm.txt`（23,969 行）。`zx_pon_probe()` 对不同 compatible 的 DT 节点分别 `of_iomap(node, 0)` 并保存：

| 原厂 DT compatible | 全局变量 | `plat_132` 内部存储位置 | ZWRT `zx279132.dtsi` 对应情况 |
|---|---|---|---|
| `zte,zx279132-pon` | `pon_base` | `.bss+0x10` | 未找到同名节点/驱动；上游用自己的 nppt/pon 驱动，V1 原厂此窗口地址待恢复 |
| `zte,zx279132-pps` | `pps_base` | `.bss+0x20` | nppt 节点第二段 `pps` @ `0x18000000`（16 MiB）极可能对应 |
| `zte,zx279132-nppt` | `nppt_base` | `.bss+0x18` | nppt 节点第一段 `nppt` @ `0x19000000`（16 MiB）极可能对应 |

此外同 probe 还 iomap `sys_ctrl_base`、`top_crm_base`、`pin_mux_base` 等并取 PON/PPS/NPPT IRQ；证明这些基址不是硬编码，而是厂商原厂 DTB 的节点 reg。ZWRT 的 `zx279132.dtsi` 中 `nppt@19000000`、`pps@18000000`、`pon_serdes@16000000`、`pon_route@17000080` 可见，但没有原厂 `zte,zx279132-pon` 节点，不能直接假定 `pon_base`。

如果能从原厂备份恢复出可解析的原厂 FDT，就能直接读出 `pon_base` 的物理地址/大小，以及确认 pps/nppt 对应关系；否则可通过原厂运行日志 `pon_base is %p`（内核打印 ioremap 虚拟地址，不直接显示物理地址）或反汇编原厂访问路径进一步推断。

## 13. `libminiolt.so` 寄存器/I2C 封装还原（ARM32）

新增 `disasm_arm32_dyn.py`（pyelftools + Capstone ARM 模式），反汇编输出在 `logs/libminiolt_core.disasm.txt`、`logs/libminiolt_status.disasm.txt`。`libminiolt.so` 是 ARM32 EABI5、基址0的共享库，内部 `do_ioctl(cmd, buf)` 会 `open("/dev/peripheral", ...)`、`ioctl(fd, cmd, buf)`、`close(fd)`，所以下面是它与 `peripheral.ko` 的私有 ioctl ABI：

| 导出函数 | cmd | 请求/响应要点 |
|---|---:|---|
| `miniolt_reg_read(addr, uint32_t *out)` | `0x35` | 清零16B请求；请求`[2]=(addr>>8)&0x7f`、`[3]=addr&0xff`；ioctl返回后取16B中偏移12处的32位值写入`*out` |
| `miniolt_reg_write(addr, value)` | `0x36` | 清零16B请求；`[2]=(~0x7f)|(addr>>8)`、`[3]=addr&0xff`；`[4..7]`按大端存 value 的4字节 |
| `miniolt_i2c_read(slave, reg, len, dst)` | `0x17` | 清零259B；`[0]=slave`、`[1]=reg`、`[2]=len`；ioctl后把返回缓冲`+3`起的len字节拷到dst；len==0报invalid param |
| `miniolt_i2c_write(slave, reg, len, src)` | `0x18` | 清零259B；`[0]=slave`、`[1]=reg`、`[2]=len`，数据拷到`+3`；ioctl执行写 |
| `CM_GET_PONDRV_MiniOlt_TXDisable()` | `0x4400` | 取回32位值，返回其 bit0 的符号扩展（0或-1），并打印 `value %x,tx_disable:%x` |
| `CM_GET_PONDRV_MiniOlt_Status()` | `0x4400` | 先读PON工作模式，仅模式2/3时查询0x4400；ioctl成功且值!=-1返回1，否则返回2 |
| `CM_GET_PONDRV_MiniOlt_Type/Temp/Uid`、`CM_GET_CPU_Temp` | 内部helper @0xb70 等 | Type从`/proc/capability/fpgatype`/内部调用取信息；CPU Temp读`/proc/tempsensor`；具体内部命令待继续 |

另外 `bin/minioltdebug` 不是直接操作寄存器，而是通过 SysV 消息队列（`ftok("/tmp/...")`、`msgget`、`msgsnd`）向正在运行的原厂管理守护进程发送 `{%s;}` / `{%s(%s,%s);}` 形式的调试命令。这说明原厂还有一个常驻 mini-OLT 控制进程，具体接收者需在 rootfs/plugin_data 中继续定位。

注意：这些 `/dev/peripheral` cmd 是原厂内核转发层的私有 ABI，不等于 FPGA 内部寄存器地址；它们能帮助理解用户态如何读写 UX3326 和监控 mini-OLT，但最终仍需 `zx_ponreg` 的 `pon_base` OLT 寄存器模型。

## 14. 自定义测试固件实际构建成功（离线产物，尚未刷入）

在 WSL Ubuntu 24.04 内完整克隆并实际编译了 `next@b3bbdd69`：

```sh
# 以 root 构建时 GNU tar configure 需要此环境变量
FORCE_UNSAFE_CONFIGURE=1 make -j16
```

另发现从 PowerShell 调用 WSL 时继承的 Windows PATH 会让 OpenWrt `find -execdir` 报
`The relative path 'Files' is included in PATH ... insecure`；正式构建需把 PATH 清理为纯 Linux 路径，例如：

```sh
env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    FORCE_UNSAFE_CONFIGURE=1 make -j16
```

实际验证到的构建结果：

1. 内核实际 `.config`：
   - `CONFIG_SPI_ZX279133_SSP=y`
   - `CONFIG_SPI_SPIDEV=y`
   - `CONFIG_GPIO_SYSFS_LEGACY=y`
2. 已生成 vmlinux（约93MB）与 `zx279132-zte-g7615.dtb`（22,960字节，SHA-256 `16027fe3dd89f4f231b3ec08482d16bd1a6e0c9aa10ef252431df62cbb7627d0`）。
3. 用 `dtc` 反编译生成 DTB 到 `build/g7615-experimental.dtb.dts`，确认 `spi@14f05000`：
   - `compatible="zte,zx279133-ssp"`；
   - `status="okay"`；
   - 含子节点 `spidev@0`，`compatible="rohm,dh2228fv"`，`spi-max-frequency=<0xf4240>`（1 MHz）。
4. 将 `poc/g7615_fpga_loader` 和原厂 `fpga_firmware.bin` 通过 OpenWrt `files/` 机制加入 rootfs 并重新打包：
   - rootfs 内 `/usr/sbin/g7615_fpga_loader` 597,944B，SHA-256 `baff748e…d158f0`；
   - rootfs 内 `/lib/firmware/fpga_firmware.bin` 3,825,788B，SHA-256 `887b2c80…4d6706`。

最终产物已复制到 `build/output/`：

| 文件 | 大小 | SHA-256 |
|---|---:|---|
| `zwrt-zte-zx279132-zte_g7615-squashfs-sysupgrade.bin` | 25,446,693 | `9e39cc94c0ee68ad70d6a52c5cb256e5b0a3fa81b15e5e2c8f91b6d3f177f1e5` |
| `zwrt-zte-zx279132-zte_g7615-initramfs.itb` | 23,252,656 | `489e427d2c1bef9da5fca7baa81044614d30c9e20a43cd65c31653a6057e0d8b` |
| `zwrt-zte-zx279133-zte_g7615.manifest` | 8,473 | `—` |

sysupgrade 经 `tar -tf` 确认为 `sysupgrade-zte_g7615/{CONTROL,kernel,root}` 格式；内嵌内核/rootfs 内容验证见上。**该镜像从未在实机启动或刷写过，属于实验测试固件，不是已验收的正式固件。**

## 15. 获得实机 root 后的只读探测与复位脚验证

用户提供当前 root 密码后，对仍在运行的官方 ZWRT `r0-b3bbdd6` 做了只读探测；**没有刷实验镜像，也没有加载 FPGA 位流**。

- SSH 登录成功，版本/内核与之前一致。
- `/sys/class/gpio`：gpiochip 基址依次为 512/528/544/560/576，对应 `10d10000/40/80/c0/100.gpio`。
- 原厂编号 raw63 → ZX279132 pinctrl pin63/p4-7 → Linux gpio575（gpiochip3 local15）；raw28 → pin28/p2-3 → Linux gpio540（gpiochip1 local12）。raw28 在 ZWRT 被 `19000000.ethernet:pon` 以 `pon_ben` 功能占用，sysfs export 返回 EINVAL。此占用也暗示原厂可能把 FPGA DONE（开漏）与 PON_BEN 共用/复用同一物理焊盘，但这一点尚待完整验证。
- 为使 DONE 在 sysfs 不可导出时仍能只读观察，编写了只读诊断模块 `live/g7615_gpio_probe.c`（GPL），只 ioremap 五个 GPIO bank、读取寄存器并在 `/proc/g7615_gpio_probe` 展示，不写任何硬件寄存器。用已构建的 OpenWrt 内核树交叉编译为 `live/g7615_gpio_probe.ko`（SHA-256 `d2a8376117a93f9ac442e04844697d928e5a782fe1745bc597c2ed8bd06a58be`），仅在实机 `/tmp` 临时加载验证，未写入 Flash。
- 实机寄存器采样（未配置 FPGA 时）：
  - bank1 DATA=`0x67d5`，bit12=0（DONE候选为低）；DIR=`0x63c0`，bit12=0（输入）。
  - bank3 DATA=`0x8073`，bit15=1；DIR=`0x8077`，bit15=1（输出高）。导出 gpio575 后写 value=0，bank3 DATA 实际变为 `0x0073`；写回1恢复 `0x8073`，证明 sysfs 操作的是正确物理脚且能输出。
- 用更新后的加载器执行 `/tmp/g7615_fpga_loader --reset-only`：实际对 gpio575 做高→低→高各10 ms；bank3 DATA 随电平变化，DONE候选 bit12 全程0，dmesg无新错误，系统/以太网保持在线。这是预期现象：尚未加载位流，FPGA 不配置时 DONE应低。
- 发现并修正加载器的两个实机问题：
  1. `--check-only` 原本错误地要求同时给 `--load`，已修复为无需固件路径；
  2. DONE对应 gpio540 被上游 PON 占用不可 export，现回退读取 `/proc/g7615_gpio_probe` 的 bank1 DATA bit12。
- 当前最终版加载器 `poc/g7615_fpga_loader`：663,480B，SHA-256 `14ed1ff3b472fba70d10c0dfd05609b66c8f500f0d133b604179fc76f03710da`。实机 `/tmp/g7615_fpga_loader --check-only` RC=0，`DONE before reset: 0`；`--reset-only` RC=0，三次脉冲日志 DONE=0。

最终候选测试固件再次重打并替换 `build/output/`：

| 文件 | 大小 | SHA-256 |
|---|---:|---|
| `zwrt-zte-zx279132-zte_g7615-squashfs-sysupgrade.bin` | 25,446,693 | `cff0012f97b96361fc4860898312a37e91523f8ead06f1b6fff967211d43975c` |
| `zwrt-zte-zx279132-zte_g7615-initramfs.itb` | 23,284,328 | `2f9b07e08f16b6cadc50c4cd70bc34fd904e6f8a84d45be61f38ac3f73c9340c` |

更新后的 rootfs 内嵌哈希：

- `/usr/sbin/g7615_fpga_loader` = `14ed1ff3…710da`；
- `/usr/lib/g7615/g7615_gpio_probe.ko` = `d2a83761…58be`；
- `/lib/firmware/fpga_firmware.bin` = `887b2c80…4d6706`。

下一步唯一硬件门槛：启动带 SSP0/spidev 的测试 initramfs（优先，不写 Flash）或实验性 sysupgrade，然后加载诊断模块并执行低速位流发送。官方固件仍然没有 `SPI_ZX279133_SSP`/`SPIDEV`，无法直接完成这一步。实验性 RAM 启动/刷写尚未获用户明示同意，故本轮止步于只读探测和复位脚验证。

## 16. 实机里程碑：RAM 启动实验镜像并成功配置 XC7A100T（DONE=1）

用户明确同意“可以 RAM 启动实验镜像”后执行，全程未写 Flash：

1. 按 Syzygy `SPEC.md`，用自制 GPL 模块 `live/g7615_warm_recovery.c` 向 `/chosen/syzygy,warm-cookie` 指定的保留 DDR 地址 `0x9fffff80` 写入 `SYZH/~SYZH` 一次性 cookie；正常 warm reboot 后成功进入 `M6.19-OPEN` Web Recovery，`/status` 显示 `recovery_reason=warm_force_httpd`、`zero_boot_writes=true`、活动槽持久内核仍为原官方镜像。
2. `POST /upload` 上传最终实验 initramfs，返回 `mode=ram-only, bundle_valid=true, addr=0x91000000, sha256=2f9b07e08f16b6cadc50c4cd70bc34fd904e6f8a84d45be61f38ac3f73c9340c`（该哈希是上传时的上一构建；仅用于本次 RAM 启动）。`POST /boot-ram` 返回 `ok=true, kernel_gz=7583484, dtb=22960, 0 flash writes`。约32秒后自定义系统上线，未认证 root SSH可登录。
3. RAM 实验系统实机枚举：
   - `/dev/spidev1.0` 存在，`/sys/bus/spi/devices` 有 `spi0.0`（SPI-NAND）和 `spi1.0`（spidev，modalias `spi:dh2228fv`）；
   - pinctrl 确认 `14f05000.spi` 占用 p1-0..p1-4 function `ssp0`；
   - `/usr/sbin/g7615_fpga_loader`、诊断模块和位流均存在；加载诊断模块后 `/proc/g7615_gpio_probe` 可读。
4. 重要纠正：**本机实际应使用 `fpga_firmware_zg.bin`，不是不带后缀的 `fpga_firmware.bin`。**
   - 发送 `fpga_firmware.bin`（同步字在0x30的常规 Xilinx 流）多次，DONE始终0；
   - 发送 `fpga_firmware_zg.bin` 后 DONE由0变1，并可重复复现；
   - 因此此前按“板上有 Xilinx 芯片所以用标准文件”的推断不正确；原厂 `FpgaUpdateFirm` 按 `zte_get_fpga_type()` 选文件，本机类型应对应 `zg` 分支。不带后缀文件的 IDCODE/格式不能作为唯一选型依据。
5. **用户态 SSP0/spidev 路径未成功**：在 p2-3 临时切回 GPIO 可真实读取 DONE 的条件下，发送正确 zg 位流前后 DONE=0，复位会使原先DONE=1掉为0但发送后未恢复1。推测当前 ZWRT SSP PIO 驱动每个 FIFO 事务释放 CS/不支持该配置时序，或该控制器并非 V1 FPGA 适合的配置通道。该路径保留为实验代码，不作为已验证加载器。
6. **成功的路径是原厂 `debugsw=1` 分支重建的 GPIO slave-serial 位操作**，实现于 `live/g7615_bitbang_loader.c`：
   - bank3 bit15（gpio575/p4-7）高→低→高复位，各10 ms，释放后等待100 ms；
   - bank1 bit6（p1-7）作 DIN，bank1 bit8（p1-9）作 CCLK，空闲时钟低；
   - 位流每字节 MSB 先发，DIN 置位后 CCLK 高→低，`dsb(sy)` 保证 MMIO 顺序；
   - DONE候选 raw28=p2-3 被上游以 pon_ben 复用后 GPIO DATA 不反映引脚输入，诊断模块 `experiment_done=1` 临时把 pinmux word2 bit5(p2-3) 切回 GPIO=1，才能从 bank1 DATA bit12读到真实 DONE。该改动只作用于 RAM 内运行态，卸载模块恢复原 word2。
7. 实机成功日志（两次独立 zg 配置 + 最终模块验证）：
   ```
   g7615_bitbang: start len=3789476 bank1 DATA=2690 DIR=000063c0 bank3 DATA=8073 DIR=00008077
   g7615_bitbang: done  len=3789476 bank1 DATA=7690 (before 2690) DONEbit12=1 bank3 DATA=8073 (before 8073)
   ```
   最终版模块以默认 `/lib/firmware/fpga_firmware_zg.bin` 再次运行，`INSMOD_RC=0`，DONE保持1。加载约24秒。复位时DONE会掉为0，重新位操作发送zg后恢复1，证明不是引脚静态高。
8. 最终模块均通过实机验证：
   - `live/g7615_gpio_probe.ko`：SHA-256 `99757d9b878195169f4be2bc3e961e72a9c56d07957cab974a805d77b532baef`；参数 `experiment_done=1` 临时选择 p2-3 GPIO 读 DONE。
   - `live/g7615_bitbang_loader.ko`：SHA-256 `b4e48ebbe4216714ce2a921f2a6c01e73bc21dbeacb3a5f896e32eab699d6a9c`；默认路径 `zg`，DONE=1返回成功，DONE=0返回 `-EIO`。
   - 模块源码和产物都在 `live/`，使用 GPL。
9. RAM 测试完成后已正常 `reboot` 回持久化官方 ZWRT；实机检查确认 `r0-b3bbdd6`、`/dev/spidev*`、`/usr/lib/g7615`、`/proc/g7615_gpio_probe` 和临时模块均消失，证明是纯 RAM 启动且未改 Flash。

最终重打的实验固件 `build/output/`（包含诊断模块 v3、最终位操作模块和 `fpga_firmware_zg.bin`；尚未在设备上测试这一版镜像的启动，但它所含的三个二进制/位流哈希与分别实机验证过的版本一致）：

| 文件 | 大小 | SHA-256 |
|---|---:|---|
| `zwrt-zte-zx279132-zte_g7615-squashfs-sysupgrade.bin` | 26,491,173 | `aa614302be5647b087b8675bff2aa40b4fd6b53f00d9e77b041cd13222775ccf` |
| `zwrt-zte-zx279132-zte_g7615-initramfs.itb` | 24,168,100 | `89b0d7c0beb003579edc2018a947bc9160db1c52f14e0e2994ce246c3967fced` |

当前成果：**XC7A100T FPGA 已在 RAM 实验系统中成功配置并保持 DONE=1。** 尚未完成：FPGA OLT 核心寄存器初始化、UX3326 下行光控制、OLT 协议和 G1610 注册；下一步应从 FPGA 配置成功后探测其 HSGMII/寄存器窗口及下行 UX3326 I2C。

实机验证建议顺序仍是：先只读 `--check-only` → `--reset-only` → 低速 `--load /lib/firmware/fpga_firmware.bin --speed 1000000`，只有 GPIO28 DONE=1 后才考虑下一步。当前无实机 root 凭据，也没有用户对刷实验镜像的明确许可，所以本轮没有也未尝试刷机。

## 17. 最终 initramfs 再次 RAM-only 实机复验 + 阶段2：配置后 mini-OLT 寄存器通道打通（只读）

> 2026-12-27 16:09–16:20，仅 RAM-only。原始记录在 `logs/ram2-20261227/`。本轮未写 Flash、未加载原厂 4.19 模块、未写 FPGA OLT 寄存器、未开启激光、未让 G1610 注册。

### 17.1 RAM-only 复验（这次启动的是 `build/output/` 最终重打镜像）

1. 官方持久系统预检（16:07–16:08）：`192.168.1.1` HTTP 200，SSH 为 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6` / `7.3.10`；`/dev/spidev*`、`/usr/lib/g7615`、`/usr/sbin/g7615_fpga_loader`、`/proc/g7615_gpio_probe`、`/tmp/g7615_*.ko` 均不存在，`lsmod` 无 g7615/spidev/ssp；`syzygy,layout=prod-single-104`。
2. 上传并 `insmod /tmp/g7615_warm_recovery.ko`（SHA256 `bf8535fa…026827`）返回 0，dmesg `SYZH cookie armed at 9fffff80`，16:09:35 `sync; reboot`。
3. 16:10:05 `http://192.168.113.1/status` 返回：`recovery_reason=warm_force_httpd`、`layout=prod-single-104`、`uboot_version=M6.19-OPEN`、`zero_boot_writes=true`、`active_slot=A`、`slot_a.valid=true`。PC 获得 `192.168.113.108/24`。证据：`recovery_status.json`。
4. `POST /upload` 上传最终 `zwrt-zte-zx279132-zte_g7615-initramfs.itb`（24,168,100 B，SHA256 `89b0d7c0beb003579edc2018a947bc9160db1c52f14e0e2994ce246c3967fced`）返回 `ok=true, mode=ram-only, addr=0x91000000, bundle_valid=true, sha256=89b0…7fced`（与本地一致）。`POST /boot-ram` 返回 `ok=true, kernel_gz=7583484, dtb=22960`，提示 `0 flash writes`。证据：`upload_response.json`、`boot_ram_response.json`。
5. 约 39 s 后 RAM 系统 SSH22 就绪。RAM 系统 `root` 挂载为 `tmpfs`（非 squashfs/overlay），`/dev/spidev1.0` 存在；内嵌文件实测 SHA256：`g7615_gpio_probe.ko=99757d9b…2baef`、`g7615_bitbang_loader.ko=b4e48ebb…d6a9c`、`fpga_firmware_zg.bin=fcf018af…114d1`，与第16节分别验证过的版本一致。证据：`ram_system_identity.txt`。
6. `insmod /usr/lib/g7615/g7615_gpio_probe.ko experiment_done=1` 返回 0；dmesg `experiment_done word2 0007fbcf -> 0007fbef`；配置前 `/proc/g7615_gpio_probe`：`bank1 DATA=67d0`（bit12=0）、`bank3 DATA=8073`。
7. `insmod /usr/lib/g7615/g7615_bitbang_loader.ko do_load=1`：`INSMOD_RC=0`，耗时约 26 s。dmesg：
   ```text
   [   48.233184] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
   [   72.267445] g7615_bitbang: done len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
   ```
   之后只读快照 `bank1 DATA=3690/7690`（bit12=1）。证据：`gpio_probe_before.txt`、`bitbang_after.txt`、`final_state_before_reboot.txt`。**结论：最终重打 initramfs 本身已实机 RAM 启动并成功配置 zg 位流，DONE=1。**

### 17.2 原厂 mini-OLT 寄存器到底走哪条通道：`/dev/peripheral` → `spi_readbs` → SSP0

本轮重新反汇编了 `peripheral.ko`、`bspdriver.ko`、`UX3326.ko`，修正了第12/13节里“主要通过 `pon_base`/`/dev/fpga` 访问下行 OLT”的过强假设：

- `logs/peripheral.disasm.txt`：`pph_drv_ioctl` 的 cmd `0x35` 分支对 16 B 用户请求执行 `spi_readbs(buf[0], &buf[2], 7, &buf[12])`；cmd `0x36` 分支执行 `spi_writebs(buf[0], &buf[2], 7)`。用户态 `libminiolt.so` 把请求清零后只填 `buf[2..7]`，所以 bus 号 `buf[0]=0`。
- `logs/bspdriver_spi.disasm.txt`：`spi_readbs(spi_bus, tx, value)` 的 `spi_bus` 经 `get_spi_device_by_bus()` 变成名字 `"spi%d.0"`，再调用 Linux SPI 核心 `spi_write_then_read(spi, tx, 3, rx, 4)`；读回 4 字节按 **大端** 组装 u32 写到 `value`。`spi_writebs` 发 7 字节缓冲。`logs/bspdriver_i2c.disasm.txt` 同法。
- 结合 `logs/libminiolt_core.disasm.txt`：
  - `miniolt_reg_read(addr,&out)`：ioctl `0x35`；TX=`{ (addr>>8)&0x7f, addr&0xff, 0x00 }`，随后时钟读出 4 字节，值 = `rx[0]<<24|rx[1]<<16|rx[2]<<8|rx[3]`。
  - `miniolt_reg_write(addr,val)`：ioctl `0x36`；帧=`{ 0x80|((addr>>8)&0x7f), addr&0xff, val>>24, val>>16, val>>8, val }`（7 B 缓冲最后 1 B 未用）。bit15=1 表示写。
  - `miniolt_i2c_read/write` 走 cmd `0x17/0x18`，那是另一条 i2c1 通道，不是寄存器帧。
- **实机验证的适配关键**：原厂代码把管理寄存器总线写作 `spi0.0`；而 ZWRT RAM 内核里 SSP0(`14f05000.spi`) 枚举为 `/dev/spidev1.0`，SPI-NAND 占用 `spi0.0`。所以不能在 ZWRT 上原样用 bus=0（会命中 NAND），也不能直接跑原厂 `libminiolt.so`；但只要把帧直接发到 `/dev/spidev1.0`（SSP0，mode0/8bit/1 MHz），就能访问配置后的 mini-OLT 寄存器。新工具 `probe/g7615_spidev_miniolt`（SHA256 `7c0f9a18…dd134`）实现只读帧；`probe/g7615_i2c_tool` 是只读 i2c-dev 探测工具。

### 17.3 `np.ko` 的 `fpga_*` 与 `zx_ponreg`：是 SoC 内部 PON/NPPT 窗口，不是外部 FPGA 配置/管理口

- `logs/np_fpga.disasm.txt`、`logs/np_viraddr.disasm.txt`：`np_vir_addr_map()` 把 `nppt_base`、`pon_base`、`pps_base` 等填入 `.bss+0xaa10` 起的指针表；`fpga_pon_read_reg`/`fpga_nppt_read_reg`/`fpga_pps_read_reg` 等只是按表直接读写这些 MMIO 的封装（`fpga_emac/xgmac/...` = `pon_base+0x40000/0x80000/…`）。命名是原厂 SDK 遗留。
- 上游 `zx279133-pon.c`（`ref/ZWRT-src/.../patches-7.3/420-net-zx279133-pon.patch`）对 G7615 硬编码：`pon_base = devm_ioremap(0x17000000, 0x300000)`、`pps=0x18000000`、`nppt=0x19000000`、PON serdes=`0x16000000`；RAM 系统 `/proc/iomem` 也显示上游 `npu_pon` 已占用 `18000000-18ffffff`(pps)、`19000000-19ffffff`(nppt)、`1b000000-1b7fffff`(ethernet-pcs direct)。vendor `zx_ponreg.ko`/`bin/fpga` 的 `/dev/fpga` 只是同一类内部 PON/PPS/NPPT MMIO 调试网关。原厂 DTB 本体仍未能解出，所以 vendor `pon_base` 的物理地址没有直接观测；**在拿到更多证据前不要把 `pon_base`/`/dev/fpga` 当外部 FPGA mini-OLT 寄存器，也不要写这些窗口（属于正在使用的上行 PON/NPPT）。**

### 17.4 配置后实机只读 mini-OLT 寄存器：首轮完整 0x0000–0x7fff 映射

在 DONE=1 的 RAM 会话中，仅用 spidev 只读帧（bit15=0）读取，完整覆盖 `0x0000..0x7fff` 共 32768 个 15-bit 地址，约 2.9 s，`errors=0`：`nonzero=1525, zero=27794, all-ones=3449`。原始快照 `logs/ram2-20261227/fpga_regs_full_run2.txt`；结构化表 `fpga_regmap_run2_nonzero.csv`（1525 行）。重复读取结果稳定，示例（值按原厂大端规则组装）：

| 地址 | 读回值 | 备注（语义仅为候选，未定论） |
|---:|---:|---|
| `0x0000` | `0x20230703` | 反复读取恒定；形如日期 2023-07-03，疑似 FPGA RTL/版本标记 |
| `0x0001` | `0xffffffff` | 未实现/保留 |
| `0x0002` | `0x60d46540` | 恒定 |
| `0x0005` | `0x00000015` | 恒定 |
| `0x0009` | `0x00000063` | 恒定 |
| `0x000c` | `0x00000084` | 恒定 |
| `0x000f` | `0xa6a0041f/5f`、`0xa6b0041f/5f` | 唯一动态值：bit6 每次读都可能翻转，bit20 数秒级变化；疑似自由运行计数器/异步状态 |
| `0x0100` | `0x000303cc` | 恒定 |
| `0x0222` | `0x0009804c` | 恒定 |
| `0x1401` | `0x00000001` | 小块稀疏寄存器 |
| `0x2008` | `0x00403fff` | 恒定 |
| `0x2300` | `0x20180601` | 恒定；形如日期 2018-06-01 |
| `0x4400` | `0x00000005` | 注意：这只是原始寄存器地址 0x4400 的读值，和 libminiolt ioctl 命令号 0x4400 不一定是同一物 |
| `0x4410` | `0xb6ab31e0` | 恒定（扫描时） |

非零寄存器按页/块的分布（每页 256 个地址；完整值见 CSV）：

- `0x0000–0x0013`：13 个非零（版本/标识/动态寄存器块）；`0x0100–0x0106`：6 个；`0x0222–0x0229`：7 个。
- `0x0400–0x0fff`：全 0；`0x1000–0x13ff` 全 0。
- `0x1401–0x1434`：11 个稀疏非零；`0x1806–0x182d`：6 个稀疏非零。
- `0x2000–0x25ff`：63 个非零，分属 `0x20xx/0x21xx/0x22xx/0x23xx/0x25xx` 多块（疑似 MAC/PCS/计数/配置，未定论）；`0x2600–0x3fff` 全 0。
- `0x4000–0x44ee`：101 个非零，含 `0x4206–0x42b8`、`0x4400–0x44ed` 等块。
- `0x44ef–0x49ff`：约 1297 个连续非零（页 `0x45–0x49` 每页 256 个），是密集表区（可能是 LUT/RAM/寄存器数组；仅凭只读取值无法区分）。
- `0x4a00–0x7fff`：21 个稀疏非零（`0x4a06–0x4b18`）；`0x4b19–0x7fff` 全 0。
- 第二次完整扫描与第一次逐址对比：1525 个非零中仅 `0x000f` 变化，其余值全部相同。说明读通道稳定、非浮空噪声，且寄存器空间可重复访问。

**阶段结论（不夸大）**：外部 XC7A100T 配置成功且 DONE=1 后，ZWRT 可以仅靠 RAM 内核已有的 `/dev/spidev1.0` 读取 mini-OLT 的 15-bit 寄存器空间，已取得真实、稳定、可重复的寄存器映射；但寄存器语义、HSGMII/光口链路状态位、OLT MAC/DBA/PLOAM/OMCI 初始化序列仍未确定，G1610 尚未接入。

### 17.5 UX3326 / I2C 新证据（仅静态 + 一次只读探测）

- `logs/UX3326.disasm.txt`：原厂 `UX3326.ko` 对真实芯片的访问全部经 `bspdriver` 导出的 `bob_i2c1_readb/writeb/readbytes`，7-bit 从地址 **0x60**；`func_read_reg` 对 slave 0xC0（写帧地址）转成 `bob_i2c1_readb(0x60, reg)`，reg 有效范围 `0x00..0x37`；`func_write_reg` 经 `bob_i2c1_writes_UX3326` 用 `bob_i2c1_writeb(0x60, reg, val)`，每字节后约 1 ms 延时，初始化写前 0x28 字节。`I2c_mod` 初值=1（真实硬件访问开启）。
- `func_reset`：`bsp_ux3326_reset(1)` → 约 11×1 ms 延时 → `bsp_ux3326_reset(0)`；其内部经 `do_cmd_set` 操作板级 GPIO 命令表，复位脚 raw GPIO 尚未解出。
- `logs/bspdriver_i2c.disasm.txt`：`i2c1_setup()` 调用 `i2c_get_adapter(1)`，注册 `i2c1-0@0x60`（UX3326）和 `i2c1-1@0x54`；init 里先调用 `i2c_setup()`（adapter 0 上注册 at24@0x50/0x54）再调用 `i2c1_setup()`。即原厂 UX3326 明确在 **adapter 1**。
- 实机只读探测：RAM ZWRT 只有 `i2c-0`（`14f03000.i2c`，100 kHz）。`g7615_i2c_tool 0 read 0x60 0x00 1` 返回 `rc=-6 (ENXIO)`，即 `i2c-0@0x60` 无应答（证据 `i2c0_probe_0x60.txt`）。因此 UX3326 不在上游已启用的 i2c0 上。
- 待确认：原厂 adapter 1 对应哪个硬件。上游 ZX279132 pinctrl 明确把 p0-9/p0-10 锁给 A53 Vcore Buck PWM（误配 i2c1 可能触发 PMIC UVLO 硬复位），在找到原厂复位脚/I2C 引脚证据前**不要**在 RAM 系统里盲目启用 hardware i2c1 或改 p0-9/p0-10。上游 `ux3326.c` 的 CRC/DDM/校准 LUT 逻辑可复用，但 bus/reset 适配尚未完成。

### 17.6 收尾与恢复

16:20:04 在 RAM 系统 `sync; reboot`；16:20:47 `192.168.1.1:22` 恢复，官方强口令 SSH 登录成功：`ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈35 s、根挂载 `overlayfs:/overlay`（/rom squashfs + /overlay ubifs），`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/usr/lib/g7615`、`/usr/sbin/g7615_fpga_loader`、`/tmp/g7615_*` 全部不存在、`lsmod` 无 g7615。Flash 未被本轮动作改写，官方持久系统已恢复并保持在线。证据：`official_after_reboot.txt`。

下一步建议：① 以 `fpga_regmap_run2_nonzero.csv` 为基线，静态/动态对照原厂 `xpondrvARM32.bin`、`gpon_omci`、`libminiolt.so` 里对 `miniolt_reg_read/write` 的调用常量，标注寄存器语义；② 从 `bsp_ux3326_reset` 的 GPIO 命令表反推 UX3326 复位脚与 adapter 1 的板级实现，再决定是否安全地在 RAM 内核中启用对应 I2C 通道；③ 在弄清激光/TX disable、SerDes/HSGMII、OLT MAC/DBA/PLOAM 寄存器后，才做最小化写操作并接 G1610 实测上线。

## 18. 阶段2静态突破：`xpondrvARM32.bin` 内嵌 FPP 寄存器数据库，实机只读值获得名称与位域

> 本轮仅离线分析，未重启/未改设备；官方持久系统保持在线（检查时 uptime≈97 s）。所有实机数值仍来自第17节 `logs/ram2-20261227/fpga_regs_full_run2.txt` 的只读快照。解析脚本在 `scripts/`，输出在 `logs/xpondrv/`。

### 18.1 二进制性质与调用链

- 原厂 `extracted/rootfs1/bin/xpondrvARM32.bin` 是 **6,947,896 B、ARM32 EABI5、未 strip（带 symtab）** 的用户态 PON 驱动；`nm` 共 26,097 个符号，含完整 `OltMac_ZTE_*`（GPON OLT MAC/DBA/PLOAM/OMCI）、`Dba*`、`pon_*` 等符号，并静态包含 `miniolt_reg_read/write`（0x2559c/0x2563c）、`miniolt_i2c_read/write`。符号/字符串全量转储：`logs/xpondrv/symbols_nm.txt`、`strings_all.txt`、`source_files.txt`。
- ARM32 `BL` 调用图（`scripts/xp_callgraph.py`）确认寄存器访问链：
  ```text
  xpondrv 高层 FPP reg API (fpp_reg_read/write, fpp_reg_read32/write32, ...)
    -> fpp_pub_read/write -> fpp_read/write -> fpp_dev_read/write_channel
    -> fpp_dev_pcie_default_read/write -> fpp_pci_read32/write32
    -> miniolt_reg_read/write
  ```
  直接调用 `miniolt_reg_read/write` 的业务函数只有 `fpp_pci_read32/fpp_pci_write32`（另有测试函数 `test_read_mini_olt`/`test_mini_olt_read_eff`/`test_mini_olt_write_eff`）；`miniolt_i2c_read/write` 的调用者是 `xpondrv_i2c_read/write`。反汇编：`logs/xpondrv/minioltlib.disasm.txt`、`oltmac_init.disasm.txt`、`fpga_funcs.disasm.txt`。
- `fpp_pci_read32/write32(dev/offset/value)` 的关键动作是 `offset >>= 2` 后把结果作为16位寄存器索引传给 `miniolt_reg_*`。因此 **FPP 表中的字节偏移 = 实机 SPI 原始寄存器索引 × 4**。例：FPP base `0x24` → 实机 raw index `0x0009`。
- `OltMac_ZTE_GponDrvInit/InitDevice/GetVersion/LinkInit/LinkActive/SetProtocolPara` 等符号是消息/RPC 封装（`xpdrv_IOCtrl` + `_init`），不是直接 MMIO；真正的寄存器语义在 FPP 表与更低层驱动中。`xpondrvARM32.bin` 的 NEEDED 不含 `libminiolt.so`，它自己实现了同款 `minioltlib` 客户端；`cspd` 才是动态链接 `libminiolt.so` 的进程。

### 18.2 FPP 寄存器数据库（2546 个具名寄存器 + 位域）

- `scripts/fpp_regdb_dump.py`：`fpp_reg_info_get(idx)` 返回 `0x56dc50 + idx*60`（表在 .data）；`idx=0..2545` 共 **2546 条**，之后遇到非名字指针即结束。每条 60 B 关键字段：`+0x00 char *name`、`+0x08 module_no`、`+0x10 flags`、`+0x14 base(byte offset)`、`+0x18 width`、`+0x20/+0x24/+0x28/+0x2c` 维度/步长、`+0x2c?` 字段数、`+0x30 field_ptr`、`+0x34/+0x38` 写/读回调。完整转储：`logs/xpondrv/fpp_regdb_dump.txt`。
- `scripts/fpp_field_db.py`：每条寄存器的 `field_ptr` 指向连续 20 B 的字段描述符：`+0x00 char *name`、`+0x04 type`、`+0x08 packed=(width<<16)|msb`、`+0x0c default`。2545 条带位域描述。导出：`logs/xpondrv/fpp_regdb_fields.txt`、`fpp_regdb_fields.json`、`fpp_fields_named_index.txt`（全部具名字段索引）。
- 回调过滤：2546 条中 **2214 条**的读写回调是直接 SPI 路径 `fpp_read/fpp_write`（0x2764c0/0x2764fc）；其余（如 `rsm_sta`、`chain_ptr`、mod5 大表）走 `0x2774c8/0x277430` 等间接 IRAM/DDR 访问器，不能当作当前 `miniolt_reg` 直接地址。`scripts/annotate_fpga_regs.py` 只用直接回调条目注解实机值，避免把间接 RAM 表误标到 SPI 窗口。
- 实机 1525 个非零寄存器中，**820 个直接匹配到具名 FPP 寄存器并解码位域**；705 个无直接命名（多为未公开/保留寄存器或间接空间）。输出：`logs/xpondrv/fpga_regs_annotated_all.txt`、`fpga_regs_annotated_preferred.txt`、`fpga_regs_decoded.txt`（逐地址列出名称+解码字段值）。部分地址多别名是原厂同一数据库同时收录 EPON/GPON/XGPON 等多种模式所致，实际生效模式仍需确认。

### 18.3 实机只读值的可靠解码（第17节 DONE=1 快照）

| raw index | 实读值 | FPP 名称（db#） | 位域解码（原厂字段名/默认值语义） |
|---:|---:|---|---|
| `0x0000` | `0x20230703` | `version_data` (#0, mod0) | `version_date=0x20230703`（形如 2023-07-03；原厂直接命名 version_date） |
| `0x0001` | `0xffffffff` | `check_data` (#1, mod0) | 全1；位域含 `check_data`/`rsv` |
| `0x0003` | `0xffffffff` | `pon_irq_mask` (#2) | 位域：`ponmac_mask`(bit0)、`pub_iram_mask`(bit1)、`lb_pub_mask`(bit3) 等均置1 |
| `0x0004` | `0x00000000` | `pon_irq_sta` (#3) | 中断状态全 0 |
| `0x0005` | `0x00000015` | `init_sta` (#4) | **`pub_init_done=1`、`p0_init_done=1`、`lb_pub_init_done=1`**；bit1/3=0 |
| `0x0007` | `0x00000001` | `olt_led0` (#5) | `light_on=1` |
| `0x0008` | `0x00000001` | `olt_led1` (#6) | `light_on=1` |
| `0x0009` | `0x00000063` | `serdes_rst_state` (#7) | **`gt0_txresetdonw=1`、`gt0_rxresetdonw=1`**（原厂拼写）；高位保留区 bits6/5=1 |
| `0x000a` | `0x00000004` | `optical_state` (#8) | **`pon_falut=0`、`pon_absent=0`**；未文档化保留 bit2=1 |
| `0x0002` | `0x60d46540` | 无直接命名 | 疑似芯片/唯一 ID，语义待定 |
| `0x000c` | `0x00000084` | 无直接命名 | 待定 |
| `0x000f` | `0xa6a0041f/5f`、`0xa6b0041f/5f` | 无直接命名 | 上轮唯一动态寄存器，疑似自由运行计数器 |
| `0x0010–0x0013` | `0x0b196025 0x283467b0 0x1049140e 0x01332d94` | 无直接命名 | 疑似序列号/散列/校准，待定 |
| `0x0100` | `0x000303cc` | `fifo_err_monitor_and_set` (#9, mod1) | 见解码文件 |
| `0x0102–0x0106` | `0x00d0d0ff 0xffff00d0 0xd0fffffe 0x07010800 0x07020000` | `omci_cfg_dah` #11、`omci_cfg_dal_sah` #12、`omci_cfg_sal` #13、`omci_cfg_vlantype_type` #14、`eth_cfg_vlan_type` #15 | OMCI/以太网 VLAN 配置值（多字段） |
| `0x0226` | `0x000000ff` | `fifo_state` (#39, mod2) | 9 个 FIFO 状态字段全1（需对照类型判断含义） |
| `0x0227` | `0x00001111` | `mipc_fifo_state` (#40) | 17 字段位图，解码见文件 |
| `0x1410` | `0x00000001` | `pub_init_done` (#628, mod4) | `pub_init_done=1` |
| `0x1411/0x1412` | `1/1` | `int_ram_en_0`/`int_ram_mask_0` (#629/#630) | 值位域见文件 |
| `0x2004` | `0x00000001` | `ursm_cfg_rd_clr[0]` (#56, 数组列0) | `cfg_rd_clr=1` |
| `0x2006` | `0x00000001` | `ursm_ind_sta[0]` (#58) | `done=1` |
| `0x2008` | `0x00403fff` | `rsm_cfg_len_0[0]` (#60) | `gpon0_minps=64`、`gpon0_maxps=16383` |
| `0x2009` | `0x00000008` | `rsmcon_0[0]` (#61) | `pon0_sfrst_req=0, omci_crc_en0=0, crc_err_cpu_en0=2, crc_disable0=0, rsm_en0=0` |
| `0x200a` | `0x003007bc` | `omcfg_0[0]` (#62) | 字段解码见文件（值形如 OMCI 长度配置） |
| `0x20e0` | `0x01000000` | `cfg_gpon_tcont_start[0]` (#149) | 见 decoded 文件 |
| `0x20e1` | `0x03fc003f` | `cfg_gpon_tcont_end[0]` (#150) | 见 decoded 文件 |
| `0x20e2/0x20e3` | `0x04000040/0x06ff007f` | `cfg_xgpon_tcont_start/end[0]` (#151/#152) | 见 decoded 文件 |
| `0x2106` | `0x00000001` | `mpmg_indd_sta[0]` (#159) | `done=1` |
| `0x2110` | `0x00000800` | `ursm_pmau_size[0]` (#161) | `ursm_pmau_size=2048` |
| `0x211b` | `0x00000002` | `iram_init_rst_done[0]` (#172) | 见 decoded |
| `0x2300` | `0x20180601` | `p_data[0]` (#187) | `p_data=0x20180601`（形似日期 2018-06-01，但字段名是 p_data） |
| `0x2301` | `0x00000001` | `p_version[0]` (#188) | `p_version=1` |
| `0x2302` | `0x00000001` | `init_done[0]` (#189) | `init_done=1` |
| `0x2303` | `0x00000001` | `mopc_cfg_rd_clr[0]` (#190) | `cfg_rd_clr=1` |
| `0x2309–0x2310` | 见扫描 | `epon_data_slice…`/`mopc_*_fifo_prog_full_cfg`/`iep_cnt_en`/`mopc_gpon_fifo…` 等 (#195–#206) | 均为具名 FIFO 水位/计数配置 |
| `0x2314` | `0x30000040` | `pkt_len_cfg[0]` (#206) | `max_pkt_len=12288, min_pkt_len=64` |
| `0x2319` | `0x00000007` | `len_check_en[0]` (#211) | `len_match_check_en=1,len_long_check_en=1,len_short_check_en=1` |
| `0x232c` | `0x00000001` | `filter_discard_gpon_done[0]` (#230) | 见 decoded |
| `0x2335/0x2336` | `0x03ffffff` | `int_fifo_en/mask[0]` (#239/#240) | 见 decoded |
| `0x2501/0x2502` | `1/1` | `mmct_mpmg_sys_clk_gate_en[0]`/`ursm_sys_clk_gate_en[0]` (#338/#339) | 时钟门控使能=1 |
| `0x2510` | `1` | `pub_init_done[0]` (#340) | `pub_init_done=1` |
| `0x4400` | `0x00000005` | 多个模式别名：`edtx_tx_cfg[0]` (#953) / `dtx_tx_cfg[0]` (#1433) 等 | edtx 解码：`aes_pad_left=0, shiften=0, crypmode=0, crypen=0, txen=0, pondis=1`；dtx 别名解码：`tx_bit_order_cfg=0,aesen=0,fecen=0,scren=1,txen=0,pondis_soft=1`。**疑似下游发送配置/发送被 disable，但实际生效别名待证** |
| `0x4403` | `0x00000001` | `dtx_tx_sta[0]` (#1435) 等 | 解码见文件 |
| `0x4410` | `0xb6ab31e0` | `edtx_idlecnt[0]` (#973) / `psync_cfg[0]` (#1443) 等 | 常量值解码见文件 |
| `0x4413` | `0x01a00080` | `edtx_an_status[0]` (#976) | `an_complete=0, remote_fault=0, an_ablity=0, link_status=0`。**候选：下游以太/HSGMII 自协商未完成、link_status=0；需与硬件端口及 active mode 对照后才能定论** |
| `0x4800` | `0x00000003` | `xedtx_pcs_tx_cfg[0]` (#1173) / `dtx_tx_cfg[0]` (#1845) 等 | 别名解码：`pondis=1`/`pondis=1,txen=1,scren=0` 等，需先确定 active mode |
| `0x4801` | `0x00000003` | `dtx_pon_txdis_hwsel[0]` (#1174/#1449 等) | `pondis_hw=1, hw_sel=1`（另有别名 `pondis=1,hw_sel=1`） |
| `0x4814` 等 | 0x3 | `xedtx_link_statu[0]` (#1186) 等大量别名 | `link_status=0,remote_fault=0,p2p_drop_en=1` 等；该区是密集多模式/多实例重叠区，**不能据此单独断言物理链路状态** |

说明：原厂表包含 16 个通道/多种 PON 模式（EPON/GPON/XGPON），同一 raw 地址可能有多个别名，且 `0x44ef–0x49ff` 等区域存在大量默认值 `0x3` 的表项；上表“可靠解码”以 mod0 顶层公共寄存器为主。`edtx_*`/`dtx_*`/`xedtx_*` 等与发送/自协商/链路相关的字段是下一步验证候选，不当作已验证的物理链路结论。

### 18.4 对下一轮实机探测的指导（仍未写任何寄存器）

1. **已可确定的安全边界**：实机配置后顶层状态显示 `pub_init_done/p0_init_done/lb_pub_init_done=1`、`gt0_txresetdonw=1/gt0_rxresetdonw=1`、`pon_falut=0/pon_absent=0`；但 `edtx_tx_cfg[0].txen=0 & pondis=1`（以及 dtx 别名 `txen=0 & pondis_soft=1`）表明发送默认处于关闭/禁用候选状态，符合“FPGA 配置完成但下游 OLT 尚未初始化、激光尚未打开”的现状。**不要在没有先读出并保存全部 TX/激光/复位相关寄存器、且确认 active 模式与位域前贸然写 0x4400 等寄存器。**
2. 下一轮 RAM-only 会话可先用只读工具读取 FPP 表列出的全部直接寄存器（包括值为 0 和全1 的项），按 `fpp_regdb_fields.txt` 给每个地址/别名建立基线；再结合 `OltMac_ZTE_*`/`dba_*`/`FPP_Drv_Get_PloamDnCtrl`/`FppSetOnuSnToMem` 等函数的调用常量，找出真正的初始化写序列。
3. 仍需完成 UX3326 侧：adapter 1 的硬件归属、`bsp_ux3326_reset` 的板级 GPIO；只有在确认不会触碰 p0-9/p0-10 Buck PWM 后才在 RAM 内核里启用相应 I2C 并做 0x60 只读 DDM/ID 验证。当前未点亮激光、未接 G1610 上线。

## 19. 首次可控写路径验证：`olt_led0`/`olt_led1` 可逆置位/清零（RAM-only，2026-12-27 16:27–16:31）

> 本轮仅对 FPP 数据库明确命名且只有单比特 `light_on` 的 `olt_led0`(raw `0x0007`) / `olt_led1`(raw `0x0008`) 做了可逆写测试；**没有写任何激光/TX disable/SerDes/MAC/DBA/PLOAM 寄存器，没有开激光，没有碰 Flash**。原始日志 `logs/ram3-20261227/`。

### 19.1 第三次纯 RAM 启动并再次确认 DONE=1

- 16:27:19 左右官方系统加载 `g7615_warm_recovery.ko`（SHA256 `bf8535fa…026827`）返回0，dmesg `[454.209074] g7615_warm_recovery: SYZH cookie armed at 9fffff80`；16:27:53 `sync; reboot`。
- 16:28:28 `http://192.168.113.1/status`：`recovery_reason=warm_force_httpd`、`zero_boot_writes=true`、`layout=prod-single-104`、`active_slot=A`、`M6.19-OPEN`。证据 `recovery_status.json`。
- `/upload` 最终 initramfs（24,168,100 B，SHA256 `89b0d7c0…c3967fced`）`bundle_valid=true`；16:28:35 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；16:29:13 RAM ZWRT SSH 就绪。证据 `upload_response.json`、`boot_ram_response.json`。
- RAM 系统内嵌三文件哈希与 §16/§17 一致；`insmod g7615_gpio_probe.ko experiment_done=1` 返回0，`word2 0007fbcf -> 0007fbef`；`insmod g7615_bitbang_loader.ko do_load=1` 返回0：
  ```text
  [   41.172596] g7615_bitbang: start len=3789476 bank1 DATA=67d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   65.147450] g7615_bitbang: done len=3789476 bank1 DATA=7690 (before 67d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  最终快照 `bank1 DATA=7690`（bit12=1）。证据 `ram_boot_done.txt`、`final_state_before_reboot.txt`。

### 19.2 写帧实机验证（只允许两个 LED 地址）

- 新工具 `probe/g7615_spidev_led.c` → 静态 ELF `probe/g7615_spidev_led`，SHA256 `30795e33714a5c6dd7cf1e1e4854b9c7b3efdd94d63e4e7b11efefc340119de2`。它**硬编码白名单**只接受 `--set-led <0|1> <0|1> /dev/spidev1.0`，对应 raw `0x0007`/`0x0008`，值只有0/1；其他地址一律拒绝。
- 写帧按第17节还原的原厂 `spi_writebs` 格式：7 B = `{0x80|addr_hi7, addr_lo, val_be32(4B), 0x00}`，经 `/dev/spidev1.0` 一笔 full-duplex 7字节 mode0/8bit/1MHz 发送；实际 MOSI 例如 LED0=0 为 `80 07 00 00 00 00 00`，LED0=1 为 `80 07 00 00 00 01 00`。
- 基线（未写前）：raw `0x0007=0x00000001`，raw `0x0008=0x00000001`；`0x0000=0x20230703`、`0x0005=0x15`、`0x0009=0x63`、`0x000a=4`、`0x2300=0x20180601`、`0x2301=1`、`0x2302=1`、`0x2314=0x30000040`、`0x2501=1`、`0x4403=1`、`0x4400=5`。证据 `fpga_baseline_before_led_write.txt`。
- 实机四次可逆写（每次 `ioctl=7` 返回成功，随后立即用只读工具回读）：

  | 操作 | 写入帧（MOSI 7B） | 回读 raw0x0007 | 回读 raw0x0008 | 结果 |
  |---|---|---:|---:|---|
  | 初始基线 | — | `0x00000001` | `0x00000001` | — |
  | 写 LED0=0 | `80 07 00 00 00 00 00` | **`0x00000000`** | `0x00000001` | LED0 位清零，LED1 不变 |
  | 写 LED0=1 恢复 | `80 07 00 00 00 01 00` | `0x00000001` | `0x00000001` | 恢复 |
  | 写 LED1=0 | `80 08 00 00 00 00 00` | `0x00000001` | **`0x00000000`** | LED1 位清零，LED0 不变 |
  | 写 LED1=1 恢复 | `80 08 00 00 00 01 00` | `0x00000001` | `0x00000001` | 最终恢复原始值 |

- 写 LED0=0 后同时回读 `0x0005=0x15`、`0x000a=4`、`0x4400=5`、`0x0000=0x20230703` 均未变；全部恢复后最终快照：`0x0000=0x20230703`、`0x0005=0x15`、`0x0007=1`、`0x0008=1`、`0x0009=0x63`、`0x000a=4`、`0x2300=0x20180601`、`0x2301=1`、`0x2302=1`、`0x4400=5`、`0x4413=0x01a00080`，`bank1 DATA=7690`（DONEbit12=1），dmesg 无新增错误。证据 `led0_write_0_readback.txt`、`led_restore_and_led1_toggle.txt`、`final_state_before_reboot.txt`。
- **结论**：原厂 `0x36` 写帧在本机 RAM 环境经 SSP0 实测有效；可对具名寄存器做按位、可回滚的写操作。只读回读证明寄存器位被正确修改并恢复；没有肉眼观察物理 LED 亮度。此结果只验证 `olt_led0/olt_led1` 两个白名单寄存器，不代表已验证 TX/激光/OLT MAC 写入序列。

### 19.3 重要异常：高地址重叠视图读数不稳定（使 §18 的候选字段更需谨慎）

- 本次会话基线读取时发现：raw `0x4800`、`0x4801`、`0x4814` 多次单独读取均返回 `0x01a00080`，与 raw `0x4413` 同值；而 §17 的上一会话完整扫描中这三个地址均为 `0x00000003`。重试（先单独读 `0x4800`，再读 `0x0000/0x0007`）仍如此，而 `0x0000/0x0005/0x0007/0x0008` 等顶层寄存器正常。证据 `fpga_baseline_before_led_write.txt`、`spi_retry_anomaly.txt`。
- 解释候选：mod4 `PUB` 与 mod5 `PONMAC` 的寄存器窗口在 FPP 表中存在地址重叠/多通道别名；某些读可能受 bank/latch/通道选择或保留空间镜像影响，具体机制未确认。**因此 §18 对 `0x4413 edtx_an_status.link_status=0`、`0x4800 xedtx_pcs_tx_cfg`/`0x4814 xedtx_link_statu` 等高位地址的位域解读只保留为静态候选，不能当作已实机确认的 HSGMII/光口链路状态。** 顶层 mod0 寄存器（version/init/led/serdes_rst/optical_state）跨三次 RAM 会话一致，且 LED 写读回闭环已证，可靠性高。
- 下一步：在 RAM 会话先用已知写读可逆寄存器（仅 LED）确认异常是否由某次特定读触发；给读工具增加“每次读前重新设置/读后延时/换速/连续两次一致性”校验，或通过 `fpp_reg_read32` 同样的分离 tx3/rx4 时序而非单笔7B full-duplex，来区分 SSP0 驱动时序与 FPGA 寄存器窗口 bank 行为。只有候选状态寄存器能稳定、可重复读回并与真实硬件事件对应后，才用于 OLT/激光初始化。

### 19.4 收尾

16:30:15 RAM 系统 `sync; reboot`；16:30:58 `192.168.1.1:22` 恢复，官方强口令登录确认 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈34 s、根 `overlayfs:/overlay`、`syzygy,layout=prod-single-104`；`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_spidev_*` 和 g7615 模块全部消失。Flash 未改，官方系统保持在线。证据 `official_after_reboot.txt`。

## 20. 高地址读数异常根因定位：未映射地址“幽灵镜像” + 三 seed 校验后的真实有效寄存器地图（RAM-only，2026-12-27 16:31–16:36）

> 本轮仅 RAM-only 只读诊断（另加载既有诊断/位操作模块配置 FPGA），无任何寄存器写、无激光、无 Flash 写。原始日志 `logs/ram4-20261227/`。**本节修正 §17/§18 中受幽灵读数污染的非零寄存器统计。**

### 20.1 第四次 RAM-only 启动与配置前对照

- 官方系统加载 `g7615_warm_recovery.ko`，dmesg `[89.061684] g7615_warm_recovery: SYZH cookie armed at 9fffff80`；16:31:58 reboot；16:32:33 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104, active_slot=A`。证据 `recovery_status.json`。
- `/upload` 终版 initramfs SHA256 `89b0d7c0…c3967fced`，`bundle_valid=true`；16:32:40 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；16:33:19 RAM SSH 就绪。证据 `upload_response.json`、`boot_ram_response.json`。
- **配置前对照**（尚未 insmod 诊断/位操作模块）：`/dev/spidev1.0` 已存在，但用同款读帧读 raw `0x4800/0x0000/0x4413/0x0007` 全部返回 `rx=ff ff ff ff ff ff ff` → `0xffffffff`。证据 `preconfig_spi_reads.txt`。这是“配置后读到的结构化值确实来自已配置 FPGA”的直接对照。
- 加载既有模块：`DIAG_RC=0`、`BITBANG_RC=0`；dmesg：
  ```text
  [   43.430050] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [   44.443768] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   68.387410] g7615_bitbang: done len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  最终快照 `bank1 DATA=3690`（bit12=1），DONE 保持。证据 `ram_boot_done.txt`、`final_state_before_reboot.txt`。

### 20.2 异常现象与直接证据：未映射高地址会“镜像”上一次 PONMAC 有效读值

新只读诊断工具 `probe/g7615_spi_diag.c`（SHA256 `3f5522d3eee97ce449c95ba1e51376390ebbb368a5bbccdd74fcfaf3a8b27a65`）可在指定速度/每次读前延时/dummy 字节下连续读并打印单调时间戳与原始 RX。未做任何写帧。

- 配置后**首次**访问高地址（之前未读 PONMAC 寄存器）：`0x4800 → 0x00000000`（连续读仍是0）。证据 `postconfig_high_first_1mhz.txt`。
- 紧接着读 `0x4413 → 0x01a00080` 后，再读 `0x4800` 就变成 `0x01a00080`；读 `0x0000/0x0005/0x0007/0x2300` 后高地址仍是旧镜像，但读 `0x4400 → 5` 后 `0x4800 → 5`，读 `0x44ef → 3` 后 `0x4800 → 3`。证据 `mirror_latch_test_1mhz.txt`。
- 换 seed 复核：序列 `[0x4413, C]` 与 `[0x4400, C]`：
  - `C=0x44c0` 两次均 `0`；`C=0x44c7` 两次均 `0x00010002`；`C=0x44ee` 两次均 `0`；`C=0x44ef` 两次均 `3` → 这些是真实独立读数。
  - `C=0x44d0` 两次分别得到 `0x01a00080` 与 `5`（随前一次 seed 改变）；`0x44f0/0x4500/0x4600/0x4700/0x47ff/0x4800` 同样随 seed 返回 `0x01a00080` 或 `5` → **幽灵镜像读数，不是这些地址的真实寄存器值**。证据 `ghost_boundary_probe.txt`。
- 结论：该 bitstream 下部分高地址未实现/未解码；读它们时 MISO 数据保持/重现上一次有效 PONMAC 寄存器读值。上一轮 `0x4800=0x01a00080` 并非该地址真实内容；同理 §17 扫描中 `0x44ef–0x49ff` 大片“非零/密集表/值3”绝大多数是这种幽灵回显。

### 20.3 三 seed 自动校验与权威有效地图

`probe/g7615_spi_validate.c`（SHA256 `1f1b93915149c15fe75229a8834a0d150c0d0aa809743af0d8ed5f1cd5319597`）对每个候选地址 C 做三次 `[seed_i, C]`：
seed 寄存器（均为已证实真实寄存器）`0x4400→0x00000005`、`0x4413→0x01a00080`、`0x4410→0xb6ab31e0`。若 C 在三次试验中分别等于对应 seed 值，判为 **ghost/mirror**；否则判为真实读数并检查三次一致。工具只发只读帧。

实机校验结果（1 MHz mode0，`errors=0`，`unstable=0` 除已知动态 `0x000f`；原始输出 `ghost_validate_*.txt`）：

| 区间 | 真实且值非平凡（非0/非全1） | ghost/mirror | 说明 |
|---|---:|---:|---|
| `0x0000–0x43ff` | 138 个稳定 + `0x000f` 动态（合计139） | 该区间未出现 seed 镜像；但有大量地址恒返 `0xffffffff` 或0 | 全1/0 地址不能都当作已实现；`0x0001/0x0003` 等由 FPP 明确命名的全1寄存器除外 |
| `0x4400–0x4800` | 24（工具列出的稳定非平凡21 + 跳过的3个 seed） | 961 | `0x44c0/0x44c7/0x44ee/0x44ef` 等真实；`0x44d0/0x44f0/0x4500…0x4800` 为 ghost |
| `0x4801–0x7fff` | 21 个，全部在 `0x4a06–0x4b18` | 1535（集中在 `0x4801–0x4a05` 等空洞） | 其余多为0/全1；未把恒0/恒全1当已实现 |

- **全图权威统计：184 个有非平凡非零读值的真实地址（183 稳定 + 1 动态 `0x000f`），其中 163 个直接匹配到 FPP 具名寄存器并解码位域；21 个暂无直接命名/为保留寄存器。** 另有 `0x0001/0x0003` 等合法全1寄存器。上一轮“1525 个非零”作废：其中约1340个是幽灵镜像；`logs/ram2-20261227/fpga_regmap_run2_nonzero.csv` 与 `logs/xpondrv/fpga_regs_decoded.txt` 仅保留作历史原始数据，**不得再作为真实寄存器清单使用**。
- 新权威产物：`logs/ram4-20261227/validated_regmap.csv`（184行：raw index、byte offset、值、是否动态、FPP名）、`logs/ram4-20261227/validated_regs_decoded.txt`（含位域解码）、`logs/ram4-20261227/validated_map_summary.txt`；生成脚本 `scripts/validated_map_decode.py`（使用 `logs/xpondrv/fpp_regdb_fields.json`）。

### 20.4 幽灵校验后仍成立的关键实机语义

- **顶层 mod0（多次会话稳定，配置前全FF对照）**：`0x0000 version_data.version_date=0x20230703`；`0x0001 check_data=0xffffffff`；`0x0003 pon_irq_mask=0xffffffff`；`0x0004 pon_irq_sta=0`；`0x0005 init_sta {pub_init_done=1,p0_init_done=1,lb_pub_init_done=1}`；`0x0007/0x0008 olt_led0/1 light_on=1`（且 §19 已写读闭环）；`0x0009 serdes_rst_state {gt0_txresetdonw=1,gt0_rxresetdonw=1}`；`0x000a optical_state {pon_falut=0,pon_absent=0}`（保留位bit2=1）。`0x0002=0x60d46540`、`0x000c=0x84`、`0x0010–0x0013` 未命名；`0x000f` 唯一动态（本轮采样 `0xa5c0041f/5f`，高位随时间漂移，疑似自由计数器）。
- **PONMAC 真实寄存器 `0x4400`/`0x4413`**：两者本身是真实地址（同时作为校验 seed）。`0x4400=0x00000005`，FPP 模式别名 `edtx_tx_cfg[0]` 解码 `txen=0, pondis=1`（另有 `dtx_tx_cfg[0]` 别名 `txen=0, pondis_soft=1, scren=1`）；`0x4413=0x01a00080`，`edtx_an_status[0]` 解码 `an_complete=0, link_status=0, remote_fault=0, an_ablity=0`。这两个是真实可重复读值，不再受 ghost 影响；但同址多模式别名哪个是该 bitstream 的 active 语义、以及 `edtx_an_status` 是否正对应下行 HSGMII 对 host 的自协商，仍需硬件事件/进一步验证。**之前对 `0x4800/0x4801/0x4814` 的 TX/link 解读作废（幽灵地址）。**
- **PUB（mod4）真实状态/配置**：`0x4035=1` → `gpon_initial_done[0].gpon0_init_done=1`；`0x4037=0x3ee` → `gpon0_plm_int_cfg` 中断使能位；`0x4022=0x10` → `xepon_gint_sta[0]` 位域 `xepon_ponlos=1` 其余0；`0x4055=0x03e81000` → `greg_rogue_cfg0[0] {dba_close_time=1000,sd_detect_times=1,pon_select=0,...}`；`0x4236=3` → `urx_init_done[0] {udbr_init_done=1,urxr_init_done=1}`；`0x4240=3` → `rxsts[0] {losas=1,rxrdy=1,opt_sd_status=0,rxerr=0,bserr=0}`（这些是真实读值；是否最终工作状态仍需结合驱动初始化）。
- **DBA（mod5 PONMAC）真实寄存器 `0x4a06–0x4b18`**：`0x4a06=1 (dba_bwmst/dba_sta done=1)`；`0x4a44=0x00010000` → `dba_cbac[0].cbardy_g=1`；`0x4a89=7` → `dba_init_done[0] {br_init_done_2=1, br_init_done_1=1, bwmap_init_done=1}`；`0x4a8a=0x00010001 dba_fifo_gap`；`0x4ac0=0x00040200 dba_access`；`0x4ac1=0x44282020 dba_bacfg1/dba_access2`；`0x4ac3=0x0012fc04`；`0x4ac7=0x201fff00`；`0x4ac8=0x00012ef4`；`0x4ac9=0x0000959c`；`0x4acc=0x6411b4c3`；`0x4ace=0x00000032`；`0x4acf=0x1fff1fff dba_new_header`；`0x4ad1=0x0000027f`；`0x4ad3=2`；`0x4ad4=0x21002100 dba_plo_byte1_g`；`0x4ad9=0x00000500`；`0x4adc=0x21002100`；`0x4b10=0x00012ef4`；`0x4b18=0x01000000 dba_br_sta3[0] {ba2br_mode=1,...}`。完整位域见 `validated_regs_decoded.txt`。这些表明 FPGA 配置后 DBA/PONMAC 已有一组复位默认状态与若干初始完成位；不能仅据“done=1”推断 OLT 已能承载业务或 G1610 可注册。
- 其它真实寄存器还包括 `0x2004–0x2512` 的 PUB 通道配置（`rsmcon_0[0].rsm_en0=0`、T-CONT 范围 `gpon_omci_tcont_start=256/end=1020`、`gpon_eth_tcont_start=0/end=63`、`xgpon_omci_tcont_start=1024/end=1791`、`xgpon_eth_tcont_start=64/end=127`、`pub_init_done=1` 等），以及 `0x0100–0x0229` 的 FIFO/OMCI 配置。全量184行见 CSV。

### 20.5 收尾

16:35:09 `sync; reboot`；16:35:52 官方 SSH 恢复，16:36 左右验证：`ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、`overlayfs:/overlay`、`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_spi_diag`、`/tmp/g7615_spi_validate` 和 g7615 模块全部消失；Flash 未写，官方系统在线。证据 `official_after_reboot.txt`。

下一步：① 以 `validated_regmap.csv` 为唯一基线，不再使用被幽灵污染的高地址候选；② 对真实寄存器 `0x4400` TX cfg 的 `pondis/txen`、`0x4413` AN/link、PUB 的 `xepon_ponlos/rxsts` 做进一步只读/可逆验证并关联真实光口事件；任何 TX/激光写前先保存原值并确认不会误开激光；③ UX3326 adapter1/复位 GPIO 仍未解，需继续从原厂非 kmodule 代码或安全板级探测推进。

## 21. 真实 PONMAC 寄存器单比特可逆写试验：`0x4412` bit12 写入未保持（RAM-only，2026-12-27 16:37–16:40）

> 本轮在第五次 RAM-only 会话中，仅对已验证真实寄存器 raw `0x4412`（FPP `edtx_an_ctrl[0]`，候选 `an_en` bit12）尝试一次单比特写并自动回读/恢复；**未改 `0x4400 edtx_tx_cfg`（保持 txen=0/pondis=1）、未开激光、未改 Flash**。原始日志 `logs/ram5-20261227/`。

### 21.1 第五次 RAM-only 启动与 DONE=1

- 官方系统 `insmod /tmp/g7615_warm_recovery.ko` 返回0，dmesg `[113.404069] g7615_warm_recovery: SYZH cookie armed at 9fffff80`；16:37:17 `sync; reboot`；16:37:47 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104`。证据 `recovery_status.json`。
- 最终 initramfs SHA256 `89b0d7c0…c3967fced`，`/upload` `bundle_valid=true`；16:37:53 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；16:38:32 RAM ZWRT SSH 就绪。证据 `upload_response.json`、`boot_ram_response.json`。
- 配置前 `g7615_spi_diag` 读 raw `0x4412/0x4413/0x4400` 全为 `0xffffffff`。加载既有模块 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   40.885255] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [   41.896138] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   65.947481] g7615_bitbang: done len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  最终快照 `bank1 DATA=7690`（DONEbit12=1）。证据 `ram_boot_done_and_an_baseline.txt`、`final_state_before_reboot.txt`。

### 21.2 PONMAC 公共寄存器基线与 FPP 位域

配置后直接只读：

| raw | 值 | FPP 名称/位域（mod5=PONMAC，flags1 数组通道0） |
|---:|---:|---|
| `0x4400` | `0x00000005` | `edtx_tx_cfg[0]`：bit0 `pondis=1`、bit1 `txen=0`、bit6/5/4/3 均0；别名 `dtx_tx_cfg[0]` 解为 `pondis_soft=1,txen=0,scren=1,aesen=0,fecen=0` → **发送禁用候选** |
| `0x4410` | `0xb6ab31e0` | `edtx_idlecnt[0]` / `psync_cfg[0]` 多别名（真寄存器；字段语义 active 模式待定） |
| `0x4412` | `0x000003e8` | `edtx_an_ctrl[0]`：字段 `loopback_en` bit14、`an_en` bit12、`rsvtart_an` bit9、`p2p_drop_en` bit0。0x3e8 的置位为 bits9/7/6/5/3 → `an_en=0,loopback_en=0,p2p_drop_en=0,rsvtart_an=1` |
| `0x4413` | `0x01a00080` | `edtx_an_status[0]`：`an_complete` bit5=0、`remote_fault` bit4=0、`an_ablity` bit3=0、`link_status` bit2=0；bit7=1 为未文档化位 |
| `0x4414` | `0x000000b6` | `edtx_an_local_base[0]`（AN 本地基页） |
| `0x4415` | `0xab31e055` | `edtx_an_lp_base[0]`（读到的链路伙伴基页值，AN 未开时的复位/残留值） |
| `0x4416` | `0x00000000` | FPP `link_timer`（默认0x1312d0，实际读0） |
| `0x4a89` | `0x00000007` | `dba_init_done[0]`：`br_init_done_2=1,br_init_done_1=1,bwmap_init_done=1` |

### 21.3 单比特写试验及结果：写入未粘滞，状态无变化

- 新工具 `probe/g7615_ponmac_an_test.c` → `probe/g7615_ponmac_an_test`，SHA256 `eeab439752f15827db8847959d24af5d32a4be6adfc0f63b6fd7c37e9c8cd3d2`。**硬编码只操作 raw `0x4412` 的 bit12**：读取原值必须等于已知复位态 `0x000003e8`，否则中止不写；写 `orig|0x1000=0x000013e8`；每100 ms 回读 `0x4412` 与只读状态 `0x4413`，并在第0.5/1.0/2.0 s 回读 `0x4414/0x4415/0x4400`；最后写回原值 `0x3e8` 并验证。工具不包含其他寄存器写路径。
- 实机执行结果（`ponmac_an_toggle_test.txt`）：
  - 执行前：`0x4400=5`、`0x4412=0x3e8`、`0x4413=0x01a00080`、`0x4414=0xb6`、`0x4415=0xab31e055`、`0x4416=0`。
  - 向 `0x4412` 发送写值 `0x000013e8`（ioctl未报错）；**从 100 ms 到 2000 ms 共20次回读 `0x4412` 全部仍是 `0x000003e8`，没有一次读到 bit12=1**。
  - 全程 `0x4413` 始终 `0x01a00080`：`an_complete=0, link_status=0, remote_fault=0`；`0x4414=0xb6`、`0x4415=0xab31e055`、`0x4400=5` 均不变。
  - 结束时写回原值0并回读：`restore ioctl_rc=0 readback=0x000003e8 RESTORED_OK`；随后直接只读复核 `0x4400=5,0x4412=0x3e8,0x4413=0x01a00080,0x4414=0xb6,0x4415=0xab31e055,0x4416=0`，顶层 `0x0000=0x20230703,0x0005=0x15,0x0009=0x63,0x000a=4,0x4a89=7` 与 DONE(`bank1 DATA=7690`) 均未变，dmesg 无新增错误（`final_state_before_reboot.txt`）。工具返回0仅表示“最终恢复成功”，写入未保持由逐次回读如实记录。
- **结论与边界**：原厂 `0x36` 写帧对 mod0 `olt_led0/olt_led1` 有效（§19），但对真实 PONMAC 寄存器 `0x4412` 的这次写没有产生可观测保持。可能原因包括：该块在当前模式/时钟复位状态下写被忽略或只读保护；`an_en` 在 `pondis=1/txen=0` 条件下被硬件自动清零；或 active 模式并非 `edtx`（多模式别名），实际寄存器位定义不同。**不能声称 AN 已使能或链路已测试；也不能把“真实地址”当作“可直接写”。** 在尝试任何 TX/PON 使能前，必须先弄清 PONMAC 的全局时钟/复位/模式与厂商初始化写序列。
- 本轮仅此一次对 `0x4412` 的 bit12 写尝试，随后原值恢复；未写 `0x4400`、未写 DBA/OMCI/激光，未碰 Flash。

### 21.4 收尾

16:39:18 `sync; reboot`；16:40:01 官方 SSH 恢复。验证：`ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、根 `overlayfs:/overlay`；`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_ponmac_an_test`、`/tmp/g7615_spi_diag` 与 g7615 模块全部消失；Flash 未改，官方系统在线。证据 `official_after_reboot.txt`。

下一步：① 静态追踪原厂 PONMAC 写保护/初始化：`fpp_reg_write32` 对 flags1/字段的写流程、`fpp_ponmac_ind_write`、`fpp_epon_edtx_indir_write`、`set_gdtx_tx_cfg*`/`set_xgdtx_tx_cfg*` 等，确定是否需要先写使能/解除复位/选择模式；② 对真实可写的非 TX 配置位做小范围可逆试验以确认 PONMAC 写生效条件；③ 继续 UX3326 adapter1/复位与光模块上电/DDM 路径。

## 22. 修正 §21 解读：active 别名是 `dtx_*` 而非 `edtx_an_*`；`0x4412` 有效字段写读闭环成功（RAM-only，2026-12-27 16:41–16:44）

> 第六次 RAM-only 会话。首次对**真实 PONMAC 寄存器的有效可写字段**完成“写→持续回读→恢复→校验”闭环，并澄清上轮 bit12 未保持的原因。仍未写 TX enable/pondis、未开激光、未写 Flash。原始日志 `logs/ram6-20261227/`。

### 22.1 静态+实机对照：0x4400–0x44ef 的复位默认值逐项吻合 `dtx_*` 寄存器集（#1433–#1448）

§21 把 `0x4412` 当作 `edtx_an_ctrl.an_en`，但 FPP 数据库同一地址还有另一组模式别名 `dtx_*`。把实机只读值与两组默认值逐一对照：

| raw | 实机值 | `dtx_*` 别名与默认值（FPP db#） | 吻合 |
|---:|---:|---|---|
| `0x4400` | `0x00000005` | `dtx_tx_cfg[0]` #1433：`pondis_soft` bit0默认1、`txen` bit1默认0、`scren` bit2默认1、`aesen` bit4默认0、`fecen` bit3默认0、`tx_bit_order_cfg` bit5默认0 → 值5 | 精确 |
| `0x4403` | `0x00000001` | `dtx_tx_sta[0]` #1435 `dtx_tx_sta` 默认1 | 精确 |
| `0x4410` | `0xb6ab31e0` | `psync_cfg[0]` #1443 默认 `0xb6ab31e0`（而 `edtx_idlecnt` 默认0x40不吻合） | 精确 |
| `0x4412` | `0x000003e8` | `dtx_idle_insertcnt[0]` #1445：`idle_insert_cnt` **bits[10:0]** 默认 `0x3e8=1000` | 精确 |
| `0x4413` | `0x01a00080` | `dtx_idle_level[0]` #1446：`thrsvh_up` bits24..16 默认 `0x1a0`、`thrsvh_down` bits8..0 默认 `0x80` | 精确 |
| `0x4414` | `0x000000b6` | `dtx_idle_cfg0[0]` #1447 `data` bits7..0 默认 `0xb6` | 精确 |
| `0x4415` | `0xab31e055` | `dtx_idle_cfg1[0]` #1448 `data` 默认 `0xab31e055` | 精确 |
| `0x4417` | `0x00000020` | `dtx_send_delay[0]` #1450 `send_delay` 默认 `0x20` | 精确 |
| `0x4421` | `0x00000002` | `dtx_disfrag[0]` #1455：`dtx_min_pli` bits7..1 默认1 → bit1=1，`dtx_disfrag_en` bit0默认0 | 精确 |
| `0x4422` | `0x00000001` | `dtx_ram_ini_finish[0]`（别名） `dtx_onusta_ram_init_finish` 默认1 | 吻合 |

多个独立寄存器同时精确等于 `dtx_*` 复位默认，而 `edtx_an_ctrl/status` 解释需要把 `0x4412` 的1000当作随机位、并把 `0x4413` 未文档化 bit7=1 当残留，明显后者不自然。**结论：当前 bitstream/模式下该块 active 语义是 `dtx_*`（GPON/下行发射相关），`edtx_an_*` 只是同址的其它模式别名。** 因此：
- §21 的 `0x4412=0x3e8` 实际是 `dtx_idle_insertcnt.idle_insert_cnt=1000`（11位字段）；bit12=0 只是超出该字段的保留位，写 `0x1000` 被硬件忽略/读回0**不能说明寄存器写保护**。
- §18/§20 中 `0x4413 edtx_an_status.link_status=0/an_complete=0` 的解读应降级为“非 active 别名”；它不是已确认的 AN 状态。当前 `0x4413` 应读作 `dtx_idle_level {thrsvh_up=416, thrsvh_down=128}`。
- `0x4400` 的 active 解码为 `dtx_tx_cfg[0] {tx_bit_order_cfg=0, aesen=0, fecen=0, scren=1, txen=0, pondis_soft=1}` → **`txen=0` 是当前发射未使能的关键依据**。`pondis_soft=1` 的极性不能仅凭名字推断：§23 发现厂商 `Drv_G_LinkActive` 会把 `txen` 与 `pondis_soft` 同时写1，故不能单凭 `pondis_soft=1` 断言禁用；`txen=0` 与 `Drv_G_LinkDeactive` 写 `txen=0` 明确对应关闭。
- `0x4410` 当前应读作 `psync_cfg=0xb6ab31e0`（真值，不是 edtx_idlecnt）。

### 22.2 第六次 RAM-only 启动与 DONE=1

- 官方系统 `insmod g7615_warm_recovery.ko` 返回0，dmesg `[99.737001] SYZH cookie armed at 9fffff80`；16:41:12 reboot；16:41:47 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104, active_slot=A`。证据 `recovery_status.json`。
- `/upload` 终版 initramfs SHA256 `89b0d7c0…c3967fced` `bundle_valid=true`；16:41:53 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；16:42:40 RAM SSH 就绪。证据 `upload_response.json`、`boot_ram_response.json`。
- 配置前先运行新测试工具：读到 `0x4400/0x4412/0x4413=0xffffffff`，工具立即 `ABORT: unexpected baseline, no write performed`，返回3 → 再次证明写工具的前置校验有效、未配置 FPGA 不写。配置后 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   49.347343] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [   50.358532] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   74.337413] g7615_bitbang: done len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  配置后快照 `bank1 DATA=3690`（DONEbit12=1）。证据 `ram_boot_done.txt`。

### 22.3 有效字段写试验：`idle_insert_cnt 1000 → 1001 → 1000`

- 新工具 `probe/g7615_ponmac_idle_test.c` → `probe/g7615_ponmac_idle_test`，SHA256 `10bf0857adee582450a47ec3b3dbb5b5926ff47f55f2e9645b74ecebe83ed27e`。硬编码只操作 raw `0x4412`：要求基线 `0x4400==5` 且 `0x4412==0x3e8`，否则中止不写；写入有效字段内的新值 `0x3e9`（`idle_insert_cnt=1001`）；每100 ms 回读一次共10次，期间也回读 `0x4400/0x4413`；最后写回 `0x3e8` 并验证。不包含其它寄存器写路径，不写 `txen/pondis_soft`。
- 实机（`ponmac_idle_insertcnt_write_test.txt`，耗时约1.3 s）：
  ```text
  before: 0x4400=0x00000005 (txen=bit1=0 pondis_soft=bit0=1), 0x4412=0x000003e8, 0x4413=0x01a00080
  WRITE raw=0x4412 value=0x000003e9 (idle_insert_cnt=1001)
    t=100ms..1000ms 共10次: 0x4412=0x000003e9 STUCK_NEW
  during/end: 0x4400=0x00000005, 0x4413=0x01a00080
  RESTORE raw=0x4412 value=0x000003e8
  restore_rc=0 readback=0x000003e8 RESTORED_OK; 0x4400=0x00000005; 0x4413=0x01a00080
  RESULT: field_write_was_observable
  IDLE_TEST_RC=0
  ```
  dmesg 无新增错误。**结论：真实 PONMAC 寄存器的有效可写字段能够被原厂 `0x36` 帧修改、持续保持并被读回；写入值恢复到默认1000；发射配置 `0x4400` 与 `0x4413` 未变。** 这修正了 §21 “PONMAC 写未生效”的解读：只是写了保留位。

### 22.4 记录透明性说明（收尾快照命令的误操作）

- 在专用试验已 `RESTORED_OK` 之后，收尾快照命令为了少打印几行把 `g7615_ponmac_idle_test ... | head -3` 接入 `FINAL_REGS`；`head -3` 提前关闭管道，工具在再次写入 `0x3e9` 后可能因 SIGPIPE 在恢复前终止，随即执行了 `sync; reboot`。因此 `final_snapshot_gpio_done_and_accidental_test_rerun.txt` 的 GPIO/DONE 部分（`bank1 DATA=7690, DONEbit12=1`）有效，但其 `FINAL_REGS` 不能当作恢复后状态；已改名并写 `NOTE_final_snapshot.txt` 说明。**权威试验记录是 `ponmac_idle_insertcnt_write_test.txt`，其中完整执行了10次回读、显式恢复写与 `RESTORED_OK`。** 即使快照重跑瞬时留下了1001，也只是 RAM 中 FPGA 易失配置；重启后 FPGA 未配置，官方持久系统运行，之前每次重新加载位流后 `0x4412` 均回到默认 `0x3e8`。无持久影响。

### 22.5 收尾与下一步

16:43:21 `sync; reboot`；16:44:04 官方 SSH 恢复，验证 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈33 s、`overlayfs:/overlay`、`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_ponmac_idle_test`、g7615 模块全部消失，Flash 未改，官方在线。证据 `official_after_reboot.txt`。

下一步：① 已确认 active PONMAC 为 `dtx_*` 集，继续解析 `dtx_cmd/indirect` 窗口（TX MAC/DBA/GEM RAM 表）、`dtx_tx_cfg` 的 `pondis_soft/txen/scren/aesen/fecen` 与 `dbip_insert_err` 等，找出厂商使能/关闭发送的序列；② 在 UX3326 光模块上电、DDM/校准、激光安全路径未明前，**不要仅凭会写就打开 `txen/pondis_soft`**；③ UX3326 adapter1/复位 GPIO 仍需继续。

## 23. 静态定位厂商 `gdtx_*` 硬件访问 API：FPP reg#1433=`dtx_tx_cfg` 与使能/关闭序列线索（离线，未操作设备）

> 本轮在完成 §22 实机有效字段写闭环后继续离线反汇编 `xpondrvARM32.bin`；新增反汇编 `logs/xpondrv/gdtx_link_sequence.disasm.txt`。未重启、未写新寄存器。

### 23.1 `gdtx_*` 访问器直接使用 FPP 数据库寄存器号 #1433

- `set_gdtx_tx_cfg(channel, u32 value)` @ `0x18cb30`：把第二参数作为原始 u32 值，直接调用 `hal_fpp_direct_reg_write(channel, reg_id=1433, value)`；`get_gdtx_tx_cfg(channel, &out)` @ `0x18cbfc` 调用 `hal_fpp_direct_reg_read(channel, 1433, &out)`。FPP **db#1433 正是 `dtx_tx_cfg`，base `0x11000` → raw `0x4400`**，与 §22 实机 active 默认值精确对应。
- `set_gdtx_tx_cfg_*` 字段级 setter 的模式：先用 `hal_fpp_direct_reg_read(channel,1433,&struct24)` 解码当前寄存器，再修改24字节结构中的一个 u32 字段并 `hal_fpp_direct_reg_write` 回写。由 `set_gdtx_tx_cfg_txen`（@`0x18cf74`，写入 buffer `fp-32` 的 `fp-16`=偏移16）与 `set_gdtx_tx_cfg_pondis`（@`0x18ccc8`，写入 `fp-12`=偏移20）可映射出结构偏移：

  | struct偏移 | 字段（FPP db#1433顺序） | 默认 |
  |---:|---|---:|
  | 0 | `tx_bit_order_cfg` | 0 |
  | 4 | `aesen` | 0 |
  | 8 | `fecen` | 0 |
  | 12 | `scren` | 1 |
  | 16 | `txen` | 0 |
  | 20 | `pondis_soft` | 1 |

  `get_gdtx_tx_cfg`/`set_gdtx_tx_cfg` 外层入口传的也是该24B结构的地址（hal层编码/解码）。§22 的 `0x4400=5` 即这些默认值组合：`scren=1(bit2)` + `pondis_soft=1(bit0)`，`txen=0`。

### 23.2 厂商链路状态机中的 TX 配置写入（静态调用点）

- **关发射**：`Drv_G_LinkDeactive` @`0x17e040` 在 `0x17e124` 调 `set_gdtx_tx_cfg_txen(channel, 0)`。
- **Configure**：`Drv_G_LinkCfgSet` @`0x17c7ac` 先 `get_gdtx_tx_cfg(channel,&buf)`（`0x17cfec`），随后对 buffer 写入：偏移0 `tx_bit_order_cfg=1`、偏移4 `aesen=1`、偏移8 `fecen=配置值`、偏移12 `scren=1`（`txen/pondis_soft` 未在本次改写），再 `set_gdtx_tx_cfg(channel,&buf)`（`0x17d0ac`）。即配置加密/FEC/扰码/位序。
- **Active**：`Drv_G_LinkActive` @`0x17d940` 在 `0x17dc6c` 写 buffer 偏移16=`txen=1`，在 `0x17dc74` 写偏移20=`pondis_soft=1`，随后 `set_gdtx_tx_cfg`（`0x17dc88`）。
- **TxOpen**：`Drv_Gpon_LinkTxOpen` @`0x17dd24` 先 `get_gdtx_tx_cfg`（`0x17def4`），检查局部字段后无条件写 buffer 偏移16=`txen=1`（`0x17df8c`），再 `set_gdtx_tx_cfg`（`0x17dfa4`）。
- 其它调用：`Fpp_Fpga_Register_Add` @`0x32dcdc` 调 `set_gdtx_tx_cfg_pondis(channel, 1)`；`OptTxDisTest` @`0x442298` 调 `set_gdtx_tx_cfg_pondis(channel, arg)` 后再读 CPLD I2C bit0 比较，属测试路径。
- **语义修正**：`txen=0` 明确对应关闭（Deactive 写0，Active/TxOpen 写1）；`pondis_soft` 虽名为 PON disable，但厂商 Active 路径同时写1，说明其寄存器极性/真实含义不能按名字猜测（可能低有效，或还有其它条件）。因此当前应表述为“PONMAC `dtx_tx_cfg.txen=0`，发射未使能”；不再单独用 `pondis_soft=1` 断定禁用。

### 23.3 意义与边界

- 这是首次把厂商带符号的 `gdtx_*` 硬件访问器与实机 active `dtx_*` 寄存器块逐项对上：reg#1433 == raw `0x4400`，默认值/位域全部吻合。厂商至少提供了各字段读改写 API，可作为后续实现/验证的参考。
- 注意 `gdtx_*` 属于 `xpondrvARM32.bin` 的通用 GPON MAC 驱动层，部分调用者（`Fpp_Fpga_Register_Add` 等）可能也是 ONU/FPGA验证路径；不能直接断定下行 mini-OLT daemon 实际调用顺序完全相同。这里把它作为**寄存器操作语义与候选序列的静态证据**。
- **尚未执行任何 TX 使能写**：没有改 `0x4400` 的 `txen/aesen/fecen/scren/bit_order/pondis_soft`，没有写 DBA/OMCI/PLOAM。在 UX3326 的上电/复位/DDM/激光安全与主机侧 HSGMII/OLT 初始化序列明确前，不打开 `txen=1`。下一步可继续静态追踪 `Drv_G_LinkActive`、`Drv_SetPonTxDis`、`Drv_Tdmdba_*` 的完整调用条件与顺序，并在 RAM 中先做非发射类可逆配置试验。

### 23.4 外部上游线索（仅参考，非 V1 实机证据）

- 查阅上游 ZWRT PR #240 `zte-fttrd: release UX3326 BOSA reset so the 1490nm pump can be biased`（<https://github.com/fxfall/ZWRT/pull/240>，diff 已核对）：在 **ZX279201 伴芯片**方案中 UX3326 RST_N 接 ZX279201 GPIO6、**低有效**；MFD 驱动 probe 时为 cold-boot safety 保持复位，用户态须在 SerDes/OLT 上电初始化成功后显式释放复位（PR 中 `zx201_bosa_reset_release(true); usleep(50000); ux3326_init()`），退出时再拉低复位。该 PR 说明 UX3326 激光/1490nm 泵在复位释放前无法偏置——与 V1 隔离的 `UX3326.ko` `func_reset: bsp_ux3326_reset(1)→约11ms→0` 逻辑方向一致，但**PR 的 GPIO6 是 ZX279201 引脚，不能直接套到 ZX279132+FPGA 的 G7615 V1**；V1 的 `bsp_ux3326_reset` 仍走未知 `current_board` 命令表，引脚未解。
- 同时核对上游 issue #344（<https://github.com/fxfall/ZWRT/issues/344>）：报告者使用的是另一块 ZX279132+GN28L95+UX3326 的 Combo 主网关（HX5-FM1Pro），并注明 `bob_ux3326.bin` 属 FTTR 下联口；该 issue 讨论的是上行 GN28L95 BOSA，不能作为 G7615 V1 下行 UX3326 引脚或状态的证据。仅据此确认上游已把 UX3326 复位释放/校准作为独立必要步骤，不改变本轮“未写激光/未接 G1610”的边界。

## 24. 静态：厂商 `Drv_Tdmdba_SetDefaultCfg`/`Drv_TdmXg_DbaSetDefaultCfg` 的 DBA 寄存器号与默认配置线索（离线，未操作设备）

> 离线反汇编 `logs/xpondrv/dba_default_cfg.disasm.txt`（脚本 `scripts/wsl_dba_defaults.sh`）；未重启、未写寄存器。

- `Drv_Tdmdba_SetDefaultCfg` @`0x17a9dc..0x17b590`（约3 KB，-O0 风格）以 `hal_fpp_direct_reg_read(channel, reg_id, &value)` / `hal_fpp_direct_reg_write(channel, reg_id, &value)` 读写真实 PONMAC DBA 寄存器。调用链/调用点：
  - 读取（修改前保存）reg_id：**2343 (#0x927)、2344 (#0x928)、2351 (#0x92f)、2346 (#0x92a)、2350 (#0x92e)、2354 (#0x932)、2355 (#0x933)**，随后对同组 ID 写回（`0x17afa4/17b048/17b0e4/17b180/17b21c/17b2b8/17b354`）。
  - 另调用 `set_tdmdba_ploam_ctrl`（`0x180808`）、`get_tdmdba_cpu_ctrl`（`0x1802b4`）/`set_tdmdba_cpu_ctrl`（`0x1801e8`）设置 PLOAM/CPU 控制位。
- 对应 FPP 名称与实机 raw 地址（mod5 PONMAC，flags1 数组通道0）：

  | FPP id | 名称 | base→raw | 实机只读值（§20，已验证真实） |
  |---:|---|---:|---:|
  | 2343 | `dba_access1` | `0x12b00`→`0x4ac0` | `0x00040200`（含 `reg2asc_burst_gap=128, reg2asc_max_access=256, burst_more_tcont_fec_en=0` 等） |
  | 2344 | `dba_access2` | `0x12b04`→`0x4ac1` | `0x44282020`（`dba_access2`: `reg2asc_min_access_feclen_g=68, reg2asc_min_access_feclen_xg=40, reg2asc_min_access_len_xg=32, reg2asc_min_access_len_g=32`；与 `dba_bacfg1` 别名重叠） |
  | 2346 | `dba_asc_cfg` | `0x12b0c`→`0x4ac3` | `0x0012fc04`（解码 `reg2asc_up_frame_size=19440, reg2asc_frame_per_map=4`；另与 `dba_batot1_g` 别名重叠） |
  | 2350 | `dba_su_cfg1` | `0x12b1c`→`0x4ac7` | `0x201fff00` |
  | 2351 | `dba_su_cfg2` | `0x12b20`→`0x4ac8` | `0x00012ef4` |
  | 2354 | `dba_br_cfg0` | `0x12b2c`→`0x4acb` | 本次验证图未列为非零（可能为0/默认`fact=1`位于别处/需重读确认） |
  | 2355 | `dba_br_cfg1` | `0x12b30`→`0x4acc` | `0x6411b4c3` |

  （上表 `dba_asc_cfg` 的完整位域以 `validated_regs_decoded.txt` 为准；此处只强调 ID→地址→实机值对应。）
- `Drv_TdmXg_DbaSetDefaultCfg` @`0x17b590..0x17b808` 为 XG-PON 变体：读取 reg_id 2344 后调用 `set_tdmdba_plo_bytex_xg`（`0x180c3c`），再写回 2344（`0x17b6c8`），设置 XG 的 PLO 字节/最小 access 参数。
- 意义：实机 `0x4ac0–0x4acc` 的 active 寄存器组与厂商 DBA 默认配置例程访问的是同一 FPP ID 组，值也与 FPP 默认相符（如 `dba_access2=0x44282020`、`dba_su_cfg1=0x201fff00`、`dba_br_cfg1=0x6411b4c3`）。这把 §20 的只读 DBA 表从“名字对得上”推进到“厂商有对应默认配置函数直接按这些 ID 读写”。
- 局限：`Drv_Tdmdba_SetDefaultCfg` 也可能用于 ONU/通用 GPON 路径的分支；本轮未执行该例程的写操作，未验证其对下行 mini-OLT 是否必需，也未完成 DBA 表/T-CONT/BWMAP 全链路初始化。**未改任何 DBA/TX/激光寄存器，官方系统保持在线，G1610 尚未接入。**

## 25. RAM-only 非发射类多比特配置试验：`dtx_tx_cfg` `0x05→0x35→0x05`，`aesen/bit_order` 可写且 `txen` 保持0（2026-12-27 16:49–16:52）

> 第七次 RAM-only 会话。仅对已验证真实寄存器 raw `0x4400`（FPP #1433 `dtx_tx_cfg[0]`）做一次可逆非发射配置写：`0x05 → 0x35`，全程保持 **txen(bit1)=0**；未写激光/TX使能/DBA/OMCI，未碰 Flash。原始日志 `logs/ram7-20261227/`。

### 25.1 第七次启动与 DONE

- 官方系统 `insmod g7615_warm_recovery.ko` 返回0，dmesg `[351.296431] SYZH cookie armed at 9fffff80`；16:49:27 reboot；16:50:01 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104`。证据 `recovery_status.json`。
- `/upload` 终版 initramfs SHA256 `89b0d7c0…c3967fced` `bundle_valid=true`；16:50:07 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；16:50:46 RAM SSH 就绪。证据 `upload_response.json`、`boot_ram_response.json`。
- 配置前先跑新工具：读到 `0x4400=0xffffffff`，因不等于基线 `0x05` 自动 `ABORT: baseline 0x4400 != 0x05, no write performed`（返回3）→ 未配置 FPGA 不写。配置后 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   41.719276] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   65.617444] g7615_bitbang: done  len=3789476 bank1 DATA=3690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  配置后首次 `/proc` 快照 `bank1 DATA=7690`；工具完成写入/恢复后的最终快照 `bank1 DATA=3690`；dmesg `done ... bank1 DATA=3690 ... DONEbit12=1`。三个值 bit12 均为1（0x7690/0x3690 仅 bit12 以上的中断/状态位不同，DONE位一致）。证据 `ram_boot_and_cfg_write_test.txt`、`final_state_before_reboot.txt`。

### 25.2 试验设计与实机结果

- 工具 `probe/g7615_dtx_cfg_prep_test.c` → `probe/g7615_dtx_cfg_prep_test`，SHA256 `f61aff8f62d13661d72f646c63e1d61d10f98a5f132c9b590817e5a6566c2fc2`。**硬编码只操作 raw `0x4400`**：要求原值严格等于 `0x00000005`，否则中止不写；写入 `0x00000035`；每100ms回读共10次，并检查 `0x4412/0x4413` 与顶层 `0x0000/0x0009/0x000a`；最后写回 `0x05` 并校验。只读检查其它寄存器，不含其它写路径。
- 位域含义（FPP #1433）：
  - 基线 `0x05=0b000101`：`pondis_soft(bit0)=1, txen(bit1)=0, scren(bit2)=1, fecen(bit3)=0, aesen(bit4)=0, tx_bit_order_cfg(bit5)=0`。
  - 试验 `0x35=0b110101`：在基线上增加 `aesen(bit4)=1`、`tx_bit_order_cfg(bit5)=1`；`scren=1,fecen=0`不变；**关键：`txen(bit1)=0` 保持未使能**。这对应厂商 `Drv_G_LinkCfgSet` 静态模式的一部分（设置 bit_order/AES/scrambler；fecen 按配置，本轮保持0）。
- 实机输出（`ram_boot_and_cfg_write_test.txt`）：
  ```text
  before: 0x4400=0x00000005 (txen bit1=0)
          0x4410=0xb6ab31e0, 0x4412=0x000003e8, 0x4413=0x01a00080
  WRITE raw=0x4400 value=0x00000035 -> pondis_soft=1,txen=0,scren=1,fecen=0,aesen=1,tx_bit_order_cfg=1
    t=100ms..1000ms 共10次: 0x4400=0x00000035 txen=0 STUCK_NEW
    dtx_idle_insertcnt[0]=0x3e8, dtx_idle_level[0]=0x01a00080, version_data=0x20230703, serdes_rst_state=0x63, optical_state=0x4
  RESTORE raw=0x4400 value=0x00000005
  restore_rc=0 readback=0x00000005 RESTORED_OK
  after restore: dtx_tx_cfg[0]=0x5, dtx_idle_level[0]=0x01a00080
  RESULT: non_tx_cfg_write_was_observable
  ```
  dmesg 无新增错误；随后独立只读快照确认 `bank1 DATA=3690`（DONEbit12=1），未再调用写工具。证据 `final_state_before_reboot.txt`。
- **结论**：PONMAC `dtx_tx_cfg` 的多位配置字段真实可写、持续保持并可恢复；写入 `aesen=1,bit_order=1` 时 `txen` 仍为0。该步骤只验证“发射前配置位可编程”，**没有验证或声称激光已开/发射已使能**；`txen=1`、`pondis_soft` 极性、fecen/密钥/DBA/T-CONT 与 UX3326 激光上电仍未执行。

### 25.3 收尾

16:51:21 `sync; reboot`；16:52:03 官方 SSH 恢复。验证 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、`overlayfs:/overlay`；`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_dtx_cfg_prep_test` 与 g7615 模块全部消失；Flash 未改，官方在线。证据 `official_after_reboot.txt`。

下一步：① 结合 §23 厂商 `Drv_G_LinkActive`/`Drv_Gpon_LinkTxOpen` 继续确认 `txen=1` 前置条件（密钥 RAM/`Sub_InitDtxDgemKeyRam`、DBA/BWMAP、SerDes/UX3326）；② 在 UX3326 光模块上电/复位释放、校准与 DDM/激光安全未验证前，保持 `txen=0`，只做非发射类可逆配置或只读探测；③ 继续解决 V1 UX3326 adapter1/复位 GPIO 未知。

## 26. 静态：DTX/DGEMM 加密密钥 RAM 初始化路径与 FPP 间接寄存器 #2470/#2471（离线，未操作设备）

> 离线反汇编 `logs/xpondrv/dtx_key_ram.disasm.txt`（脚本 `scripts/wsl_dtx_key.sh`）。本轮未重启/未写寄存器；继续为 `txen=1` 之前的加密/密钥 RAM 前置条件做静态取证。

- `Sub_InitDtxDgemKeyRam` @`0x182e74..0x182f40`：
  1. 调 `JudgeXponOrPonType` @`0x32ff98` 判断 GPON/XG-PON 模式；
  2. GPON 分支 `bl init_gdtx_dgem_shadow_key`（`0x18c8f8`）；另一分支 `bl init_xgdtx_dgem_key`（`0x1b3c0c`）；
  3. 后续还有 `memset@plt`、`set_gdtx_idleframe_level` @`0x18da40` 等初始化。
- 密钥 RAM 访问全部走 FPP **间接寄存器 API** `hal_fpp_ind_reg_read/write(channel, reg_id, …)`，不是 `dtx_cmd` 的直接小窗口：
  - `read_gdtx_dgem_active_key` @`0x18ca0c`：`0x18ca54: movw r1,#2470 (0x9a6)` → `bl hal_fpp_ind_reg_read`。
  - `init_gdtx_dgem_shadow_key` @`0x18c8f8`：`0x18c954: movw r1,#2471 (0x9a7)` → `bl hal_fpp_ind_reg_write`。
  - `write_gdtx_dgem_shadow_key` @`0x18c7c8`：`0x18c858: movw r1,#2471` → `bl hal_fpp_ind_reg_write`。
- 对应 FPP 表项：
  - **#2470 `dgem_active_key`** mod5 flags2 base `0x04100000`，16×128，行步长`0x10000000`/列步长1，自定义间接回调 rw=`0x27cb44` / rr=`0x27ce24`；字段 `key_value0..3`。
  - **#2471 `dgem_shadow_key`** mod5 flags2 base `0x05200000`，16×128，同样自定义回调；字段含 `key_value0..3`、`onuid` bits7..1、`update_en` bit0。
  - 这些间接表项不属于 §20 的 SPI 直接寻址窗口（其回调不是 `fpp_read/fpp_write`，地址是间接编码），不能用裸 miniolt 读写帧直接访问。
- 意义：厂商在下行/ONU 加密发射路径中明确有 “先按模式初始化 DGEMM shadow key RAM，再写 shadow key/active key，最后由 OLT 分配/切换密钥” 的流程；`Sub_InitDtxDgemKeyRam` 是 `txen=1` 之前可能需要的前置初始化之一。当前实机只读 `0x4400=5`（`txen=0,aesen=0`），尚未验证 key RAM 是否已初始化、是否需要先清/写 key、以及下行 OLT 模式实际走 GPON 还是 XG 分支。
- **未写任何密钥 RAM/DTX/DBA 寄存器，未使能发射/激光。** 下一步可静态追踪 `write_gdtx_dgem_shadow_key`/`read_gdtx_dgem_active_key` 的间接协议与 `Sub_InitDtxDgemKeyRam` 调用者，再决定是否做只读 key RAM 状态探测。

## 27. 静态：DGEMM 密钥 RAM 间接访问的完整调用链（离线，未操作设备）

> 本轮继续离线反汇编 `xpondrvARM32.bin`；未重启、未写寄存器。进一步确认 #2470/#2471 不是直接 SPI 窗口，而是经 PON 间接引擎访问。

- `read_gdtx_dgem_active_key(channel, index_u16, out_ptr)` @`0x18ca0c`：
  - 在栈上清零24字节缓冲 `fp-24..fp-12`；
  - `0x18ca54: movw r1,#2470` → `hal_fpp_ind_reg_read(channel, 2470, index, out_buffer)`；
  - 成功后把缓冲内4个 u32 依次拷到调用者 `out_ptr+0/+4/+8/+12`（即 `key_value0..3` 四个字）。
- `hal_fpp_ind_reg_read` @`0x217cbc..0x217eac` 的真实参数为 `(channel_u16, reg_id, index, out_ptr)`：
  1. 用 `macDataApiGetLinkNum` 校验 channel `< link_num-1`（本机 channel0 通常满足）；
  2. 检查 `reg_id <= 2544 (0x9f0)`；#2470/#2471 均在范围内；
  3. `macDataApiAnyponLinkidValidCheck(channel)`，无效则直接返回0；
  4. `convert_linkid_to_device_id_n_offset(channel, &device_id, &offset)` 得到底层 device_id 与偏移；
  5. 调 `fpp_reg_read(device_id, reg_id, offset, ..., out_ptr)` @`0x20b24` 完成分发。
- `fpp_reg_read`/`fpp_reg_write` 根据 FPP 表项的函数指针分发：对 #2470，表项 rr=`0x27ce24` 正是符号 **`fpp_gpon_gdtx_indir_read`**；对 #2471，rw=`0x27cb44` 正是 **`fpp_gpon_gdtx_indir_write`**（已用 `symbols_nm.txt` 核对；而 #2470 rw=`0x27cb44` 共用间接写回调）。
- `fpp_gpon_gdtx_indir_read` @`0x27ce24..0x27d104` 反汇编前段可见：做 `icm_comm_dev_index_check`、取得 `fpp_dev_opr_mutex_get`/`fpp_sal_mutex_lock`，核心调用 **`fpp_pon_ind_read` @`0x277e9c`**，随后解锁/错误跟踪。因此它最终通过 PON 间接读引擎（预期是 `dtx_cmd/dtx_sta/dtx_dat*` 一类直接小窗口）访问内部 GDTX RAM；具体命令字/状态轮询编码仍需继续反汇编 `fpp_pon_ind_read`。
- `init_gdtx_dgem_shadow_key(channel)` @`0x18c8f8`：把24字节结构清零后对每个索引循环调用 `hal_fpp_ind_reg_write(channel, reg_id=2471, index, zero_buffer)`，即把 shadow key RAM 各槽清零/初始化；`write_gdtx_dgem_shadow_key` 同样走 #2471 写回填充后的 key/onuid/update_en 结构。
- **现有结论**：① 密钥 RAM 访问链已定位到 `hal_fpp_ind_reg_read/write → fpp_reg_read/write → fpp_gpon_gdtx_indir_read/write → fpp_pon_ind_read/write`；② #2470/#2471 的 `base` 是间接编码，不是可直接 SPI 寻址的物理地址；③ 要实现只读 key RAM 探测，下一步需解析 `fpp_pon_ind_read` 的命令/轮询/数据寄存器编码并确认 channel0 的 device_id；④ 本轮仍未对硬件执行任何间接读写/密钥初始化/TX使能。

## 28. 静态：`fpp_pon_ind_read` 间接读协议与 `fpp_gpon_gdtx_indir_read` 实参解码（离线，未操作设备）

> 离线反汇编 `logs/xpondrv/fpp_pon_ind_read.disasm.txt`（`0x277e9c..0x278218`，223行）及回调调用点 `0x27cfe8..0x27d034`；未重启/未写硬件。

### 28.1 `fpp_pon_ind_read` 的七参数与读流程

ARM AAPCS：r0..r3 为前四参，`fp+4/fp+8/fp+12` 为第5/6/7个栈参数。由反汇编：

```
int fpp_pon_ind_read(dev_id, r1, r2, r3, arg5, arg6_count, arg7_outptr)
```

1. `arg7_outptr`（`fp+12`）必须非NULL，否则记录错误并返回 `0x13`。
2. 做若干 `icm_comm_dev_index_check`（r1/r2范围检查），随后调用 `fpp_module_pon_baddr_get(r1, r2, &baddr)` @`0x277b50`，得到该 PON 间接窗口在设备上的基址 `baddr`（存在栈 `fp-16`）。
3. **构造并写入命令字**：
   ```c
   uint32_t cmd = ((r3 & 0xff) << 20) | (arg5 & 0xfffff) | 0x10000000; // 0x1...., bit28=1
   fpp_dev_write_channel(dev_id, baddr, 1, &cmd); // 0x27802c
   ```
4. **轮询完成状态**：从 `baddr+4` 读1个字到状态局部变量（`fpp_dev_read_channel(dev, baddr+4, 1, &status)`，`0x2780a0`）。计数器初始0，每次读后加1；若 `status==0` 且计数 `<=49` 继续轮询；当计数到 `0x32(50)` 仍未完成则报错返回1。即最多约50次轮询、要求状态字非零。
5. **读取数据区**：循环 `i=0..(arg6_count-1)`，`fpp_dev_read_channel(dev, baddr+8+4*i, 1, out_dest_i)`（`0x278194`）。目的地址反汇编为
   `out_dest_i = arg7_outptr + ((arg6_count - i + 0x3fffffff)<<2)`，模32等价于 `arg7_outptr + (arg6_count - i - 1)*4`，即**按倒序填充调用者缓冲**：总线返回的第0个字放到输出数组最后一个 u32，最后读出的字放到第一个 u32（用于对齐 `key_value0..3` 的软件顺序）。

### 28.2 GDTX 回调如何传参（`fpp_gpon_gdtx_indir_read` @`0x27cfe8..0x27d034`）

回调从局部描述符 `desc=[fp-20]` 拆出各字段：

```text
r0  = dev_id [fp-16]
r1  = 8
r2  = desc >> 28
r3  = (desc >> 20) & 0xf
arg5= desc & 0xfffff
arg6_count = (desc >> 24) & 0xf
arg7_outptr = [fp-24]（调用者提供的输出缓冲/每字临时缓冲）
```

随后 `bl fpp_pon_ind_read`。因此实际命令字形如：

```text
cmd = 0x10000000 | (((desc>>20)&0xf) << 20) | (desc & 0xfffff)
```

并由 `fpp_module_pon_baddr_get(8, (desc>>28)&0xf, &baddr)` 选出窗口基址。`desc` 的完整来源（如何由 #2470 的 index = onu/槽位编码得到）需继续追踪回调入口前段；`key_value0..3` 共4字，可能对应 `arg6_count=4`、也可能回调按字循环，每个字倒序/组合逻辑待确认，不能仅凭此段断言最终字节序。

### 28.3 意义与尚未完成

- 现在已从符号级调用链推进到**可执行的协议步骤**：写命令字到 PON 间接窗口 → 轮询 `baddr+4` 状态非零（≤50次）→ 从 `baddr+8` 连续读数据。这为后续实现只读 key RAM 探测工具提供了直接蓝图。
- 还缺三项静态输入才能落成裸 `/dev/spidev1.0` 工具：① `desc` 由 `FPP #2470 + index` 的完整生成公式；② `fpp_module_pon_baddr_get(8, x)` 返回的具体物理 FPP raw 地址（预期是 `dtx_cmd/dtx_sta/dtx_dat*` 这组直接寄存器）；③ `fpp_dev_read_channel/write_channel` 对 device_id 的映射及实际的 FPP raw 帧编码（可能直接调用 `fpp_ponmac_ind_*`）。在确认前不会向 `dtx_cmd` 写任何命令字。
- 本轮仅离线阅读反汇编，未执行任何命令寄存器写入/轮询/密钥读取，未改 Flash/TX/激光；官方持久系统保持在线，G1610尚未接入。

## 29. 第八次 RAM-only：构造并实测 GDTX active-key RAM 间接读命令；`dtx_cmd` 接受命令但 `dtx_sta` 未在约200 ms内完成（16:56–16:59）

> 本轮把 §28 静态协议落成只读探测工具并在实机执行。工具唯一写寄存器是 raw `0x4405 dtx_cmd`，只写 bit28=1 的读命令 `0x10100000|index`，结束时恢复原值0；`dtx_tx_cfg` 全程 `0x05`（txen=0），未改 TX/激光/Flash。日志 `logs/ram8-20261227/`。

### 29.1 补齐的静态映射：desc、baddr 与物理 raw 地址

新增反汇编 `logs/xpondrv/fpp_gpon_gdtx_indir_read.disasm.txt`、`logs/xpondrv/fpp_reg_read.disasm.txt`、`logs/xpondrv/fpp_module_pon_baddr_get.disasm.txt`。

- `fpp_gpon_gdtx_indir_read(r0=dev_id, r1=descriptor, r2=outptr)`：r1 `desc` 不是回调生成，而是 `fpp_reg_read` 经 `fpp_reg_get_reg_addr(reg_id, arg1, arg2)` 算好后传入。回调校验 `desc>>28<15`、`(desc>>24)&0xf<7`，再按 §28.2 传参。
- `convert_linkid_to_device_id_n_offset` @`0x216470..0x2164b0`：无论输入为何，均向两个输出写0 → **device_id=0，offset=0**（0x40xx `convert_ponid_*` 同样写0）。
- `fpp_reg_get_reg_addr` @`0x20480..0x205ec`：#2470 flags&2 时 `addr = base + arg1*w9 + arg2*w10`。FPP #2470：base `0x04100000`, w9=`0x10000000`, w10=`1`；`arg1=offset=0`，`arg2=index` → **descriptor = `0x04100000 + index`**（index 0..127）。
- 于是 `desc=0x04100000+idx` 解码：`r2=desc>>28=0`；`r3=(desc>>20)&0xf=1`；`arg5=desc&0xfffff=idx`；`arg6_count=(desc>>24)&0xf=4`。命令字：
  ```c
  cmd = 0x10000000 | (1<<20) | idx = 0x10100000 | idx;  // bit28=read, mem/space=1, low20=index
  ```
- `fpp_module_pon_baddr_get(r0=8, r1=0, &out)` @`0x277b50`：switch(r0) 的 index8 分支在 `0x277d58..277d64` 调 `fpp_reg_get_reg_addr(reg_id=1436, 0, r1)`。FPP **#1436 `dtx_cmd`** base byte `0x11014`，channel0 → **baddr=0x11014 → raw index `0x4405`**。
  - 写命令：`baddr` → raw `0x4405 dtx_cmd`；
  - 轮询完成：`baddr+4=0x11018` → raw `0x4406 dtx_sta`；
  - 读数据：`baddr+8+4*i` → raw `0x4407..0x440a`（FPP #1438..#1441 `dtx_dat0..3`）。
- 数据字序：`fpp_pon_ind_read` 把总线第 i 字存到 `out[count-1-i]`；`read_gdtx_dgem_active_key` 把缓冲 `out[0..3]` 拷为 `key_value0..3`，所以 **key_value0=总线第3字(dtx_dat3), key_value1=总线第2字(dtx_dat2), key_value2=总线第1字(dtx_dat1), key_value3=总线第0字(dtx_dat0)**。

### 29.2 工具与第八次启动

- 工具 `probe/g7615_dtx_key_read.c` → `probe/g7615_dtx_key_read`，最终 SHA256 `6e4c11c4f1c61e4c259ca0e1ba5e59b110401baaf2941dee6771352475744dea`。参数 `[dev] [max_index] [speed]`。前置必须 `dtx_tx_cfg raw0x4400==0x05`（txen=0），否则中止不写；对 index0..max：`wr(raw0x4405,0x10100000|idx)`，立即回读命令，轮询 raw0x4406 至非零（最终版最多2000次、每次间隔100 µs ≈200 ms），成功后读 raw0x4407..0x440a 并倒序组成 KEY；结束恢复 raw0x4405 原值0并校验。**除 raw0x4405 的只读命令字/恢复外不写任何寄存器**。
- 官方加载 warm recovery：dmesg `[272.027863] SYZH cookie armed at 9fffff80`；16:56:07 reboot；16:56:42 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104`。`upload` 终版 initramfs `89b0d7c0…c3967fced` `bundle_valid=true`；16:56:47 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；16:57:26 RAM SSH 就绪。证据 `recovery_status.json/upload_response.json/boot_ram_response.json`。
- **配置前**运行探测工具：`0x4400=0xffffffff` → `ABORT: baseline dtx_tx_cfg != 0x05 (txen not confirmed 0); no command written`（RC=3）。配置后 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   41.720508] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   65.787375] g7615_bitbang: done  len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  `/proc` 快照 `bank1 DATA=7690`，DONEbit12=1。证据 `key_ram_probe_idx0.txt`。

### 29.3 实机结果：命令被寄存器接受，但完成位未置位

- 初次运行（工具旧编译 `82d5d570…`，轮询50次短超时，日志 `key_ram_probe_idx0.txt`）：
  ```text
  baseline: 0x4400=0x00000005 txen=0 ; dtx_cmd(0x4405)=0x00000000 ; dtx_sta(0x4406)=0x00000001
  idx=  0 cmd=0x10100000 TIMEOUT status=0 after 50 polls
  restore raw0x4405=0x00000000 -> RESTORED_OK
  after: 0x4400=0x00000005 txen=0 ; init_sta(0x0005)=0x00000015
  ```
  即初始 `dtx_sta` 为1；写读命令后它变成0（说明命令确实被硬件感知/清除完成位），但短轮询未恢复非零。旧工具未打印写后立即的cmd回读。
- 改进版（最终ELF SHA256 `6e4c11c4…744dea`，写后立即回读cmd，轮询2000×100 µs；日志 `key_ram_probe_idx0_longpoll.txt`，SSH全程约0.8 s）：
  ```text
  baseline: dtx_tx_cfg(0x4400)=0x00000005 txen=0 ; dtx_cmd(0x4405)=0x00000000 ; dtx_sta(0x4406)=0x00000000
  idx=0 cmd=0x10100000 cmd_readback_after_write=0x10100000 cmd_now=0x10100000
        TIMEOUT status_first=0x00000000 status_last=0x00000000 after 2000 polls (~200ms)
  restore raw0x4405=0x00000000 -> RESTORED_OK
  after: 0x4400=0x00000005 txen=0 ; init_sta(0x0005)=0x00000015
  ```
  第二次运行开始时 `dtx_sta` 已是0（上一次写命令后未恢复为1，且只恢复cmd=0未使其完成）；本次写 `0x10100000` 后**命令字完整读回并保持**，但约200 ms内 `dtx_sta` 始终0，未读到任何数据字。两次工具均 `errors=1 success=0 slots_nonzero=0`，RC=4；没有把全0数据当成密钥内容。
- dmesg 无新增错误；最终GPIO快照 `bank1 DATA=3690`（DONEbit12=1）。收尾 `sync; reboot` 于16:58:24，16:59:07 官方SSH恢复；`ZWRT r0-b3bbdd6`、kernel7.3.10、uptime≈31 s、`overlayfs`，`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_dtx_key_read`、模块全部消失，Flash未改。证据 `final_state_before_reboot.txt`、`official_after_reboot.txt`。

### 29.4 结论与下一步

- **已做到**：完整静态推导 descriptor→cmd→窗口基址→raw寄存器→轮询/倒序读流程；实机证明 `dtx_cmd` raw0x4405 可写入并保持 `0x10100000`，写入后 GDTX 的完成状态 `dtx_sta` 由默认1被清零；恢复cmd=0成功。**未做到**：完成位未在约200 ms内置位，未读出 key RAM，不能声称密钥已初始化或为空。
- 未完成最可能原因（待验证）：① `dtx_tx_cfg.aesen=0` 时 GDTX/DGEMM 引擎时钟可能门控，需要先按厂商配置开启 AES/相应时钟再触发；② 还需要其它初始化/复位前置（如 `Sub_InitDtxDgemKeyRam` 的 shadow key 写零、idle frame、RAM init）；③ `dtx_sta` 完成语义/轮询条件或 indirect `mem_id/index` 编码仍有差异；④ 寄存器写后需更长硬件时间或命令需额外触发位。下一步可在保持 `txen=0` 下，尝试先用已在§25验证可逆的 `aesen=1,bit_order=1` 非发射配置（`0x4400=0x35`）再发只读命令并最终恢复，或静态追踪厂商调用 `read_gdtx_dgem_active_key` 前的完整初始化序列。**在确认前不写 shadow/active key，不置 txen=1，不碰激光。**

## 30. 第九次 RAM-only：保持 `txen=0` 临时置 `aesen=1,bit_order=1` 后重试 GDTX key 读命令，仍在约500 ms超时（17:00–17:02）

> 按§29建议做单变量扩展：在写读命令前短暂将 `dtx_tx_cfg` 从 `0x05` 置为已在§25验证可逆的 `0x35`（`aesen=1,bit_order=1,scren=1,pondis_soft=1,fecen=0`，**`txen` bit1始终0**），重试 active-key RAM index0读取，无论成败恢复 `dtx_cmd` 原值与 `dtx_tx_cfg=0x05`。未写 key RAM/激光/Flash。日志 `logs/ram9-20261227/`。

### 30.1 第九次启动与 DONE

- 官方加载 warm recovery：dmesg `[77.310128] g7615_warm_recovery: SYZH cookie armed at 9fffff80`；16:59:56 reboot；17:00:30 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104`。`/upload` 终版 initramfs `89b0d7c0…c3967fced` `bundle_valid=true`；17:00:36 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；17:01:12 RAM SSH就绪。证据 `recovery_status.json/upload_response.json/boot_ram_response.json`。
- **配置前**运行新工具：`0x4400=0xffffffff` → `ABORT: baseline dtx_tx_cfg !=0x05, no write`（RC=3）。配置后 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   37.684792] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [   38.699190] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   62.627425] g7615_bitbang: done  len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  `/proc` 快照 `bank1 DATA=7690`（DONEbit12=1）。证据 `key_ram_aes_probe_idx0.txt`。

### 30.2 实机结果：`aesen=1` 非发射准备成功，但 key 读仍未完成

- 新工具 `probe/g7615_dtx_key_aes_probe.c` → `probe/g7615_dtx_key_aes_probe`，SHA256 `0d5ed429c6a6926d43aed1c8dd6e476b987ed44d84ed8ef389566b2611a39b51`。只写两个寄存器：raw `0x4400`（临时 `0x35`，结束恢复 `0x05`）与 raw `0x4405`（读命令 `0x10100000|index`，结束恢复原值0）。前置基线 `0x4400==0x05`；写 `0x35` 后等待100 ms回读确认；写命令后最多5000次、每次间隔100 µs轮询 raw `0x4406` 非零；成功才读 raw `0x4407..0x440a`。无论成败先恢复cmd再恢复txcfg。
- 实机完整输出：
  ```text
  baseline: 0x4400=0x00000005 txen=0 ; dtx_cmd(0x4405)=0x00000000 ; dtx_sta(0x4406)=0x00000001
  STEP1 non-TX prep: write 0x4400=0x00000035 (aesen=1,bit_order=1,txen=0)
    readback 0x4400=0x00000035 txen=0 PREP_OK
  idx=0 cmd=0x10100000 cmd_readback=0x10100000 cmd_now=0x10100000 TIMEOUT status=0 after 5000 polls(~500ms)
  summary: success=0 errors=1 slots_nonzero=0
  RESTORE dtx_cmd raw0x4405=0x00000000
   cmd restore_rc=0 readback=0x00000000 RESTORED_OK
  RESTORE dtx_tx_cfg raw0x4400=0x00000005
   txcfg restore_rc=0 readback=0x00000005 txen=0 RESTORED_OK
  final: init_sta(0x0005)=0x00000015 dtx_sta(0x4406)=0x00000000
  KEY_AES_RC=4
  ```
- 结论: ① `aesen=1,bit_order=1` 的非发射预备配置可写并读回（txen始终0）；② 在此状态下 `dtx_cmd` 仍接受并保持 `0x10100000`，但 `dtx_sta` 在约500 ms内一直0，**仍没有完成、没有读到任何 key word**；③ 结束后两个寄存器均恢复读回校验OK；dmesg无新错误。**因此仅打开 `aesen/bit_order` 不足以让本次间接读完成**（或命令/状态前提还有差异）。未证实 key RAM 已初始化、为空或不可读。
- 可能下一步（仅建议，未执行）：静态追踪厂商调用 `read_gdtx_dgem_active_key` 之前是否先执行 `Sub_InitDtxDgemKeyRam`/写 shadow key/切 ram init 模式，或核对 `dtx_cmd` 是否还需 bit31 auto_incr/状态位并非整个寄存器非零；也可能该 bitstream 的 GDTX 间接引擎需要其它未开启时钟/复位。在证据明确前不做随机写。

### 30.3 收尾

最终GPIO快照 `bank1 DATA=7690`（DONEbit12=1）。17:01:47 `sync; reboot`；17:02:30 官方SSH恢复，验证 `ZWRT 25.12-SNAPSHOT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、`overlayfs:/overlay`、`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_dtx_key_aes_probe`、g7615模块全部消失，Flash未改，官方在线。证据 `final_state_before_reboot.txt`、`official_after_reboot.txt`。

## 31. 静态：`bsp_ux3326_reset` 板级 GPIO 命令表查找与 `do_cmd_set` 精确结构（离线，未操作设备）

> 本轮回到 UX3326 复位引脚这一关键缺口，离线反汇编 `extracted/kmodule/bspdriver.ko`（AArch64、未 strip，带重定位）。未重启、未写硬件。以下为新的细粒度结构证据，但 **V1 的实际 raw GPIO 号仍未解出**。

### 31.1 `bsp_ux3326_reset(int reset)` @`0x5988..0x5a1c`

```text
adrp x2, .bss+0x6d8
ldrsb w0,[x2]              ; count = signed byte at bss+0x6d8 (GpioInfoTbl count?)
w1 = (reset_arg != 0)      ; desired logical state
if count<=0 -> return -1
x4 = *(u64*)(x2+8)         ; table pointer at bss+0x6e0
if *(u8*)(x4+1)==0xA5 -> found
loop: stride 0x108 bytes per entry; compare *(u8*)(entry+1)==0xA5
not found -> return 0xffffffff
found:
  w2 = *(u8*)(entry+2)     ; entry byte2 (active-level/expected-state byte)
  w0 = 0xffffffa5          ; do_cmd_set does uxtb -> command index 0xA5 = 165
  bl do_cmd_set(w0,w1,w2)
  return 0
```

- 这是另一个全局表（位于 `bspdriver.ko .bss+0x6d8`，运行时由驱动初始化；文件里只有 bss 偏移/重定位，没有现成条目数据）：+0 为有符号 count，+8 为表指针，每项 **0x108 字节**；按项内 **byte1==0xA5** 找到 UX3326 复位命令描述，取 **byte2** 作为第三个参数。`bsp_xgphy_reset` @`0x58f0` 用相同模式查找 **0x31**，再 `do_cmd_set(0x31,…)`。
- `UX3326.ko` 的 `func_reset` 调用导入符号 `bsp_ux3326_reset`；在 `UX3326.disasm.txt` 中可见 `bl bsp_ux3326_reset`（`0xe28/0xe44` 处调用点）。

### 31.2 `do_cmd_set(u8 cmd_idx, int desired, u8 entry_byte2)` @`0x5878..0x58ec`

```text
x3 = *(current_board)            ; built-in vendor board descriptor
table = *(u64*)(x3 + 72)         ; GPIO command table pointer (+0x48)
entry = table + (u8)cmd_idx * 24 ; entry stride 0x18
if (*(u32*)(entry+12) != 1) return -1;  // valid flag
gpio_raw = *(u32*)(entry+0) & 0xff;     // raw SoC GPIO number (low byte of first u32)
desired = (u8)desired; entry_byte2=(u8)entry_byte2;
if (entry_byte2 == desired) zte_gpio_set_value(gpio_raw, desired);
else                        zte_gpio_set_value(gpio_raw, 0);
```

- 因而 UX3326 复位最终落到 **`current_board` GPIO 命令表第 0xA5(165) 项的 raw GPIO 号**。条目格式：偏移0 u32 的 bit7..0 为 raw GPIO；偏移12 u32 必须为1才有效；stride24字节。`do_cmd_get` @`0x5a20` 同样以 `cmd_idx*24` 取条目并 `zte_gpio_get_value(raw)`，可交叉印证。
- `do_cmd_set` 的比较逻辑：只有 `entry_byte2` 与期望状态相等时输出 desired，否则输出0；对常见复位操作（desired=1→0）要在1时能输出高，`entry_byte2` 应为1（该值来自运行时全局表，文件内未直接可得）。这解释了 vendor `func_reset` 先传1、约11ms后传0的调用方式；具体物理极性仍以硬件/原厂定义为准，不能把该布尔值直接当 RST_N 低有效断言。
- **关键缺口**：`do_cmd_set` 使用外部未定义符号 `current_board`（`U current_board` in `bspdriver.ko`）。已确认它不是 `UX3326.ko`、`bspdriver.ko` 或其它已提取 kmodule 中定义的符号，应来自原厂内置内核/板级描述；已提取的用户态/framework 也无该表。因此表项165的 raw GPIO 数值仍无法仅从现有 `.ko` 静态读出。`bspdriver.ko` 的 `.bss+0x6d8` 全局表条目同样由运行时初始化，文件内没有可直接提取的0x108条目。

### 31.3 结论

- 本轮把 UX3326 复位路径从“经未知 current_board 命令表”细化到：**查找运行时表项 byte1=0xA5 → entry_byte2 → `do_cmd_set(0xA5, logical, byte2)` → `current_board+72` 的24字节条目165 → 低字节 raw GPIO → `zte_gpio_set_value`**。还确认同驱动 `bsp_xgphy_reset` 使用命令0x31，说明这是通用板级GPIO命名空间。
- 仍未获得 raw GPIO 号，故**不尝试盲写任何 p0-9/p0-10/GPIO**；adapter1仍未解。下一步可寻找原厂内置内核/板级描述（如未加密的板级表、公开源码/固件镜像）或从其它运行时接口间接核对表项165；在没有引脚映射证据前不触碰可能为 Buck PWM 的引脚，不启用激光。

## 32. 外部上游资料核对：其他 FTTR 机型的 UX3326 复位/I2C 方案与本机 GPIO1.10 排除（离线检索，未操作设备）

> 仅为外部参考与候选排除，不是 G7615 V1 的实机证据。未重启/未写硬件；官方持久 ZWRT 在线。

- 核对上游 ZWRT 文档 `docs/flashing/ttl-flash-dcmg150.md`（commit `c8f9570536e7705602ce6d0833e222b63999298b`，<https://github.com/fxfall/ZWRT/blob/c8f9570536e7705602ce6d0833e222b63999298b/docs/flashing/ttl-flash-dcmg150.md>）：
  - 该机是 **CMDC DCMG150（ZX279133 + ZX279201A 伴芯片 + UX3326C）**，与 G7615 V1（ZX279132 + 外部 XC7A100T FPGA）不是同一硬件拓扑。其 DTS 把 UX3326C 放 GPIO0.9/0.10 的软件 I²C，复位为 `ux3326-reset-gpios=<&zx279201 6 GPIO_ACTIVE_LOW>`（ZX279201 GPIO6）；文档同时称“一台 V1 样机的原厂资料另指向主 SoC GPIO1.10，复位接线仍需确认”。这是 DCMG150 V1 样机的未确认线索，**不能直接套到 G7615 V1**。
  - **对本机可用的是排除证据**：本项目采用的 G7615 V1 上游 DTS `g7615-re/ref/ZWRT-src/target/linux/zte/files/arm64/boot/dts/zte/zx279132-zte-g7615.dts` 在 `keys.reset` 明确使用 `gpios=<&gpio1 10 GPIO_ACTIVE_LOW>`，且该文件头注明基于原厂 CU/CT（vid=57/91/141）与 CMCC/HX5-FM1Pro（vid=155）板级 GPIO 表核验。故在 G7615 V1 上 **GPIO1.10 已是面板 reset 按键**，不能把它当 UX3326 复位脚直接拉低；DCMG150 的 GPIO1.10 线索不适用于本机。
- 核对上游 PR #347 `zte: add support for ZTE ZXHN G7615A`（<https://github.com/fxfall/ZWRT/pull/347>，diff 已查看）：
  - G7615A 为 ZX279132 + RTL8221B + 双上行 BOSA（GN28L95 GN25L95），DTS 注释明确写 **Downstream FTTR mini-OLT (external FPGA + UX3326) 需要闭源3.8MiB位流，与 zte_g7615 一致未适配**；其前方面板为74HC595移位寄存器，reset键同样 GPIO1.10。该机型不含本机要用的 `bspdriver.ko current_board` GPIO表项165映射，不能提供 raw GPIO。
  - 其注释提到 G7615A（vid=139）的 `vmlinux gpio_table` 已被上游用来核验板级GPIO；这提示一条通用取证路线——若有 G7615 V1 对应 vid=57/91/141/155 的原厂内置 vmlinux，可定位 `current_board`→命令表165。当前工作区确实保存了本机原厂完整备份 `g7615-backup-20261227/`（256 MiB whole + 分区），但两个原厂内核槽 `mtd7_kernel1.bin`/`mtd8_kernel2.bin` 的 `0x000000..0x520000` 是8.0熵的加密/压缩容器，无法直接得到内置 vmlinux/`.data`（详见§33）；已提取的 rootfs/kmodule/framework 中也没有该表，故仍不能得出 raw 号。
- 结论：外部线索确认“UX3326 复位低有效并需显式释放”的通用方向，但**V1 UX3326 的 raw GPIO 与 adapter1 仍未知**；已排除将本机 GPIO1.10 直接当作复位输出的做法。继续不盲写任何 GPIO/PWM，不启用激光。

## 33. 原厂备份内核容器复核：完整备份在本地，但两个内核槽均为加密/压缩容器（离线，未操作设备）

> 本轮为寻找 `current_board` 板级表而重新盘点本地原厂备份。未重启、未写设备；官方 ZWRT 在线。同时修正§32中“未找到完整备份”的表述：完整备份存在，缺的是可解析的明文原厂 vmlinux。

- 本地 `g7615-backup-20261227/`：`manifest.json` 记录 `mtd0_whole_flash.bin` 256 MiB（SHA256 `d97387e07dd76c30c602acc51fbd5bf706b22791c502664701be6e5b44ce8237`），及 raw 分区：
  - `mtd1_u-boot.bin` 3 MiB、`mtd2_others.bin` 2 MiB、`mtd3_parameter_tags.bin` 2 MiB、`mtd4_wlan.bin` 2 MiB、`mtd5_usercfg.bin` 8 MiB、`mtd6_preplugin.bin` 6 MiB；
  - `mtd7_kernel1.bin` 48 MiB（MD5 `f3d401d7e71a919cb6bb01ee65d0ef96`）、`mtd8_kernel2.bin` 48 MiB（MD5 `d860877f972d653423225d71034dfb49`）；
  - `mtd9_framework.bin`/`mtd10_framework1.bin`各16 MiB、`mtd11_plugin_data_*.bin`四块共104 MiB。
- 复核 `mtd7_kernel1.bin`、`mtd8_kernel2.bin` 前 `0x200` 字节（`inspect_vendor_kernel_header.py`）：
  - 开头魔数模式 `99999999 44444444 55555555 aaaaaaaa 00010000`，随后为高熵密文；前1 MiB每64 KiB块熵均约 **8.0**，没有可识别的 FDT/gzip/xz/zstd/lz4/LZMA/uImage 头或明文 Linux 字符串。
  - 头部仍含明文元数据：kernel1 版本串 `V2.0.5P1N35`、镜像描述 `ZXHN G7610 UNI V2.0.5P1N35`、时间戳 `20230826233425`；kernel2 为 `V2.0.5P1N24` / `20230606211809`。因此是带元数据头的 ZTE 加密/封装内核容器，未见可直接提取的压缩流。
  - 这与 §1 的早期记录一致；备份中的 rootfs1 JFFS2 仍是已提取的厂商模块/位流来源，不含内置 vmlinux。
- 另行对 `mtd1_u-boot.bin` 做只读 strings 检索（`file` 仅识别为 data，未解包/执行）：
  - 可读到 `U-Boot 2016.01-rc3 (Aug 26 2023 - 23:00:42 +0800)`、`Board: ZTE zx279132evb`、通用字符串 `<%s>(%d):invalid current_board!!!!use default!!!`。
  - 未发现 `UX3326`、`gpio_table`、`do_cmd_set`、`bsp_ux3326_reset` 等符号/字符串；U-Boot 中该 `current_board` 字符串是其自身板名检测日志，**不能证明包含 Linux `bspdriver.ko` 所需的板级 GPIO表项165**。未对3 MiB U-Boot做全量反编译，不断言其绝对不含可复用数据，但目前没有可用 raw GPIO 证据。
- 结论：已确认本地有原厂完整备份，取证瓶颈是两个内核槽的ZTE加密封装与内置 `current_board` 表；现有材料仍无表项165 raw GPIO号。下一步若要取得，需要解析原厂内核容器/U-Boot解密流程，或获取明文原厂 vmlinux/板级表；在获得可验证映射前**不盲写 GPIO/PWM、不启用激光、不改 Flash**。

## 34. 第十次 RAM-only：key读超时后数据寄存器诊断；`dtx_dat0..3` 前/后全0，auto_incr读命令亦未完成（17:05–17:08）

> 针对§29/§30“dtx_sta 一直0”进一步区分：是状态语义不同但数据寄存器已有有效值，还是引擎未完成/无数据。本轮在无AES预备的基线状态下，发只读命令后即使状态超时也读取 raw0x4407..0x440a；并额外试一次 `auto_incr_en`(bit31)=1 的只读命令。只写 raw0x4405 后恢复原值0；`dtx_tx_cfg`全程0x05(txen=0)，未写密钥/激光/Flash。日志 `logs/ram10-20261227/`。

### 34.1 第十次启动与 DONE

- 官方加载 warm recovery：dmesg `[225.332775] SYZH cookie armed at 9fffff80`；17:05:47 reboot；17:06:22 恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104`。终版 initramfs `89b0d7c0…c3967fced` `/upload` `bundle_valid=true`；17:06:27 `POST /boot-ram` `ok=true, kernel_gz=7583484, dtb=22960`；17:07:06 RAM SSH就绪。证据 `recovery_status.json/upload_response.json/boot_ram_response.json`。
- **配置前**工具读到 `0x4400=0xffffffff` → `ABORT baseline !=0x05, no write`（RC=3）。配置后 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   40.326020] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [   41.337379] g7615_bitbang: start len=3789476 bank1 DATA=67d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   65.357401] g7615_bitbang: done  len=3789476 bank1 DATA=7690 (before 67d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  本次启动初读 `bank1 DATA=67d0`（bit12=1），done/快照 `bank1 DATA=7690`，DONEbit12=1。证据 `key_timeout_data_diag.txt`。

### 34.2 普通只读命令后的数据寄存器

- 工具 `probe/g7615_dtx_key_timeout_diag.c` → `probe/g7615_dtx_key_timeout_diag`，SHA256 `8343dd10ec9e7a48eb2f7d9232a1357a2aaed59d1346e6f0f543c2bf2b664f95`。要求基线 `0x4400==0x05`；只写 raw0x4405 读命令 `0x10100000`，5000×100 µs轮询；无论状态如何都读取 raw0x4407..0x440a；恢复 raw0x4405原值0。成功返回0只表示恢复成功，**不代表key读取成功**。
- 实机输出：
  ```text
  baseline: 0x4400=0x00000005 txen=0 cmd0x4405=0x00000000 status0x4406=0x00000001
            DATA_BEFORE=[00000000 00000000 00000000 00000000]
  WRITE raw0x4405=0x10100000 READ command idx0
  cmd_readback=0x10100000
  poll: tries=5000 status_first=0x00000000 status_last=0x00000000
  after cmd_now=0x10100000 status=0x00000000 DATA_AFTER=[00000000 00000000 00000000 00000000]
  KEY_REVERSED=[00000000 00000000 00000000 00000000]
  restore cmd=0x00000000 rc=0 readback=0x00000000 RESTORED_OK
  final txcfg=0x00000005 txen=0 dtx_sta=0x00000000
  ```
  即：新鲜启动基线 status=1、DATA全0；写普通读命令后约500 ms状态仍0，数据寄存器前/后均全0。**没有证据表明数据有效；不能把超时下的全0当成“密钥为空”。**

### 34.3 附加：`auto_incr_en` 读命令仍超时

- 新可选命令工具 `probe/g7615_dtx_key_cmd_probe.c` → `probe/g7615_dtx_key_cmd_probe`，SHA256 `5495865f127960ff80bc37357a73b3e9890d09076fa34c2ca87c09fa77a151c0`；与上工具相同但允许第3参数指定命令字。第一次因未 chmod 返回126（未执行、无设备影响），chmod后执行 `0x90100000`（bit28 read=1 + bit31 auto_incr_en=1，mem/space nibble仍1，idx0）。
- 实机（`key_cmd_auto_read_probe.txt`）：
  ```text
  baseline: 0x4400=0x00000005 txen=0 cmd=0x00000000 status=0x00000000 DATA_BEFORE=[0 0 0 0]
  WRITE raw0x4405=0x90100000 READ command idx0 (bit28=1 auto_incr_en_bit31=1)
  cmd_readback=0x90100000
  poll: tries=5000 status_first=0x00000000 status_last=0x00000000
  after cmd_now=0x90100000 status=0x00000000 DATA_AFTER=[00000000 00000000 00000000 00000000]
  restore cmd=0x00000000 rc=0 readback=0x00000000 RESTORED_OK
  final txcfg=0x00000005 txen=0 dtx_sta=0x00000000
  ```
  打开 `auto_incr_en` 仍未在约500 ms内置完成位或给出非零数据。该工具RC=0同样只表示恢复成功。

### 34.4 结论与收尾

- 本轮排除了“只是状态位读法不对、数据其实已可读”的可能：在普通读命令超时后读取数据窗口，前/后均全0且状态0；bit31 auto_incr read 同样未完成。结合§29/30，当前证据一致指向 **GDTX/DGEMM 间接引擎尚未真正执行/完成该读**，而不是已完成读取到零密钥。
- 仍未找到原因：可能缺少厂商完整的 DGEMM/GDTX RAM/时钟/复位初始化（`Sub_InitDtxDgemKeyRam`、shadow init、其它全局使能）或该 bitstream 对间接引擎另有模式要求。**不再随机尝试命令位；下一步转静态追踪初始化前置/调用者，或回到 UX3326 板级取证。未写 key/未置 txen/未开激光。**
- 最终GPIO快照 `bank1 DATA=7690`（DONEbit12=1）。17:07:56 `sync; reboot`；17:08:39官方SSH恢复，验证 `ZWRT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、`overlayfs:/overlay`，`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_dtx_key_timeout_diag`、`/tmp/g7615_dtx_key_cmd_probe`、模块全部消失；Flash未改，官方在线。证据 `final_state_before_reboot.txt`、`official_after_reboot.txt`。

## 35. 静态：厂商 DGEMM AES使能与 key 更新状态/时间访问器（离线，未操作设备）

> 本轮继续从 `xpondrvARM32.bin` 寻找§29/30/34中间接读引擎未完成的可能前置。未重启、未写寄存器；官方ZWRT在线。

- **`write_gdtx_dgem_aesen_cfg` @`0x18f43c` / `read_gdtx_dgem_aesen_cfg` @`0x18f538`**：
  - 两者分别调用 `hal_fpp_ind_reg_write(channel, reg_id=2469, index, buffer)`（`0x18f498 movw r1,#2469 (0x9a5)` → `bl hal_fpp_ind_reg_write @0x217eac`）与 `hal_fpp_ind_reg_read(...,2469,...)`（`0x18f57c`）。
  - FPP **#2469 `dgem_aesen`** flags2 base `0x01000000`，16×4096，w9=`0x10000000`,w10=`1`，rw=`0x27cb44`/rr=`0x27ce24`，与 #2470/#2471 共用 `fpp_gpon_gdtx_indir_write/read` 回调；字段 `aes_en` bit0、`onuid` bits7..1、`aesfrmflag` bit8。即每 ONU/槽的 DGEMM AES 使能同样经 PON 间接引擎访问；当前尚无该表项的实机读值。
- **`set_gdtx_key_update_state` @`0x18e000`**：
  - 调用 `hal_fpp_direct_reg_read(channel, reg_id=1452, ...)`（`0x18e0c0 movw r1,#1452 (0x5ac)`）修改字段后 `hal_fpp_direct_reg_write(...,1452,...)`（`0x18e168/18e170`）。
  - FPP **#1452 `dtx_keyup_sta`** base byte `0x11070` → raw `0x441c`；`dtx_keyup_en` bit0（RW，默认0）、`dtx_uptime_cfg_err` bit1（RO）。调用者 `Drv_G_KeySwitchStatusSet` @`0x185214`（调用点 `0x1853b8`）。
- **`set_gdtx_key_update_time` @`0x18e3d0`**：调用 `hal_fpp_direct_reg_write` 写 FPP **#1453 `dtx_keyup_time`** base `0x11074` → raw `0x441d`，字段 `dtx_keyup_time` bits29..0默认0；调用者 `Drv_G_KeySwitchFrmNumSet` @`0x184fdc`（调用点 `0x185178`）。另有 `set_gdtx_key_update_state`/`get_gdtx_key_update_state` 成对读改写接口。
- 这组访问器说明厂商密钥路径除 #2470 active/#2471 shadow 外，还有 **#2469 `dgem_aesen`（按 onuid 的AES使能）** 及 **raw `0x441c dtx_keyup_sta`/`0x441d dtx_keyup_time`（硬件 key-update 状态/时间）** 控制面。§20 的有效非零清单未包含 `0x441c/0x441d`（应为0或未驱动），但尚未在统一会话中专门只读复核其值；不能据此断言必须置位，也不能把写 `dtx_keyup_en` 当作无风险操作。
- 下一步可只读探测 `0x441c/0x441d` 与尝试通过现有间接命令读 #2469（同样可能受引擎未初始化影响），或继续静态找 `Drv_G_KeySwitchStatusSet/FrmNumSet` 的调用时机。**本轮仅离线，不写 dgem_aesen/shadow/active key，不写 keyup，不置 txen，不碰激光。**

## 36. 第十一次 RAM-only（只读）：新鲜配置后 `dtx_keyup_sta/time` 原始读值为0，`dtx_cmd=0,dtx_sta=1,DATA=0`（17:10–17:12）

> 承接§35，仅用既有只读 `g7615_spi_diag` 在新鲜 FPGA 配置后读取 raw `0x4418..0x4428`、`0x4400/0x4405..0x440a` 与顶层状态；**spidev 无写帧**，仅加载既有诊断/位操作模块配置 FPGA，未写寄存器/TX/激光/Flash。日志 `logs/ram11-20261227/`。

- 第十一次启动：官方加载 warm recovery，dmesg `[120.901634] SYZH cookie armed at 9fffff80`；17:10:12 reboot；17:10:46恢复页 `recovery_reason=warm_force_httpd, zero_boot_writes=true, layout=prod-single-104`；终版 initramfs `89b0d7c0…c3967fced` `/upload` `bundle_valid=true`；17:10:52 `POST /boot-ram` `ok=true,kernel_gz=7583484,dtb=22960`；17:11:30 RAM SSH就绪。证据 `recovery_status.json/upload_response.json/boot_ram_response.json`。
- **配置前** `g7615_spi_diag`（SHA256 `3f5522d3…b27a65`）读 raw `0x441c/0x441d/0x4410` 全 `0xffffffff`（rx全ff）。配置模块 `DIAG_RC=0`、`BITBANG_RC=0`：
  ```text
  [   41.084307] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [   42.095660] g7615_bitbang: start len=3789476 bank1 DATA=27d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [   66.087423] g7615_bitbang: done  len=3789476 bank1 DATA=3690 (before 27d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  配置后 `/proc` 快照 `bank1 DATA=7690`（DONEbit12=1）；最终快照 `bank1 DATA=3690`（DONEbit12=1）。证据 `readonly_keyup_dtx_regs.txt`、`final_state_before_reboot.txt`。
- 新鲜配置后 spidev 只读（mode0,1 MHz,dummy0x00）：
  ```text
  0x4418..0x4420 = 0x00000000  (含 0x441c dtx_keyup_sta=0, 0x441d dtx_keyup_time=0)
  0x4421 = 0x00000002
  0x4422 = 0x00000001
  0x4423..0x4428 = 0x00000001  ← 不纳入有效新寄存器，见下
  0x4400=0x00000005 (dtx_tx_cfg: txen=0)
  0x4405=0x00000000 (dtx_cmd)
  0x4406=0x00000001 (dtx_sta: indirect_access_done=1)
  0x4407..0x440a=0x00000000 (dtx_dat0..3)
  0x0000=0x20230703, 0x0005=0x00000015, 0x0009=0x00000063, 0x000a=0x00000004
  ```
- **解读边界**：① `0x441c/0x441d` 均为0，与 FPP #1452/#1453 默认 `dtx_keyup_en=0,dtx_keyup_time=0` 一致；新鲜配置后没有观察到 key-update 使能/时间已设置（`0x4418..0x4420` 的其它零值仅作原始读值）。② `0x4423..0x4428` 是紧接 `0x4422=1` 之后连续读到的全1；上一轮 §20 三seed校验没有把这些地址列为真实稳定非零，结合高地址幽灵镜像行为，这里视为可能回显上一有效读值1的 ghost，**不当作新发现的有效寄存器**。③ 本轮 `dtx_sta=1,dtx_cmd=0,DATA全0` 是未发任何命令的新鲜基线；与§29/30/34写读命令后 status清0、DATA仍0形成对照。④ raw0x441c/441d 的零值与默认一致，但“读0”本身不等于证明写入路径有效；本轮没有写它们，也没有读 #2469 间接表。
- 17:12:06 `sync; reboot`；17:12:49 官方持久 ZWRT恢复：`ZWRT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、`overlayfs:/overlay`；`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_spi_diag`、g7615模块消失；Flash未改，官方在线。证据 `official_after_reboot.txt`。

## 37. 原厂 U-Boot 备份的明文代码/只读数据初探：未定位到板级表项165（离线，无结论性引脚证据）

> 为尝试绕过两个加密内核槽，本轮对 `g7615-backup-20261227/raw/mtd1_u-boot.bin` 做离线熵分区与 Capstone AArch64 xref 初探。未操作设备；官方 ZWRT 在线。**没有取得 raw GPIO 号，也未证明 U-Boot 内含 Linux 板级表。**

- 对3 MiB `mtd1_u-boot.bin` 按64 KiB分块计算熵/零占比：
  - `0x00000`块 h≈6.17、`0x10000` h≈1.28（大部分0）、`0x20000–0x60000` h≈6.37–6.76、`0x70000–0x90000` h≈3.48/2.40/1.71，呈现**明文 AArch64 代码+只读数据混合**而非全密文；`0x0a000–0x13fff`基本全FF；`0x140000–0x1affff`有一份相似代码/数据副本（`11111111dddddddd`开头）；其余多为FF/0。
  - 可读字符串位置：`0x68868 "Board: ZTE zx279132evb"`、`0x68be0 "<%s>(%d):invalid current_board!!!!use default!!!"`、`0x77140 "U-Boot 2016.01-rc3 (Aug 26 2023 - 23:00:42 +0800)"`、`0x2801f8 "ver=U-Boot 2016.01-rc3..."`。版本串是 U-Boot 自身，不是 Linux 内核。
- 用项目已有 `g7615-flash-kit/pydeps/capstone` 写 `scripts/uboot_find_xref.py`，在 raw offset `0x10000..0xa0000`按4字节对齐逐条解 AArch64，共找到 **203 条 ADRP 指向 `0x68000/0x6b000/0x77000` 只读数据页**（说明该扫描能识别大量真实字符串页引用）。对每条 ADRP 后8条指令检查是否出现目标字符串低12位（如 `#0xbe0/#0x868`）的直接 `ADD`，**未命中**；这不排除通过文字池加载绝对地址、表驱动或其它寻址方式引用该字符串，只说明没有直接的 ADRP+ADD 形式可供快速定位。
- 结论：U-Boot 明文段可继续反汇编，但它是引导器而非 Linux；其中的 `current_board` 日志/板名不能当作内核 `bspdriver.ko current_board+72` 表。继续沿该线需要先定位 U-Boot 自身板级结构/指针表并证明其与内核表项165一致，工作量与不确定性较大。**本轮不把任何未经交叉验证的数值写入引脚假设；仍不盲写 GPIO/PWM、不启用激光。**

## 38. 外部 ZX279133 内核解密线索与本地原厂内核 token 假设试测（离线，未解密成功）

> 本轮检索公开 ZTE 固件逆向资料并只在本地备份上做只读密码学假设测试。未操作设备、未运行任何外部脚本、未改 Flash；官方 ZWRT 在线。**没有解密出原厂 vmlinux，也没有取得 raw GPIO。**

- 公开线索：GitHub issue `cnjn/immortalwrt#7`（<https://github.com/cnjn/immortalwrt/issues/7>，已读取正文/评论）中，其他 ZX279133 机型（SR1010/H5745 V3）的 U-Boot 逆向显示：
  - 原厂 `pdt_start_kernel` 从闪存读加密内核到临时缓冲，调用 `generate_zte_token()` 生成16字节 ASCII `zte_token`，再 `aes_decrypt` **AES-128-ECB**，最后 `bootm`；解密成功得到 FIT 魔数 `d00dfeed`。
  - 评论说该 token 可作为 key；H5745 V3 的嵌入串为 `H5745a6e83b765b6`，实际 key 是**模型前缀保留、其后后缀逆序**（该机前缀5字符，逆序索引5–15），用它解出 totalsize `0x53c96f` 的 FIT。另一些机型前缀长度/密钥不同，不能跨机型套用。
  - 这些是**他机 ZX279133 的研究结论**，不是本机 ZX279132 U-Boot 2016 的验证结果；它只提供“原厂内核可能是内置 token 的 AES-ECB”这一可检验假设。
- 对本地 `mtd1_u-boot.bin`：
  - `strings` 仅见 `G7615`（位于型号名称表，0x68c78）、`G7610V9.020200309`（版本串，0x69930）、`decry kernel...`（0x69a30）等；对全文件正则搜索 `G7615[0-9A-Za-z]{11}` / `G7610[0-9A-Za-z]{11}` / `[A-Z0-9]{5,6}[0-9a-f]{10,12}` 没有找到 SR1010/H5745 形式的16字节 token 明文；`[A-Za-z0-9]{16}` rodata窗口仅命中通用 `0123456789abcdef`。
  - `mtd7_kernel1.bin`前`0x300`为头部/哈希/版本元数据（每256B块可打印比例高、熵较低），`0x300`以后每256B块熵约7.1–7.3、可打印数接近随机期望，支持 **0x300起为高熵封装体**（仅推断，不等于证明ECB/偏移）。
  - 编写并运行 `scripts/try_uboot_tokens.py`：从 U-Boot明文区 `0x00000..0xa0000` 提取所有长度≥16的连续 `[A-Za-z0-9_]` 串的16字节滑窗，去重得 **580 个候选原始串**；对每个串尝试原样及所有“保留前缀、后缀逆序”分割（分割点1..15），用 `g7615-flash-kit/pydeps/cryptography` 的 AES-128-ECB 解密 `mtd7_kernel1.bin` 的候选块偏移 `[0x240,0x23c,0x250,0x230,0x300,0x400,0x500,0x600,0x800,0x1000]` 首16字节，共 **86550 次**。
  - 结果：**没有任何候选产生 FIT `d00dfeed`、gzip/xz/zstd/lz4/uImage 魔数或合理明文头**。脚本中的“可打印≥14”命中7条经检查均为随机16字节的偶然可打印假阳性（且偏多落在头部非密文区），不构成解密成功。
- 结论：本机较老的 U-Boot 2016.01 未按他机规则直接暴露可用的16字节明文 token；可能密钥不在这些滑窗中、使用硬件安全引擎/设备派生值/其它封装，或 `0x300` 起并非纯AES-ECB密文。**本轮未解出内核、未得到 `current_board` 表项165；不得把任何失败猜测当 key。** 下一步若继续该路线，需要定位本机 U-Boot 中 `decry kernel...` 的实际调用/解密实现（例如通过文字池指针或运行痕迹），而不是继续盲目暴力候选。仍不盲写 GPIO/PWM、不启用激光。

## 39. 原厂 U-Boot 备份内发现并提取明文 AArch64 内核模块 `nand.ko`（离线，未执行模块）

> 在核查 §38 中 U-Boot 明文字符串来源时，发现 `mtd1_u-boot.bin` 后半部嵌入两个相同 ELF。仅离线解析/切出备份副本，未加载/执行该内核模块、未操作设备；官方 ZWRT 在线。

- `mtd1_u-boot.bin` 中在 raw offset **`0x140040`** 与 **`0x180040`** 各有一个 `\x7fELF`，两份各 **0x2c000 = 180224字节** 内容逐字节相同。
- 用 `scripts/inspect_embedded_elf.py`（pyelftools）解析：ELF64 little-endian，`EM_AARCH64`，`ET_REL` 可重定位内核模块；33个section，含 `.text`(0xf7d8)、`.rela.text`、`.rodata`、`.rodata.str1.1`、`.data`、`.symtab`/`.strtab` 等。`.modinfo` 为多个合并的 NAND 驱动作者/描述，末尾 `name=nand`、`vermagic=4.19.136 SMP mod_unload aarch64`、`alias=of:N*T*Czxic,zx-denali-nandC*`。这是厂商内核4.19.136的 NAND/SPINAND驱动模块，与 §1 rootfs 里 kver4.19.136 的厂商ko一致。
- 已切出第一份为派生分析副本 `extracted/nand_embed_mtd1_140040.ko`，180224字节，SHA256 `f6205e4246f792d750fba8a6429ac919030352abb53f9412d57e392c81b77983`。仅为备份内嵌数据的离线副本；未加载/未执行。
- **与解密/内核相关的符号线索**：`.strtab`/字符串内出现 `set_decrypt_key_once`、`userkey`、`aes_key`、`AES_set_decrypt_key`、`AES_decrypt`、`is_need_decry_fs`、`__ksymtab_is_need_decry_fs`、`zte_decry_buf` 等，说明该 NAND 模块内含厂商对加密数据/根文件系统的 AES 辅助路径（很可能属 NAND读取/解密，不等同于 U-Boot 的 pdt_start_kernel/内核解密）。符号表还包含大量标准 `nand_*` 导出函数，未发现 `current_board`、`do_cmd_set`、`bsp_ux3326_reset`、`gpio_table`。
- 结论：这是新的**明文、未 strip、可反汇编的厂商内核模块**，为后续分析厂商 AES 辅助实现提供了材料；但它不是 vmlinux，没有 `current_board+72` GPIO表，也不能据此直接得到UX3326 raw GPIO或直接解出 mtd7 内核。是否其 AES/key 例程能帮助理解内核容器解密，需后续单独静态分析；不把其中任何未解析值当密钥/引脚。仍不盲写GPIO/PWM、不启用激光。

## 40. 突破：从内嵌 `nand.ko` 的 `zte_decry_buf` 还原密钥派生，离线成功解密原厂 kernel1 FIT 并解压出 ARM64 Image（未操作设备）

> 本轮仅离线分析/解密本地备份，所有派生文件写入 `g7615-re/extracted/`；未写设备、未刷 Flash。官方 ZWRT 仍在线。**已得到明文原厂内核 Image，但尚未完成符号化（`current_board` 虚拟地址/表项165 raw GPIO仍待下一步提取）。**

### 40.1 `zte_decry_buf` 的密钥派生（内嵌 nand.ko 反汇编）

`aarch64-linux-gnu-objdump -dr --disassemble=zte_decry_buf extracted/nand_embed_mtd1_140040.ko`：

1. `.bss`（`set_decrypt_key_once/userkey/aes_key`）首次使用标志位于 `.bss+4`；为0时先派生密钥。
2. 取 `.rodata.str1.1+0x13a0`（文件offset `0x1376d`）的 **17字节** ASCII：`G7610V9.020200309`（后面紧跟NUL，但长度参数 `w1=0x11` 不含NUL）；调用 `sha256(input, 17, stackbuf)`，其中 `sha256` 是模块导入符号。
3. 摘要 = `c34e3c4cc44ee723e33ad622e5c3fc4914581cf60f7b669bb37f7d46d8743441`。
4. 关键：`ldp x2,x3,[x29,#112]` 从栈摘要偏移 **8** 处取16字节写到 `.bss+8 userkey` → **AES-128 key = SHA256(input)[8:24] = `e33ad622e5c3fc4914581cf60f7b669b`**（不是digest[0:16]，最初按first16测试未命中，按反汇编偏移8修正后命中）。
5. `AES_set_decrypt_key(userkey,128,&aes_key)`（导入），置 `.bss+4=1`。
6. 后续循环每次最多0x200字节，以 `AES_decrypt` 对16字节块做 **AES-128-ECB解密**，输出到调用者缓冲。

### 40.2 对原厂 kernel1 的离线复验

- `scripts/test_nand_key_on_kernel.py` 用上述 key 模型对 `mtd7_kernel1.bin` 前0x4000按16字节对齐试解：在 **密文偏移 `0x240`** 首块解出 `d00dfeed 00502b9b 00000038 00502950...` → FIT魔数 + totalsize **`0x502b9b` = 5,254,043字节**。其余错误候选key(sha256 first16/last16/ascii/md5)无命中。
- `scripts/decrypt_vendor_fit.py` 从 `mtd7_kernel1.bin` offset `0x240` 读 ciphertext长度 `align16(totalsize)=0x502ba0`，AES-128-ECB解密后取前totalsize字节，写：
  - `extracted/vendor_kernel1_decrypted_fit.bin`：5,254,043字节，SHA256 **`15abb9dae42a715ad308414f85c4570013d330c9882eff21bc54c5b3c16717df`**；头部 `d00dfeed00502b9b0000003800502950...`。
  - `extracted/vendor_kernel1_decryption_info.txt`：记录source offset/input/digest/key/mode/fit hash可复现审计。
- `dtc -I dtb -O dts` 可正常解析该FIT，输出 `extracted/vendor_kernel1_decrypted_fit.dts`；根描述 `U-Boot uImage source file for 132SG project`，configs `conf@132SG`/`conf@132SC`，images `kernel@A53`、`fdt@132SG`、`fdt@132SC`。

### 40.3 从FIT提取内核与DTB（`scripts/extract_fit_images.py`，自写最小FDT解析器）

| 节点 | 属性 | 长度 | SHA256 |
|---|---|---:|---|
| `/images/kernel@A53:data` | type=kernel, arch=arm64, **compression=gzip**, load=entry=0x80080000, reg? | 5,183,481 | `cbb8f90bc2874cd77b669b27c331e3530936a19b581446bf10fdd95cd1f1944f` |
| `/images/fdt@132SG:data` | flat_dt arm64 none | 35,677 | `4b6c33776676171d174a18cf1500c92488a37ade42109ce32575baeeba1afded` |
| `/images/fdt@132SC:data` | flat_dt arm64 none | 33,164 | `cc0e0ee1ecaae620a285a0ca2d6d93e096a98bfa832476fd37862f7f0e741464` |

- 派生文件：`extracted/vendor_kernel1_A53_Image.gz`、`vendor_kernel1_fdt_132SG.dtb`、`vendor_kernel1_fdt_132SC.dtb`。
- gzip解压得到 **`extracted/vendor_kernel1_A53_Image`**：raw ARM64 Linux Image，**11,460,616字节**，SHA256 **`13e84bf9acc68f492ccd2e413caff8faec535f8ff63f60083c3c3bab27c280b5`**。
- ARM64 Image头：首4字节 `ARMd`(0x644d5241)，`text_offset=0x80000`，`image_size=0xbff000`，flags=`0xa`；解压头字节确认完整。这就是此前只有加密槽的原厂V4.19.136内核明文Image（修改前 backup mtd7 kernel1，版本元数据V2.0.5P1N35）。

### 40.4 当前边界与下一步

- 尚未把 raw Image 转为带符号 ELF/完整 kallsyms 映射；只在明文中直接搜索到 `current_board` 字符串：
  - `0x921fb7/0x921fdf` 是日志格式串（`current_board = 0x%px`、`invalid current_board...`），**不是变量**；
  - `0x9ba871` 位于连续导出的符号名区（邻近 `product_vid`/`pon_mode`/`zte_get_sfp_status`），表明 `current_board` 是原厂内核导出符号、可供bspdriver引用，但其虚拟地址/数据尚未解析。
- 下一步：用kallsyms恢复/符号化 raw Image，定位 `current_board` 变量（指针）及其指向的板级描述 `+72` GPIO表基址，从表项165读raw GPIO，并与`bsp_ux3326_reset`逻辑/其它板级线索交叉验证。**当前仍不能把任何未经确认的 raw GPIO用于硬件；不盲写GPIO/PWM、不启用激光。**
- 本轮未执行设备写操作，官方ZWRT在线。派生密钥仅用于本机原厂备份的离线可复现分析；不用于网络/其它设备。

## 41. 符号化原厂内核并定位 `current_board` GPIO 命令表：命令0xA5(165) = `BOB_CHIP_RESET` → 低字节 raw **52**（静态候选，尚未上电验证）

> 本轮完全离线：用 `vmlinux-to-elf 1.4.0`（下载wheel安装到 `g7615-flash-kit/pydeps`，仅本地使用）对§40明文Image恢复kallsyms并生成带符号ELF；用pyelftools/capstone/反汇编定位 `current_board` 初始化与命令表。未写任何GPIO/寄存器、未启用激光、未操作设备。

### 41.1 符号化结果与地址校验

- `vmlinux-to-elf vendor_kernel1_A53_Image vendor_kernel1_A53_symbolized.elf`：
  - 找到 `kallsyms_token_table` raw off `0x8db700`、`token_index 0x8dbb00`、`markers 0x8daf00`、`names 0x827000`、`num_syms 0x826f00 (61376 symbols)`、`offsets 0x7eaf00`；猜定base `ffffff8008080000`。
  - 生成 `extracted/vendor_kernel1_A53_symbolized.elf`（14,238,430字节），`logs/vendor_kernel1_A53_symbols_nm.txt` 有61375条排序符号（含局部/数据）。
  - 可靠性交叉验证：`linux_banner` VA `ffffff80087b0068` 读出 `"Linux version 4.19.136 (root@2e1e1f...)"`；`init_task` VA `ffffff8008afad00` 含规范内核指针；导出符号表 `__ksymtab_current_board` VA `ffffff8008a1be30` 解码三段prel32：`value=ffffff8008c098f0, name=ffffff8008a3a871 -> "current_board"`，与kallsyms一致。`current_board`位于 `.bss`（raw Image无静态初值，运行时赋值），不是前面误读的ELF附加符号表区域。

### 41.2 `zte_gpio_init` 如何选择 `current_board`

`zte_gpio_init` VA `ffffff80083a9dcc..83aa250`（`logs/vendor_zte_gpio_init.disasm.txt`）：

1. `adrp x19,ffffff8008c09000`；`x21/x22/x0 = x19+0x8e8 = ffffff8008c098e8`。该结构字段：`+0x10 = ffffff8008c098f8 product_vid`（byte）；`+0x14 bootsel`；`+0x8 = ffffff8008c098f0 current_board`指针。
2. 调 `zte_get_vid`（硬件strap读取）返回w0，存 `[x21,#0x10]`即product_vid。
3. `x21=ffffff8008b20000+0x728 = ffffff8008b20728 = symbol zte_boardparam`；每项大小 **0x148=328字节**；`x1 = &zte_boardparam[vid]`，**`str x1,[x22,#8]` → current_board=&zte_boardparam[vid]**。
4. 合法性检查 `ldr w1,[x1,#16]`(项内vid) == product_vid；不等则打印错误、把product_vid改为 **0x3b(59)**，并令 `current_board = zte_boardparam + 0x4b98 = &zte_boardparam[59]`（`mov x1,#0x4b98; add x21,x21,x1; str x21,[x0,#8]`）。

### 41.3 本机 strap VID 与表项选择

- 反汇编 `zte_get_vid` VA `83a9ce4..83a9dcc`：把 `zte_gpio_direction_input(raw)` 用于raw 18,17,43,44,42,41,40,39，再读 `zte_gpio_get_value` 拼成8位：
  `bit0=raw18, bit1=raw17, bit2=raw43, bit3=raw44, bit4=raw42, bit5=raw41, bit6=raw40, bit7=raw39`。
- `zte_gpio_get_value` @`837087c`：`bank=raw>>4, pin=raw&0xf`，读bank+0x14 DATA对应位；`zte_gpio_set_value` @`837095c`：raw必须<=0x5f(95)，bank=raw>>4,pin=raw&0xf，写bank DATA/SET/CLEAR相应位。故vendor raw编号是 **bank*16+pin**（gpio0..5，全范围0..95）。
- 用本项目多次RAM GPIO快照核对strap电平（如bank1 DATA=0x3690/0x7690、bank2 DATA=0x0f5a/0x8f5a/0x0f7a/0x8f7a；变化位不在这8个strap位中）：`raw18=0,raw17=0,raw43=1,raw44=0,raw42=1,raw41=1,raw40=1,raw39=0` → 算出 **VID=116 (0x74)**。这是从ZWRT快照推算，非原厂运行时串口读数；旧笔记的候选117/0x75亦保留。
- 读静态 `zte_boardparam` 表：仅有若干项 `u32@+16 == 索引`（0–4,23,24,57,59,109,117,121,127,135,141,143,149）。索引116项无效（vid字段0）。因此按 `zte_gpio_init` 逻辑应走 **fallback → product_vid=59 → current_board=&entry59**。即使旧候选117为真，`entry117`也存在；**实测entry59与entry117的 `+0x48`、`+0x60` 指针完全相同**，所以两者对下面结果一致。
- entry59 VA `ffffff8008b252c0`（entry117 `...b29d10`）字段：`+0x48 = ffffff8008b3a5d0`，对应nm符号 `g7612_gpio_map_tbl_si`（24字节/项命令表）；`+0x60 = ffffff8008b32c68 g7612_GpioInfoTbl_si`。多数含G7615/G7612旧机型的有效VID都指向同一表；只有149指向 `g7615nfc_map`。本机strap推算116/旧候选117均不指向nfc表。

### 41.4 命令表项165解码：`BOB_CHIP_RESET` raw52

对 `gpio_map = ffffff8008b3a5d0` 按每项24字节读取：

| 索引 | VA | u32字段 | raw=low8 | valid@+12 | 名称(项末qword指向.rodata) |
|---:|---|---|---:|---:|---|
| 0 | `...b3a5d0` | `0x25,1,1,1,...` | 37 | 1 | `LED_2.5GPHY` |
| 1 | `...b3a5e8` | `0x45,1,1,1,...` | 69 | 1 | `LED_LAN2` |
| 164 | `...b3b530` | `0x03,1,1,1,...` | 3 | 1 | `PON_POWER_ON` |
| **165 (0xA5)** | `...b3b548` | **`0x34,1,1,1,...`** | **52** | **1** | **`BOB_CHIP_RESET`** |
| 166 | `...b3b560` | 全0 | 0 | 0 | 无效项 |

- 项165原始24字节：`34 00 00 00 01 00 00 00 01 00 00 00 01 00 00 00 a4 24 9a 08 80 ff ff ff`；末qword=`ffffff80089a24a4`，该VA字符串为 **`BOB_CHIP_RESET`**。
- `bsp_ux3326_reset` 传入 `do_cmd_set` 的索引 `0xA5=165`；`do_cmd_set`取 `entry+0`低字节 → **raw vendor GPIO 52 = 0x34 = bank3,pin4 = gpio3.4（vendor raw编号）**，valid@+12=1。
- `g7612_GpioInfoTbl_si`与`g7615nfc_GpioInfoTbl_si`静态条目i=16前16字节均`01 a5 00 01...`：byte1=0xA5、byte2=0。`bsp_ux3326_reset`先按byte1找该表得到byte2再调`do_cmd_set(0xA5, desired, byte2)`；byte2/极性的运行时处理及do_cmd_set逻辑需再核对，不改变命令表raw编号52的结论。

### 41.5 结论、风险边界与下一步（重要）

- **静态结论：原厂 `bsp_ux3326_reset` → `BOB_CHIP_RESET` 命令0xA5 → 所选 `g7612_gpio_map_tbl_si[165]` → raw52 → vendor GPIO3.4。** 这是从原厂明文内核、导出ksymtab、初始化代码与命令表名称逐级交叉验证得到，不再是未知数。
- **但本轮不立即驱动GPIO52**：上游G7615 V1 DTS注释明确警告 pins52..57(gpio3.4..9)在SPI-NAND配置中用于SPIFC，不能把SPI-NAND板引脚当普通输出；该冲突可能是共享表/运行时表差异、vendor GPIO编号与上游编号偏移或需要特定pinmux切换。需下一步先核对 `g7612_GpioInfoTbl_si`/运行时copy、原厂`pinmux`与上游ZX279132 pinctrl对照，确认raw52在V1 SPI-NAND硬件上是否确实为BOB_CHIP_RESET且操作不会破坏SPI-NAND/其它关键功能，再设计RAM-only可逆脉冲与DDM验证。**未验证前不写GPIO52，不盲碰p0-9/p0-10 PWM，不启用激光。**
- 产物：`extracted/vendor_kernel1_A53_symbolized.elf`、`logs/vendor_kernel1_A53_symbols_nm.txt`；脚本 `scripts/inspect_vendor_board_table.py`、`find_current_board_xrefs.py`、`extract_fit_images.py`。本轮只离线读备份，设备/Flash未改，官方ZWRT在线，G1610尚未接入。

## 42. 板级表交叉核对：所有G7615/G7612相关profile的项165均为 `BOB_CHIP_RESET raw52`，且vendor初始化会将其输出高（离线，仍未驱动）

> 继续离线核对§41的raw52是否只在某个异常profile出现。未加载模块/未操作设备/未写GPIO；官方ZWRT在线。

- 重新扫描 `zte_boardparam` 全部有效profile，读取每项 `+0x50` 的GPIO表项数、`+0x48` map指针、`+0x60` GpioInfoTbl指针及map[165]：

  | product_vid(s) | GPI map | 项数 | index165 raw | 项名 |
  |---|---|---:|---:|---|
  | 57,59,109,117,135,141,143 | `g7612_gpio_map_tbl_si` @b3a5d0 | 180 | **52** | `BOB_CHIP_RESET` |
  | 149 | `g7615nfc_gpio_map_tbl_si` @b394f0 | 180 | **52** | `BOB_CHIP_RESET` |
  | 121,127 | `g100_gpio_map_tbl` @b38410 | 180 | 38 | `BOB_CHIP_RESET` |
  | 1–4,23,24 | f4602/f4602t表 | 67/122 | 无有效项165（读出的是数据区/0） | — |

  即 **G7615/G7612系列相关profile（含nfc）一致使用raw52作为BOB_CHIP_RESET**；不是117/59个例。此前strap推算116走fallback59、旧候选117，两者最终都属这组。
- `zte_gpio_init`后续初始化循环（`logs/vendor_zte_gpio_init.disasm.txt` 行117–200）进一步解释了命令表项格式：
  - `count=*(u32*)(current_board+0x50)`；`map=*(u64*)(current_board+0x48)`；每项24B；
  - 当 `*(u32*)(entry+12)==1`（valid）且 `*(u8*)(entry+4)==1` 时：先 `zte_gpio_set_value(raw=*(u32*)entry, value=*(u32*)(entry+8))`，再 `zte_gpio_direction_output(raw)`；随后读取实际值对比期望并打印；
  - `*(u8*)(entry+4)==0` 的项则做 `zte_gpio_direction_input(raw)`；`valid!=1` 跳过。
  - 项165 raw52字段为 `raw=52, byte4=1, value@+8=1, valid@+12=1` → 在vendor启动初始化时会被当作 **输出并置1**。项164 raw3 `PON_POWER_ON`同样输出1。
- 这提高了“raw52是真实板级BOB复位控制脚”的静态可信度，但同时带来更明确的冲突：**上游G7615 V1 DTS把pins52..57(gpio3.4..9)视为SPI-NAND SPIFC引脚并警告不可作为普通输出**。可能vendor raw编号/上游mainline全局GPIO编号或pinmux选择存在差异，或者该表项只对某些NAND类型实际启用；必须进一步核对原厂 `pinmux` 配置与运行时 `GpioInfoTbl`，不能仅凭静态表在ZWRT上直接拉低raw52。
- 下一步可只读采集RAM ZWRT中gpio3 bank的DIR/DATA与pinmux寄存器状态，和vendor `g7612_GpioInfoTbl_si`/pinmux初值对照；只有确认raw52在V1 SPI-NAND硬件上不与在用的SPIFC信号冲突后，才考虑RAM-only可逆“置1→清0→置1”脉冲并通过I2C/DMM观察UX3326。当前**未写GPIO52/任何GPIO，不盲碰PWM，不启用激光**。

## 43. 第十二次 RAM-only：只读采集 ZWRT GPIO3/前6个pinmux字，与vendor板级初值对照（17:31–17:34）

> 本轮在RAM实验系统只观察GPIO/pinmux，不操作GPIO52；仅加载既有诊断/位操作模块配置FPGA（其experiment_done只按既有逻辑改pinmux word2 bit5）。`g7615_phys_read`尝试用户态读pinctrl失败，未写任何物理内存。日志 `logs/ram12-20261227/`。

### 43.1 启动与DONE

- 官方 warm recovery：dmesg `[1170.756956] SYZH cookie armed at 9fffff80`；17:31:51 reboot；17:32:26恢复页 `zero_boot_writes=true, layout=prod-single-104`；终版 initramfs `89b0d7c0…c3967fced` `/upload` `bundle_valid=true`；17:32:31 `POST /boot-ram` `ok=true,kernel_gz=7583484,dtb=22960`；17:33:10 RAM SSH就绪。证据 `recovery_status.json/upload_response.json/boot_ram_response.json`。
- `DIAG_RC=0`,`BITBANG_RC=0`:
  ```text
  [41.242290] g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  [42.253799] g7615_bitbang: start len=3789476 bank1 DATA=67d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  [66.277365] g7615_bitbang: done  len=3789476 bank1 DATA=3690 (before 67d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  最终GPIO快照 `bank1 DATA=3690`（DONEbit12=1）、`bank3 DATA=8073 DIR=8077`；证据 `pinctrl_readonly.txt`、`gpio_probe_with_pinmux_words.txt`、`final_state_before_reboot.txt`。

### 43.2 用户态 /dev/mem 尝试失败（无写）

- 新工具 `probe/g7615_phys_read.c`（`PROT_READ`/`O_RDONLY` mmap `/dev/mem`）SHA256 `18c3a1d01c32377c19c8fbc71277f4ea47b4e94fbaa11eb612895e1140f742ba`，拟读 `0x10e20000`128字。
- RAM系统最初无 `/dev/mem`节点；`mknod /dev/mem c 1 1`创建后 `open O_RDONLY` 返回 `ENXIO (No such device or address)`，未获得任何寄存器值。该工具本轮未成功读取；未尝试任何写映射。证据 `pinctrl_readonly.txt`、`pinctrl_readonly_error.txt`。需改用只读内核模块`ioremap`或静态逆向pinctrl字段。

### 43.3 已获得的实际pinmux字与vendor初值对照

既有 `g7615_gpio_probe` 的 `/proc/g7615_gpio_probe` 末尾输出（ioremap 10e20000只读打印；experiment_done已把word2从原快照0007fbcf置bit5为0007fbef）：

```text
bank0 DATA=604a DIR=2048
bank1 DATA=3690 DIR=63c0
bank2 DATA=8f7a DIR=807c
bank3 DATA=8073 DIR=8077
bank4 DATA=0026 DIR=00e6
pinmux words: 1e00c8e7 096d8000 0007fbef 5569b6db 00000fa5 000000fb
```

- vendor `zte_boardparam` entry59/117/149 初始pinmux六字（`entry+0x2c`起）：
  - vid59（fallback目标）：`1e00c8e7 096d8258 0077fbff 5569b6db 000007a5 000000fb`
  - vid117/149：`1e00c8e7 096d8258 0007fbff 5569b6db 000007a5 000000fb`
- 对照：ZWRT当前（experiment前word2=0007fbcf）word0=`1e00c8e7`相同、word3=`5569b6db`相同、word5=`000000fb`相同；word1=`096d8000`与vendor`096d8258`差若干低位；word2原`0007fbcf`与vendor`0007fbff`差低位；word4=`00000fa5`与vendor`000007a5`差bit11。Syzygy/ZWRT bootloader配置与vendor完整初始化有差异，但bank3对应候选word3一致。
- **raw52=bank3 bit4现状**：`bank3 DIR=0x8077` bit4=1（输出）、`bank3 DATA=0x8073` bit4=1（高）。即ZWRT/RAM环境下raw52位已读为输出高，与vendor项165“输出、初值1”一致。**但这只说明GPIO控制器bit状态；尚不能证明该引脚pinmux当前选的是GPIO功能，也不能证明不与SPIFC复用冲突。**
- 下一步：需要从vendor pinctrl/直接pinmux位域映射解出word3中bank3 pin4的mux字段（上游已有word2 bank2 pin3为bit5的先例）；或编译只读内核模块ioremap `0x10e20000`全页读取并对照vendor。仅当确认mux为GPIO/可安全切GPIO且不影响SPI-NAND后，才设计RAM-only可逆raw52脉冲。**本轮未驱动raw52，未写GPIO52/PWM，未开激光。**

### 43.4 收尾

17:34:11 `sync; reboot`；17:34:54官方SSH恢复，验证`ZWRT r0-b3bbdd6`、`7.3.10`、uptime≈31 s、`overlayfs:/overlay`；`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/tmp/g7615_phys_read`、模块消失；`/dev/mem`为RAM临时节点随重启消失，Flash未改，官方在线。证据 `official_after_reboot.txt`。

## 44. 外部同板型上游证据：G7615 V1 SPI-NAND pins52..57共用的高风险警告（仅检索，未操作硬件）

> 本轮离线检索并读取上游公开PR diff，为§42/§43的raw52冲突提供更直接参考。未重启/未写GPIO/寄存器；官方ZWRT在线。

- 读取 fxfall/ZWRT PR #343 `zte: add support for ZTE ZXHN HX5-FM1Pro`（<https://github.com/fxfall/ZWRT/pull/343>，diff已下载核对）；该机型与G7615 V1同ZX279132+外置FPGA+UX3326平台，DTS注释明确写：
  - `256 MiB SPI-NAND on &spifc @104 MHz`；
  - **`pins 52..57 (p3-9..p3-14, gpio3.4..9) carry &spifc SPI-NAND CLK/CS/SIO0..3 and are marked valid=0 in OEM SPI-NAND GpioInfoTbl`**；
  - `vid=155 table took them for WiFi rail enables and hogged`导致问题；具体例子：WiFi 3v3 enable接 pad54（gpio3.6/p3-11），**同时是SPIFC的SIO0**；若被gpio-hog抢占，SPI-NAND读ID超时-110/VFS panic；SPIFC驱动仅在claim前短暂脉冲该脚然后pinctrl交还SIO0。
- 这与我们本地材料的关系：
  - 原厂解密内核 `zte_boardparam` 的 G7615/G7612 profile（含 nfc）确实把命令0xA5项命名为`BOB_CHIP_RESET raw52`，vendor `zte_gpio_init`也会将valid输出项初始化为输出高——这是真实原厂代码/表；
  - 但上游同板型核对指出**原厂SPI-NAND版本的`GpioInfoTbl`会把pins52..57标valid=0**。说明原厂共享/旧表项未必在SPI-NAND硬件上实际生效，或运行时复制到bss的表会选择/屏蔽不同项；静态`g7612_GpioInfoTbl_si`条目byte0=01不能替代运行时表/引脚mux确认。
  - 因此不能把`BOB_CHIP_RESET raw52`直接当作可安全驱动的GPIO；若强行拉低可能影响SPI-NAND CLK/CS/SIO，且RAM运行期间仍需从闪存取数据/页表等。**在确认mux与运行时GpioInfoTbl前保持不写raw52。**
- 本轮仅增强风险证据，不改变静态候选事实。下一步：通过只读内核模块导出运行时`GpioInfoTbl`或读取pinmux word3中bank3pin4字段，并查明vendor是否在SPI-NAND版本真正走bsp_ux3326_reset；若该路被屏蔽，则复位可能由FPGA寄存器或其它GPIO控制，需要转查原厂用户态/FPGA路径。仍**不写GPIO52/PWM、不启用激光**。

## 45. 第十三次 RAM-only：严格只读内核模块导出完整pinctrl页，解码raw52 mux=1（非GPIO=2）——排除raw52作为当前可直接驱动复位脚

> 重大纠偏：原厂静态表`BOB_CHIP_RESET raw52`的真实pinmux字段值已实测为1，而GPIO功能值应为2。故目前/原厂初值都未把该pad交给GPIO，写bank3 DATA bit4不会控制物理pad；此前的raw52候选不能作为复位手段。本轮严格只读模块未写任何寄存器；仅既有experiment_done/位操作模块按流程配置FPGA。日志 `logs/ram13-20261227/`。

### 45.1 只读模块与RAM实机结果

- 新建并交叉编译 `live/pinctrl_probe/g7615_pinctrl_probe.c/.ko`：GPL，仅 `ioremap(0x10e20000,0x1000)` 后由 `/proc/g7615_pinctrl_probe`（0444）用 `readl` 打印全部256个字；**源码无任何 writel/写路径**。KO 47,072B，SHA256 **`873a86c46a4226462813cb11536f71c2298f88b2b781961990ad7c2510e29e31`**。
- 第十三次RAM：warm recovery cookie armed@9fffff80，`zero_boot_writes=true, layout=prod-single-104`；终版initramfs `89b0d7c0…c3967fced`启动，17:38:03 RAM SSH up。
- scp模块后sha256匹配，`insmod /tmp/g7615_pinctrl_probe.ko` RC=0，dmesg `read-only /proc/g7615_pinctrl_probe registered`。**配置FPGA前**原始页存 `pinctrl_page_before.txt`：
  ```text
  000: 1e00c8e7 096d8000 0007fbcf 5569b6db
  010: 00000fa5 000000fb 00000000 00000000
  020: 00000000 00000000 00000000 00000000
  030: ffffffff ffffffff ffffffff 00000000
  040: 00000000 00000000 00000000 00000000
  050: 0448912a 04285121 04489122 04289121 ... (至0x98若干pinconf位)
  ```
  其余至0xfff为0。完整256行见该文件。这证明pinctrl页可稳定只读，并给出U-Boot原始word2=`0007fbcf`（非前轮experiment后的ef）。
- 之后加载既有 `g7615_gpio_probe.ko experiment_done=1` RC0（word2 `0007fbcf→0007fbef`，只改bit5），`g7615_bitbang_loader.ko do_load=1` RC0，dmesg：
  ```text
  g7615_gpio_probe: experiment_done word2 0007fbcf -> 0007fbef
  g7615_bitbang: start ... bank1 DATA=67d0 DIR=000063c0 bank3 DATA=8073 DIR=00008077
  g7615_bitbang: done  len=3789476 bank1 DATA=7690 (before 67d0) DONEbit12=1 bank3 DATA=8073 (before 8073)
  ```
  DONE=1确认；再读pinctrl页仅word2变`0007fbef`，其余pinmux字不变。证据 `after_diag_done.txt`。**模块没有写GPIO52。**

### 45.2 raw52字段解码（现有上游pin_data模型）

- `decode_pinmux_constants.py`来自ZWRT `110-pinctrl-zx279133.patch`，bank-range与vendor DTB吻合：bank3（p3组）有两段宽度 `<6 pins×3bit, 7 pins×2bit>` 共32位。
- 全局pin编号 p3组从43开始；vendor raw52对应名称 **p3-9**，是bank3内第10个pin → 在第二段中：`pdata[52]=(word_offset0x0c, shift=24, width=2)`。
- 上游DTB `gpio-range` 给raw52的 **GPIO mux function value = 2**。
- 实测/静态word3=`0x5569b6db`：`field=(word3>>24)&3 = 0x55&3 = 1`。**当前真实mux=1（非GPIO=2）**。
- vendor `zte_boardparam` entry59/117/149初值word3同样`5569b6db` → **vendor初始化后该pad mux也为1，不是GPIO**。vendor `zte_gpio_init`虽把raw52的GPIO控制器DATA/DIR设为输出高，但pad仍由功能1控制；`bsp_ux3326_reset`这条GPIO路径对本机很可能是无效/被运行时屏蔽的遗留表项。与上游PR#343“pins52..57用于SPIFC、OEM SPI-NAND GpioInfoTbl valid=0”完全一致：**不能拉低raw52，也没有证据它控制BOB复位。**

### 45.3 结论与下一步

- **排除**：在确认mux保持1的情况下，raw52不是可直接操作的BOB_CHIP_RESET物理脚；不再计划对GPIO52做置1/清0实验，避免占pinmux后破坏SPI-NAND。
- 仍成立的事实：vendor静态命令表项165名BOB_CHIP_RESET/raw52/valid；RAM GPIO控制器bit4输出高。但这些只是未生效的GPIO寄存器状态，不等于pad功能。
- 下一步转向：①查明厂商SPI-NAND/本机实际如何控制UX3326复位（可能FPGA寄存器、其它已mux为GPIO的pin、或 `bsp_ux3326_reset`未生效而由电源/上电默认释放）；②逆向 vendor `UX3326.ko`/`bspdriver.ko` 调用及 `do_cmd_set`运行时GpioInfoTbl byte2/极性，寻找真正的复位路径或其它命令；③继续使用只读模块观察，不盲写pinmux。**未写GPIO52/任何GPIO、未切pinmux、未启用激光。**

### 45.4 收尾

17:39:29 `sync; reboot`；17:40:12官方SSH恢复。验证`ZWRT r0-b3bbdd6`、`7.3.10`、uptime≈28s、`overlayfs:/overlay`；`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/proc/g7615_pinctrl_probe`、`/tmp/g7615_pinctrl_probe.ko`及所有g7615模块消失。Flash未改，官方在线，G1610尚未接入。证据 `official_after_reboot.txt`。

## 46. 离线转查真实控制路径：vendor DTB确认I2C1控制器14f04000但pin组p0-9/p0-10与A53 Vcore PWM致命冲突

> 本轮仅离线读解密DTB/上游DTS，未启动RAM、未访问硬件、未写任何寄存器。官方ZWRT在线。

- 解密 `vendor_kernel1_fdt_132SG.dts` 别名明确：
  - `i2c0 = "/soc/i2c@14f03000"`；
  - **`i2c1 = "/soc/i2c@14f04000"`**，节点 `compatible="zte,zx-i2c"`，`reg=<0 0x14f04000 0 0x1000>`，interrupts `<0 0x2c 4>`，`clocks=<0x15 0x01>`，`clock-names="i2cclk"`，`clock-frequency=<0x186a0>`100k，`resets=<0x15 0x00>`，`status="okay"`。
  - i2c0同样结构但15→14/irq0x2b；这与RAM ZWRT只有i2c-0(`14f03000`)一致，说明UX3326所用**adapter1的SoC硬件控制器是14f04000**，不是FPGA软件I2C，也不是仅缺驱动名称。
- 但vendor DTB的pin组：
  ```text
  i2c1-pins { function = "i2c1"; pins = "p0-9\0p0-10"; configs = [00 00]; };
  ```
  本地上游ZWRT `zx279132-zte-g7615.dts` 头注释明确 **`&i2c1 on p0-9/p0-10 is permanently locked for A53 Vcore Buck PWM`**。即这些pad被PWM给A53核心电源buck，不能在运行中改mux成I2C/GPIO；盲启用i2c1或用p0-9/p0-10 bitbang可能使Vcore调节失效、PMIC/CPU硬复位。
- 另外i2c1 pinctrl属性只在vendor DTB pin group定义，未看到节点直接`pinctrl-0`引用（vendor可能由bootloader或其他表设置）；这也需注意。上游PR#240针对ZX279201+UX3326仅给GPIO6方案，明确不适用于本V1；此处不引用为可操作依据。
- 对真实复位/I2C路径的下一步（均先离线/只读）：
  1. 逆向vendor `bspdriver.ko`的`i2c1_setup`及`UX3326.ko`初始化，确认它是否真的驱动14f04000、是否仅依赖bootloader已配置mux，或还有未用的备用引脚组/FPGA桥；
  2. 检查上游 `zx-i2c` 驱动在ZX279132上对14f04000的兼容性/时钟复位实现；如未来考虑I2C1，必须先证明p0-9/p0-10不在当前PWM活动路径或有硬件可逆替代，否则禁止动其pinmux；
  3. 从原厂rootfs用户态脚本/模块查找UX3326是否经FPGA寄存器间接控制（例如复位/激光使能），而非SoC GPIO/I2C。
- 本轮没有获得硬件新数据；结论是**最简单的“给内核加i2c1节点”方案存在核心供电风险，不直接执行**。仍不写GPIO52/PWM、不启用激光。

## 47. `bspdriver.ko`静态反汇编：UX3326走标准Linux `i2c_get_adapter(1)` + `i2c_new_device`，`bob_i2c1_*`经`i2c_transfer_buffer_flags`（离线）

> 继续Round46的离线逆向，未操作设备、未加载vendor模块、未访问I2C/PWM/GPIO。官方ZWRT在线。

### 47.1 `i2c1_setup` @ bspdriver.ko offset `0x12b0..0x13bc`

`aarch64-linux-gnu-objdump -dr --disassemble=i2c1_setup extracted/kmodule/bspdriver.ko`（完整输出可从该命令重放）：

1. 从`kmalloc_caches+0x38`分配客户端记录（约0x60字节级），`.data+0x150`作为第一块`struct i2c_board_info`，并保存其指针到`.data+328`；另`.data+0x150+0x50`为第二块board_info。
2. `mov w0,#1; bl i2c_get_adapter` —— **明确请求标准Linux I2C bus编号1**，不是GPIO bitbang/FPGA私有API。
3. adapter为NULL时打印错误并返回`-1`；否则：
   - `i2c_new_device(adapter, board_info_A)` → 保存client指针到记录`[0]`；
   - `i2c_new_device(adapter, board_info_A+0x50)` → 保存client指针到记录`[8]`；
   - 两者都成功→`kfree`临时记录、`i2c_put_adapter`、返回0；任何失败走注销/清理并返回错误。
4. 即原厂UX3326所依赖的`bob_i2c1_*`服务要求系统中存在**注册成功的adapter1**，否则`i2c1_setup`失败。当前ZWRT RAM/官方只有i2c0 adapter，所以vendor初始化模式在此环境不能直接成立。
5. board_info具体设备名/addr未在本轮解码（位于`.data+0x150`重定位区），但逻辑上创建两个I2C client；Round46已确认vendor硬件adapter1=DTB i2c1@14f04000。进一步可dump两个board_info中的addr/name，或与UX3326探测地址核对。

### 47.2 `bob_i2c1_writeb` @ `0xc00..0xcb8`

- 调`generic_addr_to_client1(addr)` @`0x688`：先在`.bss+0x40`起的4槽缓存中按addr查找已发现client；未命中则`bus_find_device(&i2c_bus_type, NULL, addr, generic_i2c_match1)`找已注册client并缓存。找不到返回NULL。
- 找到后：`mutex_lock` → `bl i2c_transfer_buffer_flags` → `mutex_unlock`；即标准Linux I2C客户端传输。`bob_i2c1_readb/readbytes/writeb/writebytes`同一体系。
- 该路径没有直接操作GPIO/FPGA；I2C控制器低层是vendor `zte,zx-i2c`驱动+DTB配置，pin路由必须先由bootloader/板级配置为I2C功能。
- 结论：vendor模块层面没有发现替代GPIO脚或FPGA桥；它明确假设bus1可用。若要复现此路径，核心障碍仍是**i2c1@14f04000的p0-9/p0-10与A53 Vcore Buck PWM冲突**以及vendor板上该组引脚实际mux如何设定。
- 下一步可离线：(a)解码board_info两设备地址/名称；(b)逆vendor `zte,zx-i2c`驱动/DTB时钟复位，确认14f04000与clock id15启用顺序；(c)从原厂启动脚本/更早启动阶段查是否曾把p0-9/10设为I2C、而ZTE PWM驱动又如何接管；若不能安全分时，考虑FPGA寄存器间接访问或其它未公开诊断接口，不强行改PWM引脚。仍**不写GPIO52/PWM、不启用激光**。

## 48. 解码 `bspdriver.ko` 两个 `i2c_board_info`：`i2c1-0 @0x60` 与 `i2c1-1 @0x54`（离线）

> 承接§47，对relocatable `extracted/kmodule/bspdriver.ko`的`.data`（fileoff0xa668,size0x1fa0）做十六进制/结构偏移解析；未加载vendor模块、未访问I2C/GPIO/PWM。官方ZWRT在线。

- `.data+0x150`第一块`struct i2c_board_info`原始字节：
  ```text
  0150 69 32 63 31 2d 30 00 00 ...   ASCII "i2c1-0"
  0160 00 00 00 00 00 00 60 00 ...   +0x16处u16小端 = 0x0060
  ```
  type[20]在+0，flags在+0x14，addr在+0x16 → **type="i2c1-0", 7-bit地址0x60**。与`UX3326.ko`经`bob_i2c1_*`访问的0x60完全一致。
- `.data+0x1a0`第二块（第一块+0x50）：
  ```text
  01a0 69 32 63 31 2d 31 00 00 ...   ASCII "i2c1-1"
  01b0 00 00 00 00 00 00 54 00 ...   +0x16处u16小端 = 0x0054
  ```
  → **type="i2c1-1", 7-bit地址0x54**。第二client用途尚未确认，勿仅凭地址猜芯片。
- 两设备均由`i2c1_setup`在标准adapter1上`i2c_new_device`注册；vendor `bob_i2c1_*`按addr找到的0x60节点就是`i2c1-0`。进一步可离线查rootfs/kmodule谁使用`i2c1-1@0x54`，以及vendor zx-i2c 14f04000时钟/复位/pinmux启动顺序。硬件风险不变：pin组p0-9/p0-10锁定Vcore Buck PWM，未进行任何I2C/PWM/GPIO操作。

## 49. 原厂rootfs启动脚本审计：UX3326前先fpga_download→ex_gpio→bspdriver，`ux3326_proc`仅同步BOB配置（离线）

> 本轮只读已提取vendor rootfs/脚本文本，未运行vendor脚本/模块/工具，未操作设备。官方ZWRT在线。

### 49.1 `etc/rcS.d/S43BSPDriver`

脚本先经`setmac 2 2855`/`/userconfig/flag_type`选择`fpga_download.ko`是否带`xlinx2ZG5=1`（特定区域/型号参数），流程：
1. `insmod /kmodule/fpga_download.ko [xlinx2ZG5=1]` → FPGA下载/初始化；
2. `insmod /kmodule/ex_gpio.ko`（若存在）；
3. `insmod /kmodule/bspdriver.ko` → 其中i2c1_setup等注册I2C clients/GPIO驱动；
4. 可选`vpnled.ko`；
5. `rmmod fpga_download.ko`。

说明i2c1/bspdriver在FPGA初始化之后加载；脚本本身**没有**i2c1 pinmux、UX3326 reset GPIO或PWM改配命令，具体都在闭源ko/早期bootloader中。

### 49.2 `etc/rcS.d/S99modules` 与 `bin/ux3326_proc`

- 后续`S99modules`先运行`/bin/ux3326_proc`，再`insmod /kmodule/UX3326.ko`（若存在），随后才加载peripheral等其它模块。此顺序远晚于S43BSPDriver，因此UX3326模块加载时标准i2c adapter1/客户端应已由bspdriver创建。
- `bin/ux3326_proc`是5884字节ARM32 ELF动态链接工具（Buildroot2017.05/glibc），导入open/read/write/ftruncate等，不含GPIO/ioctl/SOC寄存器操作字符串。字符串显示它处理：
  - `/userconfig/bob_ux3326.bin`；
  - `/tagparam/bob_ux3326.bin`；
  - CRC计算、文件长度512分块读写、`stat failed/ftruncate failed`等日志。
  即**用户态固件/校准配置同步工具**，不是reset/激光使能程序。
- rootfs含`etc/BOB_UX3326.bin`1344字节校准/配置blob及`/etc`下多个GN28L95 BOB配置；未在用户脚本中发现对I2C1控制器/GPIO的直接操作。
- rootfs文本搜索`bspdriver/ux3326_proc/bob_ux3326/userconfig/pwm/fpga_download`仅命中上述启动脚本与`etc/onucfg`等配置引用，无独立i2c1运行脚本。

### 49.3 结论与下一步

- 原厂启动顺序证明：FPGA位流先由`fpga_download.ko`加载，随后`bspdriver.ko`建立I2C1客户端/板级资源，最后`UX3326.ko`做BOB驱动/校准；用户态工具只搬运配置。没有证据表明存在简单的用户态GPIO复位脚本或备用I2C通道。
- 因此未知仍集中在内核/bootloader闭源配置：vendor zx-i2c启用14f04000时如何设置p0-9/p0-10 mux、PWM驱动何时接管；以及`bsp_ux3326_reset`实际是否有效（raw52 mux非GPIO已排除）。外部资料中G7615AV5的UX3326走`/dev/i2c-2`（其它硬件方案），不能套用到本V1。
- 下一步：优先离线逆vendor zx-i2c时钟/复位与pwm/pinctrl初始化顺序，或查其它模块是否实际控制UX3326供电/复位；继续禁止在ZWRT直接启用i2c1/改p0-9/p0-10 mux/写GPIO52/开激光。本轮仅静态文本审计，无硬件新数据。

## 50. 上游pinctrl驱动源码级确认：硬件mux值1=SPIFC，GPIO值由DTB gpio-range给出(raw52=2)；ZX279132明确拒绝I2C1 mux

> 对本地 `ref/110-pinctrl-zx279133.patch` 的 `zx279133_set_mux` switch逐项核对，进一步钉死§45结论并澄清enum名称不是寄存器编码。仅离线静态读patch，无硬件操作。

- patch中`enum zx279133_mux_function { ZX279133_MUX_GPIO, ZX279133_MUX_SPIFC, ... }`只是**软件function索引**，不能把GPIO当硬件值0。实际`zx279133_set_mux`按function分支传硬件mux值：
  ```c
  case ZX279133_MUX_GPIO:
      return zx279133_set_pin_mux(pctldev, group, pinctrl->gpio_mux[group]);
  case ZX279133_MUX_SPIFC:
      if (group < 52 || group > 57) return -EINVAL;
      return zx279133_set_pin_mux(pctldev, group, 1);
  ```
  即 **SPIFC硬件值=1，限raw52..57**；GPIO值取`gpio_mux[group]`，raw52由DTB gpio-range映射为 **2**（`decode_pinmux_constants.py`的gpiomux）。因此§45实测word3 bits24..25=`1`明确为 **SPIFC功能**，不是GPIO2；厂商初始化word3同值也选择SPIFC。此前排除raw52 GPIO路径结论得到源码级确认。
- 对ZX279132：
  ```c
  case ZX279133_MUX_PWM:
      if (is_132) { if (group==13||group==14) set_pin_mux(...,2); return -EINVAL; }
  case ZX279133_MUX_I2C1:
      if (is_132 || ...) return -EINVAL;
  ```
  `zx279132_i2c0_groups={"p0-7","p0-8"}`；注释明确“On ZX279132, p0-9 and p0-10 drive the SoC vcc0v8_a53 Buck PWM feedback network (inverted duty cycle: HIGH triggers PMIC UVLO hard reset). Never expose p0-9/p0-10 in pwm/i2c1 pin groups and reject any mux write to pins9/10 with -EPERM.” 驱动中ZX279132的I2C1 function直接拒绝。
- 这与vendor DTB仍列`i2c1-pins p0-9,p0-10`矛盾：vendor闭源pinctrl/早期bootloader可能有未公开处理，但上游针对真实G7615 V1已确认不能把这些pad给I2C1。**本轮再次确认不能在ZWRT启用i2c1或修改p0-9/10。** 要访问UX3326，继续查vendor实际启动mux/是否有硬件可安全切换窗口或其它控制接口；未写GPIO52/PWM、未启用激光。

## 51. xpondrv I²C/BOB相关符号与字符串排查：候选均指向上游ONU光模块遥测/通用OLT栈，未找到UX3326间接入口（离线，否定线索）

> 离线扫描`extracted/rootfs1/bin/xpondrvARM32.bin`符号/字符串，未执行程序或操作硬件。官方ZWRT在线。

- `symbols_nm.txt`中存在一批I2C符号：`miniolt_i2c_read/write`@0x25714/257cc、`xpondrv_i2c_read/write`@0x21c428/494、`xp_hal_i2c_read/write_by_cpu`@0x21c500/570、`fpp_cpld_i2c_read/write`@0x4418b8/928、`oltPonGetI2cId`@0x3ed320、`xpondrv_get/set_i2c_data`@0x35166c/0x35184c等。仅凭名字不能认为与下游UX3326相连。
- 字符串扫描：`ux3326`0条、`bosa`0条；`bob`仅出现在`macDataApi...ComboB`内部子串，不是BOB光组件驱动。`i2c`相关字符串上下文：
  ```text
  optical moudle is offline
  [%s,line:%d] write i2c error
  read Trx Info failed, ret = 0x%x!!
  write in 0x7b i2cdata = %d ... 0x7f
  write in 0xc1 i2cdata = %d ... 0xb5 ...
  ```
  邻近函数字符串`handleOnuTxRssi...`/`checkOnuSupportCpl...`表明这些0x7b..7f/0xc1/0xb5寄存器操作服务**上游ONU光模块Trx/DDM遥测或OLT芯片通用诊断**，没有UX3326复位/校准/BOB语义证据。
- `miniolt_i2c_read/write`的nm地址处反汇编呈函数尾部/栈帧片段，说明这些符号可能是内联片段或地址/指令集标记需先校正；本轮不对其做功能断言，也不将其作为可用间接I²C主控。
- 结论：未找到xpondrv可直接访问UX3326的寄存器接口；不能把上游DDM I²C调试路径当作下行BOB旁路。下一步仍应回到闭源启动mux/实际复位控制，或确认能否通过安全GPIO bitbang的其它未占用引脚；不写GPIO52/PWM、不启用激光。

## 52. 全局模块/FPGA字段再排查：仅UX3326.ko与bspdriver引用UX3326/BOB，FPGA公开字段无UX3326专用复位（离线，进一步收窄）

> 离线扫描extracted/kmodule全部.ko与FPP regdb，不加载vendor模块、不访问硬件。官方ZWRT在线。

- 对`extracted/kmodule`所有`.ko`做原始字节匹配`UX3326/ux3326/bsp_ux3326_reset/BOB_CHIP_RESET/i2c1-0/bob_i2c1`：仅
  - `UX3326.ko`（35,488B）：UX3326/ux3326、bsp_ux3326_reset、bob_i2c1；
  - `bspdriver.ko`（133,280B）：ux3326、bsp_ux3326_reset、i2c1-0、bob_i2c1。
  其它vendor模块均未出现这些字符串；没有发现第三个独立控制/电源/复位驱动。
- 对`logs/xpondrv/fpp_regdb_fields.txt`搜索bob/ux3326/laser/mod_reset/module/opt_rst等：没有UX3326或BOB字段；仅发现FPGA PON MAC通用光模块复位字段如`opt_rst_en/opt_rst_pol/opt_rst_wid`、`#869 epon_opt_rst mod5 base0x1089c`、`#1132 epon_opt_rst base0x11c84`、`#1598 opt_rstcfg base0x118d0`、`#1599 act_opt_rstcfg base0x118d4`及`ponrst`等。这些属于PONMAC/上游光模块复位计时框架（许多位于未验证/不可实现区），**没有证据它们驱动下行UX3326 BOB**，不能把`opt_rst_*`当UX3326复位去写。
- 已读校验的`logs/ram4-20261227/validated_regs_decoded.txt`中optical/ponrst等也只是PON SerDes/光检测常规项，无BOB/UX标识。
- 结论：在已恢复的vendor软件资产中，UX3326的唯一访问路径仍是`UX3326.ko → bspdriver`的`bob_i2c1_*`/`i2c_get_adapter(1)`；复位名义路径`bsp_ux3326_reset`→`BOB_CHIP_RESET raw52`已证实raw52=mux SPIFC非GPIO。未找到第三个驱动或已公开FPGA字段可作为安全替代。下一步应优先静态分析vendor `UX3326.ko`完整初始化是否可在无reset下工作、以及vendor zte-zx-i2c控制器14f04000是否可能在不改PWM引脚的前提下由SoC内部路由/仅作只读诊断；在无硬件确证前不触碰p0-9/p0-10或raw52。

## 53. `UX3326.ko` 反汇编：模块init不调用reset，等待约11ms后直接探测；`func_reset`仅ioctl路径，名义reset对初始化并非必需（离线）

> `aarch64-linux-gnu-objdump -dr`分析`extracted/kmodule/UX3326.ko`，未加载vendor模块、未访问硬件。

### 53.1 `init_module/bob_init` @0x223c..0x2378

- 入口把内部函数`bosa_i2c1_readbyte/writebyte`地址写入两个导出函数指针；设置delay常量`x21=0x418958`（`mov #0x8958; movk #0x41,lsl16`），循环11次`__const_udelay`（对应约11ms）。
- **此路径没有`bl bsp_ux3326_reset`，也没有直接GPIO操作**。延时后：
  - `w3=1, w2=stack, w1=0, w0=0xffffffc0(-64)` → `bl bob_i2c1_reads_UX3326`读取1字节响应到栈；
  - 返回值<0（I2C错误）走错误printk→`bob_exit_iicmux`→返回-1，模块加载失败；
  - 读到的首字节==0xff也走失败；
  - 否则调用`init_UX3326` @0x1e54；其返回<0同样失败；成功后才`__register_chrdev(0xa3,0,"...",...)`注册字符设备。
- 所以vendor模块加载本身假设**硬件已上电且保持复位释放**；`func_reset`不是模块init的前置步骤。只要硬件默认释放，`bsp_ux3326_reset`无效并不阻止初始化流程——但I2C总线/addr0x60必须真正可通信，且首字节不能0xff。

### 53.2 `init_UX3326` @0x1e54..0x2074（概要）

- 先memset本地缓冲0xff，`ReadConfigFile`读取/处理1344字节配置（两次0x540长度），`snprintf`/比较/CRC相关，条件调用`save_cfg_to_flash`、`WriteConfigFile`；
- 随后可见`memcmp`后调用`bob_i2c1_writes_UX3326(w0=0xffffffc0, w1=0, 栈buf, len=0x28)`向UX3326写入配置数据（具体异常分支需完整数据流才能断言，不在此展开）。
- `func_reload_data` @0x1fd8会再次调用`init_UX3326`；功能为配置重载。

### 53.3 `func_reset` @0xe00..0xebc（ioctl/reset路径，非init自动调用）

- 明确`mov w0,#1; bl bsp_ux3326_reset`；循环11次`__const_udelay(0x418958)`约11ms；再`mov w0,#0; bl bsp_ux3326_reset`。
- 随后清response首字节并向用户`__arch_copy_to_user`复制0x108字节；不检查`bsp_ux3326_reset`返回值。该函数只在外部调用reset/ioctl时执行，但如§45/50所证raw52的GPIO控制器位不驱动物理pad（mux=SPIFC），所以这条reset实际上不能切换物理复位脚；而init_module本身不依赖它。
- 结论：软件初始化链对reset的需求可能仅是假设默认释放；真正阻塞首步是从未注册的SoC I2C1@14f04000读addr0x60。不得据此改PWM引脚。若未来能证明上电放行安全并找到不改核心PWM的访问方式，bob_init设计上可无reset探测；当前仍不启用I2C1/PWM、不写GPIO52、不启用激光。

## 54. 阶段2C阶段结论：UX3326访问被核心供电复用封死，继续软件盲试不可接受（截至Round38）

- 已完成的软硬件证据链：
  1. 官方持久ZWRT在线、终版initramfs可RAM-only启动，第十二/十三次实机加载诊断+位操作模块确认FPGA DONEbit12=1；Flash未改。
  2. FPGA寄存器只读建图/写恢复取得大量有效证据，但key读取/DGEMM在未证实校准前超时；从未启txen/激光。
  3. 原厂备份→内嵌nand.ko zte_decry_buf密钥派生→离线解密并解压原厂vmlinux/DTB→符号化完成；由此定位UX3326名义reset raw52及i2c相关模块，证据可靠。
  4. raw52=p3-9经RAM只读pinctrl实测field=1；上游驱动源码确认1=SPIFC、GPIO=2；vendor初值亦1。排除用GPIO52复位。
  5. vendor UX3326唯一访问=bspdriver `i2c_get_adapter(1)`标准I²C；两个client `i2c1-0@0x60`(UX3326)、`i2c1-1@0x54`；无FPGA/私有bitbang后备。UX3326.ko init不先reset，约11ms后直接探测addr0x60，失败即拒绝加载。
  6. vendor DTB把adapter1指向i2c1@14f04000，pins p0-9/p0-10；上游ZX279132 pinctrl驱动明确把这两脚列为vcc0v8_a53 Buck PWM反馈，HIGH可触发PMIC UVLO硬复位，并拒绝其PWM/I2C1 mux写入；RAM ZWRT仅注册i2c0，pinctrl word0 p0-9/10字段现状亦为受保护功能值0。
  7. 原厂rootfs/全部kmodule/FPGA regdb/xpondrv线索均未找到第三控制驱动、用户态复位工具、安全备用I²C或UX3326专用FPGA字段。
- **具体阻塞**：要让G1610接入，必须先使UX3326可控并校准/开激光；其唯一软件入口需要不存在且引脚被锁定的标准I2C1。启用它必须改p0-9/p0-10的mux或外接安全隔离/飞线/硬件改板，前者有核心供电硬复位风险，后者超出纯RAM-only软件范围且需硬件接线依据。FPGA OLT发射激光同样在UX3326上电/校准/DDM/安全未证前不应启用。
- 结论：目标尚未完成，G1610未接入。在获得新增硬件资料（例如可安全分时/隔离I²C1的电路证据、厂商早期启动mux配置/原理图、或其它物理可用的BOB访问接口）前，不再重复纯软件重启或进行高风险mux/激光试验；保持官方ZWRT在线与Flash不变。本文件§1–54及logs为完整证据链。
  - **后续纠偏（§55–56）**：该“受保护功能值0=PWM”前提经原厂 DTB、U-Boot 与内核板级 pinmux 代码核对为误判；raw0 实际对应 I2C1，mux1 才是 U-Boot PWM 命令使用的功能。RAM14 已在不改 pinmux/PWM、不写 Flash 的情况下启用 I2C1 并成功只读访问 UX3326（0x60，寄存器 0x00–0x37）。

## 55. 重大纠偏：原厂 U-Boot/内核板级 pinmux 证明 p0-9/p0-10 运行时是 I2C1，不是 PWM（离线静态，尚未做新硬件写入）

> 2026-12-27 18:00–18:20 离线分析。未加载任何新模块、未改 Flash、未运行新实验；官方 ZWRT 仍在线。

### 55.1 原厂 DTB 的 `configs` 是每脚 mux 值，i2c1 明确为 0

- `vendor_kernel1_fdt_132SG.dts`/`132SC.dts` 的 `pinctrl@10e20000`：
  - `i2c1-pins`: pins=`p0-9`,`p0-10`，configs=`[00 00]`。
  - `pwm_pins`: pins=`p0-9`,`p0-10`,`p0-13`,`p0-14`，原始大端字节为 `01 01 02 02`（dtc 显示 `<0x01010202>`）。
  - `i2c0-pins`=`[00 00]`、`mdio0-pins`=`[00 00]`、`spifc-pins`=`[01 01 01 01 01 01]`，分别与官方/运行态 p0-7/8、p2-16/17、p3-9..p4-1 的实测 raw mux（0、0、1）吻合。
  - `pinctrl-zx,gpio-range` 给 p0-9/p0-10 的 GPIO mux 值为 2、p0-13..16 为 3。
- 因此 p0-9/p0-10 的 2-bit 字段解释为：**0=I2C1，1=PWM，2=GPIO**。以前把 raw0 当作 PWM 的推断与 vendor DTB 和 U-Boot 代码均不符。

### 55.2 原厂 U-Boot 的 PWM 命令直接给出三路 PWM 引脚与 raw mux

- `mtd1_u-boot.bin` 明文 0x6a5f0：`regulating voltage for VCC0V8(pwm 0),VCC0V8_A53(pwm 1),VCC0V8_A(pwm 2), id = 0..2, duty_cycle = 0...10`。
- U-Boot PWM 命令入口 `0x292c0` 解析 id 后直接写 `pin_mux_base=0x10e20000`（函数 0x29340/0x29380/0x293c0）：
  - id0 `VCC0V8`：清 word0 bits19-20、置 1 → p0-9 mux=1；
  - id1 `VCC0V8_A53`：清 word0 bits21-22、置 1 → p0-10 mux=1；
  - id2 `VCC0V8_A`：清 word0 bits25-26、置 2 → p0-13 mux=2。
- 与 vendor DTB `pwm_pins` 字节逐项一致；间接再次证明 `pwm` 仅在 mux=1/2，而 0 是 I2C1。

### 55.3 正常启动只把板级 pinmux 表写成 mux0，不调用 PWM 命令

- 原厂内核无标准 pinctrl 驱动注册：全 `.kernel` 反汇编没有任何对 `pinctrl_register`/`pinctrl_register_and_init` 的调用（仅 core 本身定义）；`pinctrl-zx,bank-range` 等 vendor 解析属性字符串也不在 vmlinux，只有 leftover of_match 表和函数名串。
- `zte_gpio_init`（`0xffffff80083a9dcc`）在 `zx_gpio_probe` 成功路径被调用（`0xffffff8008371344`）：它取 `get_pinmux_base()`（DT `10e20000`），将 `current_board+0x2c` 起 6 个 u32 直接写入 pinmux（`0x83a9f80..0x83a9fa4`）。
- VID=116 越界回退 59，`zte_boardparam[59]`（VA `0xffffff8008b252c0`）的 6 字为：`1e00c8e7 096d8258 0077fbff 5569b6db 000007a5 000000fb`。所有 G7615/G7612 profile（57/59/117/141/149）的 word0 均为 `1e00c8e7`：**p0-9 bits19-20=0，p0-10 bits21-22=0**。
- U-Boot 自身也有相同的板级表逻辑：`0x234f0..0x23638` 按 VID 选板级记录，循环把 `entry+0x2c` 起 6 字写到 `0x10e20000`；U-Boot 明文区在 0x7cabc/0x7cbcc/0x7e65c/0x7ea9c/0x7f42c/0x7f75c/0x7f86c/0x7fb9c 保存的 G7615 表项同样以 `1e00c8e7 096d8258 ...` 开头。
- U-Boot 正常 `bootcmd` 字符串（含 `bootm ...#conf@132SG` 等）不含 `pwm` 命令；全 U-Boot 对 PWM 控制配置函数 `0x29138` 的 3 次直接调用都在 id0/1/2 分支内（0x29368/0x293a8/0x293e8），正常启动路径无该调用。故 **VCC0V8_A53 在正常启动中并未由 Linux/Uboot 的 PWM 持续调节，核心电压依靠固定/硬件默认值**；DTS 的 `pwm-regulator`/cpufreq 只是名义配置，PWM 物理输出未选区到 pad。
- PON 模块只碰 word2：`zte_xgpon`/`zte_xeaspon`/`zte_xespon` 对 `pin_mux_base+8` 清 bit4、置 bit7（p2 域）；`np.ko low_power_api_io_drive_input` 写 word0=`0xfe7fffff`（只清 bits23-24）并写 word1..3/高偏移，属低功耗 API，不动 p0-9/p0-10 的 bits19-22。`plat_132.ko` 只映射 pinmux 基址，写 p0-13 调试时钟或 word1 位段，不写 p0-9/p0-10。

### 55.4 结论与安全含义（静态证据，仍需 RAM 只读验证）

- **原厂 G7615 V1 实际运行状态**：U-Boot 早期和内核 `zte_gpio_init` 都把 p0-9/p0-10 写为 mux0；按原厂 DTB 即 I2C1；`zx_i2c_probe` 虽调用可选的 `devm_pinctrl_get`/`pinctrl_lookup_state`，但在无 pinctrl 驱动的原厂核心里失败后仅告警继续，不改 mux；`zx_pwm_probe` 同理，PWM 不能改变引脚。故原厂 UX3326 I2C1 与 A53 供电压降并不需要在 p0-9/p0-10 上分时复用：**正常启动从一开始就选择 I2C1，PWM 路径未被硬件选区，核心电压为固定/默认**。
- 此前上游 ZWRT 驱动把 raw0 误判为 PWM 并在 ZX279132 上全局拒绝 pins9/10 mux 写入；更可能的情况是：mux=1（PWM）才是高风险功能，而 mux=0（I2C1）正是原厂默认安全状态。仍不盲写 mux：后续 RAM-only 实验只准备启用已有 `i2c@14f04000` 控制器（DTB 仅 `status="okay"`，不加 pinctrl-0、不改 PWM/pinmux），并先/后读取 pinmux word0 与 pinctrl-handles 验证完全未变，再做 0x60/0x54 只读 I2C 探测。
- 边界：本节为离线静态+官方系统只读状态；尚未启用 I2C1、未访问 UX3326、未开激光、未改 Flash，G1610 仍未接入。下一步见 `RAM14`。

## 56. RAM14 实机里程碑：不改 pinmux/PWM，仅启用 I2C1 即只读访问 UX3326 0x60（RAM-only）

> 2026-12-27 18:23–18:31。用户已授权 RAM-only 实验；未写 Flash、未开激光、未写 UX3326 配置寄存器、未改 pinmux/PWM。证据目录 `logs/ram14-20261227/`。

### 56.1 实验镜像与启动

- 以已实机验证的 ZWRT RAM initramfs 为基础，仅在内核 DTS `zx279132-zte-g7615.dts` 末尾添加：
  ```dts
  &i2c1 {
      status = "okay";
  };
  ```
  **没有添加 `pinctrl-0`/`pinctrl-names`**，未动 `pwm_pins`、`regulator@cpu`、任何 pinctrl 值。源码副本 `build/ram14_i2c1.dts`，原 DTS 备份 `logs/zx279132-zte-g7615.dts.before_ram14`。
- 增量重建后新 initramfs `logs/ram14-20261227/ram14_i2c1_initramfs.itb`：24,168,132 B，SHA256 `f7005c5970f913edf2daec18bb08160a39c0b1570d495fe345e61d0cc9339f8d`；内嵌 DTB 22,956 B、SHA256 `c890f2dcf73d0f075c08ad7e52aa8ffde18b032bffa7b24629574166216c3b84`，核对 `/soc/i2c@14f04000/status="okay"` 且该节点属性列表无任何 `pinctrl-*`。旧 `build/output/…initramfs.itb`（`89b0d7c0…c3967fced`）未被覆盖。
- 官方持久系统预检：`r0-b3bbdd6`/`7.3.10` 在线，无 `/dev/i2c-1`、`/dev/spidev1.0`、临时模块；`official_preflight.txt`。
- warm recovery：`insmod g7615_warm_recovery.ko` 后 dmesg `SYZH cookie armed at 9fffff80`；恢复页 `/status` 返回 `recovery_reason=warm_force_httpd`、`zero_boot_writes=true`、`layout=prod-single-104`、`M6.19-OPEN`，PC 获得 `192.168.113.108/24`（`recovery_status.json`）。
- `/upload` 返回 `ok=true, mode=ram-only, bundle_valid=true, addr=0x91000000, sha256=f7005c59…339f8d`；`POST /boot-ram` 返回 `ok=true, kernel_gz=7,583,484, dtb=22,956, 0 flash writes`（`upload_response.json`、`boot_ram_response.json`）。约 36 s 后 RAM 系统 SSH 就绪，`/` 为 tmpfs。

### 56.2 I2C1 注册与 pinmux 未变化证明

- RAM 系统内 `/dev/i2c-1` 存在，`/sys/bus/i2c/devices/i2c-1 -> …/14f04000.i2c/i2c-1`，adapter 名 `zx279133-i2c (14f04000.i2c)`；dmesg：
  ```text
  [    6.843504] zx279133-i2c 14f04000.i2c: registered bus i2c-1 at 100000 Hz (wclk 25000000 Hz)
  ```
- `pinctrl-handles` 中只有 spifc/mdio0/i2c0/ssp0/pon_ben，**没有 `14f04000.i2c`**；`grep -c '14f04000.i2c'` 返回 0。说明标准 ZWRT I2C1 driver 没有申请或切换任何 pinctrl 状态（源码 `i2c-zx279133.c` 本身也不含 pinctrl 调用）。
- 只读模块 `g7615_pinctrl_probe.ko`（SHA256 `873a86c4…29e31`）读取 `0x10e20000`：
  - I2C 探测前：`word0=1e00c8e7 word1=096d8000 word2=0007fbcf word3=5569b6db word4=00000fa5 word5=000000fb`；
  - I2C 多次读操作后：6 字完全相同；word0 bits19-20/21-22 始终为 0（p0-9/p0-10 始终 mux0=I2C1）。
- 整个过程中系统未重启/掉电，dmesg 无 oops/BUG/panic；测试结束时 uptime 90.79 s（`ram14_identity_before_i2c.txt`、`ram14_final_before_reboot.txt`）。

### 56.3 UX3326 只读结果（标准 I2C1，无任何寄存器值写入）

- 目标地址扫描/读取（工具 SHA256 `540b1302…8b0d25`，`g7615_i2c_tool`，只使用 I2C_RDWR 读）：
  - 首轮地址-only 读：`0x60` ACK；`0x54` 也打印过 ACK。
  - 后续定向复核：`0x60` 每次 ACK；`0x54` 再次地址-only 无 ACK，且 `read 0x54 reg0x00` 返回 `-6 (ENXIO)`。**0x54 客户端暂记为不稳定/未确认**，不作为成功依据。
  - 宽范围 `scan 0x08..0x77` 在 0x0a 等不存在地址后出现大量 `-110 (ETIMEDOUT)`；但定向 0x60 读仍 `rc=0`，系统与 pinmux 未受影响。后续不要以宽扫描作为判定，优先定向读。
- `read 0x60 reg 0x00 len16`（一次事务）`rc=0`：`00 80 00 00 00 00 00 00 00 00 00 00 00 00 00 00`。
- 按 vendor `UX3326.ko` 的 `func_read_regs` 协议：首字节 0xC0（即 7-bit 地址 0x60<<1）时，合法寄存器范围为 0x00–0x37，且 `reg + len <= 0x38`。据此只读完整 56 字节（`dump 0x60 0x00 0x27` + `read 0x60 0x28 len16`）：
  ```text
  00: 00 80 00 00 00 00 00 00 00 00 00 00 00 00 00 00
  10: 00 00 01 f7 9a 08 40 48 22 60 8c 7f 7f 00 00 00
  20: 00 00 00 10 00 00 00 00 00 00 00 01 00 7f 4c c0
  30: 89 00 00 00 00 00 00 00
  ```
  - 0x28–0x37 的 16 字节为 `00 00 00 01 00 7f 4c c0 89 00 00 00 00 00 00 00`；0x38–0x3f 越界读到 `ff`，符合 vendor 有效范围上限 0x37。
  - 该 56 字节结构与全 0/全 FF 明显不同，且与 vendor `UX3326.ko` 的 0x60 读协议一致；**证明 I2C1 物理总线、pinmux0、时钟/复位和 UX3326 从设备均可通信**。目前仅完成寄存器读取，尚未解码 DDM/温度/校准字段，也未写任何 UX3326 配置或激光控制。
- 合并寄存器表保存于 `logs/ram14-20261227/ux3326_regs_0x00_0x37.txt`；原始输出见 `ram14_i2c1_probe_output.txt`、`ram14_i2c1_read_more_output.txt`、`ram14_read16_0x60.txt`、`ram14_read24_0x28.txt`。

### 56.4 收尾与当前结论

- RAM 系统执行 `sync; reboot` 后约 35 s 官方系统恢复：`r0-b3bbdd6`/`7.3.10`、root 为 overlayfs、uptime 28.29 s；`/dev/i2c-1`、`/dev/spidev1.0`、`/proc/g7615_gpio_probe`、`/proc/g7615_pinctrl_probe` 及全部 `/tmp` 实验文件均消失，`lsmod` 无 g7615/i2c 残留（`official_after_reboot.txt`）。
- Flash 未改动：恢复页 `zero_boot_writes=true`、`boot-ram` 返回 `0 flash writes`，官方启动后恢复常规分区与 overlayfs。未启用 FPGA OLT `txen`、未使能激光、未执行任何 UX3326 寄存器写；G1610 仍未接入，O5/OMCI 未验证。
- **阶段结论（2026-12-27 18:31）**：此前 §54 的“UX3326 被 p0-9/p0-10 核心 PWM 复用封死”阻塞不成立（至少对 G7615 V1 VID59 板级配置不成立）。原厂正常启动把 p0-9/p0-10 固定为 I2C1 mux0，PWM 仅在人工 `pwm` 命令下才选择 mux1；RAM ZWRT 只需在 DTB 启用已有 `i2c1@14f04000` 且不加 `pinctrl-0`，即可在不触碰 pinmux/PWM 的情况下访问 UX3326 0x60。
- 下一步（仍先只读）：解码 `UX3326.ko` ioctl/配置语义与 0x00–0x37 寄存器字段，确认校准/DDM/温度与激光安全前提；核对 `0x54` 客户端稳定性；随后再考虑 FPGA mini-OLT 寄存器初始化、下行光链路与 O5/OMCI/G1610 注册。任何 UX3326 配置写入或 `txen`/激光使能须另行设计可回滚 RAM-only 步骤并记录前后寄存器。

## 57. 真正机校准 blob 从原厂 `parameter tags` JFFS2 中解出（离线，CRC 通过）

> 数据来源仅本地只读原厂备份 `g7615-backup-20261227/raw/mtd3_parameter_tags.bin`；派生文件写入 `extracted/calibration/`，未改备份、未操作设备。脚本 `scripts/extract_ux3326_cal.py`。

- vendor rootfs 的 `extracted/rootfs1/etc/BOB_UX3326.bin`（1344 B）**不是本机真实校准**：stored CRC `0xa857d32f` 与计算值 `0x77c64a53` 不符，静态块为通用模板 `02 0e 57 ff 00 00 41 00 20 00 ...`，且 DDM 斜率是通用值 `txp_slope=5.591`。
- 逐 JFFS2 节点解析 `mtd3_parameter_tags.bin`（2 MiB）后定位：
  - `bob_ux3326.bin` dirent @ `0x1201ac` 附近，ino=2，version=4；
  - inode 数据节点 @ `0x12046c`，zlib（compr=6，csize=484）解压为 **1344 B**；JFFS2 header/node CRC 均通过，文件末尾 IEEE CRC32 **0xbf8ebd1d** 自校验通过。
- 派生文件 `extracted/calibration/bob_ux3326_real.bin`，SHA256 `9d464d9f067f0641b28824150adf2b7c0874570b0374eeb29e1afff0e3497e97`。
- 真实静态块 0x00..0x27：
  ```text
  02 0e 57 7b 00 00 44 03 26 01 00 00 20 1f 40 01
  00 00 04 a7 b2 88 40 48 00 f8 84 7c 3e 00 8b 01
  00 00 16 00 00 00 00 55
  ```
- 关键系数：bias slope/off=`1.278/0`，temp=`1.906392536/-28981.266`，volt=`0.917/168`，**txp slope/off=`6.448/0`**（本机实际，不是通用 5.591）。LUT flags `0x538..0x53b = 00 01 00 01`：bias/APC 表未启用，**modulation 与 APD 温度表启用**；两者均通过上游 `ux3326_lut_ok()` 的安全范围/跳变检查。当前温度（约 33 °C）对应 LUT 索引 36：modulation entry=273（静态固定值 275）、APD entry=556（静态固定值 557）。
- 另在 `mtd5_usercfg.bin` 的 JFFS2 副本中找到相同 blob 两次（ino=4，节点 `0x6201a8`/`0x649240`，SHA256 相同），可交叉印证。

## 58. RAM15 实机：真实校准 DDM、分阶段 UX3326 初始化成功且未误开激光（2026-12-27 18:40–18:46）

> 本轮复用 RAM14 `f7005c59…339f8d` initramfs，RAM-only；先只读三次，再用 CRC 通过的真实 blob 做两阶段写入。原始日志全部在 `logs/ram15-20261227/`，官方系统之后已恢复。

### 58.1 启动、FPGA DONE 与只读 DDM

- 官方系统加载 `g7615_warm_recovery.ko` 并重启；`http://192.168.113.1/status` 显示 `warm_force_httpd`、`zero_boot_writes=true`、`active_slot=A`；上传 RAM14 initramfs 返回 SHA256 `f7005c59…339f8d`、`bundle_valid=true`，`POST /boot-ram` 返回 `0 flash writes`。
- RAM 系统内 `/dev/i2c-1` = `14f04000.i2c` 100 kHz；`insmod /tmp/g7615_gpio_probe.ko experiment_done=1` 与 `/tmp/g7615_bitbang_loader.ko do_load=1` 返回 0，dmesg `DONEbit12=1`（`bank1 DATA=7690`）。pinctrl word0 全程 `1e00c8e7`。
- 新只读工具 `probe/g7615_ux3326_diag.c` → 静态 AArch64 ELF，SHA256 `8af22f807db2bd4bcf19178c48c546025277d59881ba959d943d5e6bf2b3007a`：只调用 I2C_RDWR 读 0x00..0x37，校验 blob CRC、比较静态块并解码 DDM。输出开头两次：`00: 00 80 00 00 …`（寄存器默认值），DDM：
  - `0x2e..0x2f = 0x4cc0 / 0x4d00` → **33.108 / 33.584 °C**（温度动态、合理）；
  - `0x30..0x31 = 0x8900` → **3.2329 V**；
  - `0x32..0x35 = 0` → **Bias 0 mA，TX Power −40 dBm**（激光未偏置）；
  - `0x54` 再次一次性探测返回 `-6 ENXIO`；不宽扫、不再重试。
- 此时静态块与真实校准差 26 字节，其中 `0x08=0x00,0x09=0x00`；说明芯片已应答且 DC-DC/温度传感器在工作，但尚未写入校准与 APC 配置。

### 58.2 分阶段静态写入及回读

- 新工具 `probe/g7615_ux3326_init_stage.c` → 静态 ELF，SHA256 `07e6ccbe10408fe4d137b1988078371b777f0deca083fef8e66f9adee918a91e`。安全设计：
  1. 要求校准 CRC 通过、`0x08/0x09` 仍为电源默认 0、起始温压正常，否则不写；
  2. **Stage A**：仅写除 `0x08/0x09` 外的静态差异字节（1 ms/字节，逐字节回读），2 s 内 10 次 DDM 监测；若出现 bias>1 mA 或 txp>-35 dBm 立即整套回滚；
  3. **Stage B**：仅在 A 稳定后写真实 APC 对 `0x08=0x26, 0x09=0x01`，5 s 内 20 次 DDM 监测，任何异常先恢复 0x08/0x09 再恢复原静态块。
- 实机结果（`ux3326_init_stage_output.txt`）：
  - Stage A 写入 24 个差异字节（0x00/01/02/03/06/07/0c/0d/0e/0f/12..15/18..1c/1e/1f/22/23/27），全部 `rc=0` 且回读一致；10 次 DDM 全程 temp 33.584 °C、VCC 3.2329–3.2446 V、**bias 0.000、txp −40.000 dBm**。
  - Stage B 写 `0x08 00→26`、`0x09 00→01`，回读一致；20×250 ms 全程 temp 33.584 °C、VCC 3.2329–3.2446 V、**bias 0.000、txp −40.000 dBm**。最终 0x00..0x27 与真实校准逐字节一致，`FINAL_STATIC_INIT_OK`。
  - 结论：真实厂商静态初始化已经完成，且 **FPGA `dtx_tx_cfg.txen` 未使能时，仅写 UX3326 校准/APC 字节不会误建立偏置或出光**；激光使能还需要 FPGA 侧发射路径/光控配合。
- 初始化后只读复核 `ux3326_post_init_diag.txt`：`diff_count=0`，`0x08=0x26/0x09=0x01`，`0x54` 仍 ENXIO，温压/偏置不变。随后为 xpondrv 实验未再执行温度 LUT 写，系统一直保持静态值。

## 59. 原厂 ARM32 `xpondrvARM32.bin` 在 ZWRT RAM 中实跑：兼容层、干跑与实际 TX 拉起（2026-12-27 18:47–18:59）

> 重要成果：本地提取的原厂 rootfs 中 `xpondrvARM32.bin` 是**未 strip、带完整 miniolt SDK 符号与源码路径的 ARM32 程序**（6,947,896 B，`/zte/PON_D_elephants/miniolt/src/...`，含 `OltMac_ZTE_*`、DBA/PLOAM/OMCI/测距状态机）。ZWRT 内核配置 `CONFIG_COMPAT=y`、`CONFIG_COMPAT_BINFMT_ELF=y`，因此可在 RAM 系统直接跑原厂 ARM32 用户态程序。

### 59.1 `/dev/peripheral` 兼容层与 32 位运行环境

- 原厂 `miniolt_reg_read/write`（`xpondrv` 内 @0x2559c/0x2563c）调用 `do_ioctl` 打开 `/dev/peripheral`，使用：
  - `ioctl 0x35`：16 B 请求，byte2/3=地址高7位+低8位，结果 u32 放 byte12..15；
  - `ioctl 0x36`：16 B 请求，byte2/3=0x80|地址高7位+低8位，byte4..7=大端值；
  - 另 `ioctl 0x17/0x18` 为类 SFP EEPROM 的 I2C 读/写：byte0=地址（0x50/0x51）、byte1=寄存器、byte2=长度、byte3..=数据。
- 新内核模块 `live/peripheral_compat/g7615_peripheral_compat.ko`（源码同目录）通过导出符号 `spi_bus_type`/`bus_for_each_dev` 找到 `spi1.0`（14f05000 SSP0），以内核 `spi_sync` 实现 0x35/0x36 的 7B full-duplex 帧，**1 MHz mode0**，`allow_writes` 可为 0（仅接收写请求并记录、不发 SPI）或 1（实际写），`trace_limit` 控制 kmsg 追踪条数；其他 ioctl 返回 `-ENOSYS` 并记录。
- 实机验证（`peripheral_compat_test.txt`）：模块加载于 `spi1.0 mode=0x0 max=1000000 Hz`，`ioctl 0x35` 读 raw0x0000 = `0x20230703`，`ioctl 0x36` 写回同值成功；pinctrl/UX3326 状态不受影响。
- 32 位运行环境：从原厂提取的 `ld-2.26.so`（改名 `ld-linux.so.3`）、`libc/libm/libpthread/libdl/librt`、`libctsgw.so`、`libgcc_s.so.1` 上传到 RAM `/tmp/arm32/lib`，`xpondrvARM32.bin` 上传为 `/tmp/arm32/xpondrv`；`ld-linux.so.3 --library-path ... --list` 全部依赖解析成功。
- 源码级启动链（`logs/xpondrv/xpondrv_main_init.disasm.txt`、`xpon_drv_init.disasm.txt`、`soc_init.disasm.txt`）：`main` → `fpp_sdk_init`/`Drv_plat_api_init` → `xpon_drv_init` → `Drv_PonModeInit`/`xpondrv_soc_init` → `fpp_drv_init` 或 `xpp_drv_init` → `OMCI_Initiate`/`msg_onu2olt_init`/`startMonitorSh`，随后主循环。`xpondrv` 自带 `do_ioctl` 与 miniolt 寄存器栈，不依赖 `libminiolt.so`，只需 `libctsgw.so`。

### 59.2 干跑（allow_writes=0）结果

- 在 RAM15 中启动 `xpondrv` 8 s（`xpondrv_dryrun.log`、`periph_dry_full.log`，3275 条 kmsg）：
  - 它确实经 `/dev/peripheral` 发起大量操作，包括 URSM/PUB 间接 RAM 清表（raw0x2005/0x2007，命令 `0x01100xxx`，地址 0x29d..0x7ff）、PONMAC/DBA 初始化写序列（`0x4ac8/4ac9/4ac0/4ac1/4ac3/4ac7/4acc/4ad2/4ad4/4aca`、`0x4400=0x35→0x07→0x05→0x04`、`0x4413`、`0x44a0..0x44a3` PLOAMd 数据等）、`0x4a05/4a07/4a08` DBA 间接表写入；
  - 之后卡在 raw `0x4242` 写入 walking-one、raw `0x4246` 写 0 的循环（每轮约 1 s，重复多轮），说明写入被干跑丢弃后其自检/初始化不能完成；
  - 没有实际写 SPI，因此 UX3326 一直保持静态初始化后的 bias=0，pinctrl/PWM 未受影响。
- 这些写序列是原厂驱动真实针对本机 external FPGA/SSP0 的初始化线索，特别纠正了此前“FPP 表只对应 ZX279201”推断：`xpondrv` 正是 G7615 V1 原始 miniolt 控制栈，`fpp_regdb` 中 raw 地址就是本机 mini-OLT 的有效语义地址（部分 0x4242/0x4246 的行为仍待解释）。

### 59.3 实际写入运行与 TX 拉起（已立即 reboot 收尾）

- 将兼容层切到 `allow_writes=1 trace_limit=1024`，独立 UX3326 DDM 采样循环（初始采样成功；由于 busybox `sleep 0.5` 不支持，第一轮循环采样密集，第二轮改为整数秒）同时运行原厂 `xpondrv`：
  - 第二轮开始前读到**上一轮遗留发射状态**：`temp 36.444 °C、VCC 3.2329 V、bias 24.210 mA、txp +3.638 dBm`；说明上一轮 `xpondrv` 在 8 s 末已经通过 FPGA 把 TX/激光拉起，而 kill 后 FPGA 寄存器仍保持发射。随即第二轮运行中偏置先掉回 0、后又回到约 24 mA、txp +3.6 dBm（t=5..12 秒稳定），证明这个发射状态由原厂 `xpondrv` 的初始化时序主动建立，不是静态初始化误开。
  - `periph_live_full.log`（512 条上限后的 1029 行）显示：真实写入后 URSM 间接表清表不再卡死，`RD raw=0x4206 -> 1` 正常完成；随后 xpondrv 进行 DDR/PONMAC 初始化，并在 6 s 后尝试 `ioctl 0x17` 读取 `0x50/0x51` SFP EEPROM（字节 `50 0c 01`、`50 00 80`、`51 00 80`），因兼容层暂未实现 I2C 返回 `-ENOSYS`。
  - 日志证据：`xpondrv_live_test_output2.txt` 的 `PRE_XPONDRV_DDM` 与 `DDM_MONITOR`；`periph_live_only.log`/`periph_live_full.log` 的写序列和 `unsupported ioctl 0x17` 请求字节。
- **安全收尾**：发现遗留发射后，立即对 RAM 系统执行 `sync; reboot`，没有继续让激光保持；约 35 s 后官方 ZWRT 恢复在线（`official_after_reboot.txt`：`r0-b3bbdd6`、7.3.10、uptime 31 s、无 `/dev/i2c-1`/`/dev/spidev1.0`/GPIO/模块痕迹）。RAM 系统与 FPGA bitstream 均已随重启丢失，官方系统无任何 RAM 模块；Flash 仍未改。G1610 尚未接入，未验证 O5/OMCI/业务转发。
- 重要安全经验：`xpondrv` 被 kill 后不会自动清 TX；后续实验必须先部署独立 FPGA `txoff` 工具或兼容层发射租约/看门狗，并在运行结束 100–200 ms 内强制写回 `0x4400=0x05` 并确认 bias=0；绝不再无保护地直接运行后只 kill 进程。
- 当前最大进展：**真实下行激光已经被原厂栈拉亮过（bias≈24 mA、TX≈+3.6 dBm）且 UX3326 真实温压/DDM 可读**；下一步是补齐 0x17/0x18 EEPROM I2C 兼容层（先 i2c-0 只读/可回滚）、记录原厂完整非批量写序列，并解析 xpondrv 的 IPC/CLI（或将其初始化序列移植到自研精简 daemon）以在受控状态下让 G1610 完成 O5 注册。

## 60. RAM16 实机：G1610 注册/O5/OMCC READY 成功，但缺少 `mini-olt` 导致 OMCI 发送失败并在约 27 s 周期去激活（2026-12-27 18:59–19:57）

> 本轮仍为 RAM-only、未写 Flash。最终清理时已停止 `xpondrv`、PTY 与所有 TX 心跳，执行 `g7615_fpga_txoff` 写 raw `0x4400=0x05`，并用 `g7615_ux3326_diag` 复核 UX3326 DDM：bias `0.000 mA`、txp `−40.000 dBm`、VCC 3.2446 V、temp 34.537 °C。证据目录 `logs/ram16-20261227/`。

### 60.1 G1610 真实注册与 O5/OMCC 里程碑

- 在 RAM16（`ram14_i2c1_initramfs.itb`，FPGA bitstream DONE=1，UX3326 真实校准已初始化，`g7615_peripheral_compat.ko` 允许写）中，用 `g7615_pty_run` 以伪终端启动原厂 ARM32 `xpondrvARM32.bin`，修复了 stdout 重定向时的全缓冲问题，`run_pty3.log` 逐行实时刷新。
- 用 `g7615_fpga_ploamd_deactivate` 对 G1610 发送一次 GPON `Deactivate_ONU-ID` 后，G1610 重新广播 Serial_Number_ONU。OLT 侧在 `xpondrv` 启动后约 38 s 发现 SN，并完成：
  - `OLT DISCOVER SN`：`ZTEG-0x1ba611d2`，对应 G1610 设备 SN `ZTEGd211a61b`；
  - `MUX ACTIVE ONU`、`RANGING COMPLETE OK! EqD=265384/265386`、`ACTIVE success`；
  - `PASSWORD REPORT OK:123456...`（默认密码）、`OMCI PORT COMPLETE OK` ×2；
  - `ADD TCONT Alloc=1`（type0 fix 88000）、`ADD TCONT Alloc=256`（type4 fix100000/ass2000000/max153750000）；
  - `REPORT OMCC READY------:NORMAL REPORT!`；
  - ONU 表：ONU-ID 1、SN `ZTEGd211a61b`、ActiveFlag=1、targetState=2、EqD≈265384、GEM table 至少含 GemportId=256。
- G1610 网页实时状态：`LosInfo=0`，Rx ≈ −15.7 dBm，Tx ≈ 2.3–2.6 dBm，bias≈12–13 mA，Temp 43–45 °C；WAN 页面显示 OMCI 下发了 `1_TR069_R_VID_180`（DHCP，NAT 关，连接中）、`2_INTERNET_B_VID_0`（Bridge）、`3_IPTV_B_VID_4001`（Bridge），LAN1 1Gbps 已连接 192.168.0.1。

### 60.2 27 秒周期 Deactivate 的根因（已闭环）

- 干净实例的事件日志（`pty3_report_events.txt`、`pty3_events_query.txt`、`cycle_analysis_events20.txt`）显示：每次 OMCC READY 后约 **26.97–27.0 s** 出现 `MUX DEACTIVE ONU ... task name:TxRxReq` 和 `deactive success!`，随后 G1610 重新广播 SN 并再次注册。该周期与 TX 租约无关（当时两组 300 s 心跳正常、无安全租约超时）。
- 通过 `minioltdebug` 调用 xpondrv 的 OMCI 调试函数（输出实际进入 PTY 日志，而不是 minioltdebug 的 stdout；见 `pty3_full_now.log`）得到直接证据：
  - `OmciDebug_PrintTxRxProcInfo 0 0 1` 输出：`[online,mibuploadSucc,work,almSyncSucc,mibResetSucc]=[1,0,0,0,0]`，`[mibreset,mibupload,delivercfg,almSync]=[1,0,0,0]`；
  - `OmciDebug_ShowApiLog` 显示每轮在 `taskId(0x15)` 中 `DebugFunc_MuxIoCtrlErr ... ret(0xb)` 与 `Sub_OmciSendReq...fail ret(0xb)`，涉及 meClassId(65326/257/2) 等；
  - 随后在 `taskId(0x16)` 中 `ResetRspTimeout_final ... meClassId(2) ... ret(0x30035)`，约 27 s 后调用 `OmciDeactiveOnt`。
- 调用链静态还原（`logs/xpondrv/omci_muxioctl.disasm.txt`、`xpondrv_mux_io_ctrl.disasm.txt`、`drv_send_cpu_pkt.disasm.txt`、`xpdrv_send_cpu_pkt.disasm.txt`、`fpp_construct_omci.disasm.txt`、`send_cpu_pkt.disasm.txt`）：
  - `Sub_OmciSendReq` → `sendReqMsg_NeedAck` → `OmciDirect_TxOmciMsg` → `OmciMuxIoCtrl(cmd=3, subcmd=0x321)` → `xpondrv_Mux_IoCtrl` → 表项3 `gponMacIfOnuFuncMgmt` → `directSendOmciFrame` → `OltMac_ZTE_SendOmciPacket` → `xpdrv_IOCtrl(type0,0x55)` → `xpdrv_SendCpuPkt` → `Drv_SendCpuPkt` → `FPP_Drv_SendCpuPktAdapter` → `FPP_Construct_Send_Omci_Packet` → `xpondrv_cpu_pkt_send` → `xpondrv_send_frame` → `sendCpuPkt` → `sendto(fd, buf, len, 0, &stLocal, 0x14)` 返回 ≤0 → 上层统一折成错误 0xb（`xpondrv_cpu_pkt_send` 在结果 ≤0 时打印 `mac_dbg_print` 并返回 11；`FPP_Construct_Send_Omci_Packet` 返回该错误）；OMCI 请求未成功发出，因此 MIB reset 响应超时并去激活。
- `sendCpuPkt` 使用全局 `fd`（`0x550650`）和 `stLocal`（`0x97a420`）：静态扫描 xrefs 显示二者只在 `create_mini_olt_net_dev` 中初始化；`sendto` 前要求 `sendCpuPkt`、`fd`、`stLocal` 已由该函数设置。实机读取 `xpondrv` 进程内存得到：`fd=4`，`stLocal` 的 20 字节全为 0（`logs/ram16-20261227/xp_mem_fd_sockaddr2.txt`）；同时 socket inode 映射显示 fd3 是 `/var/tmp/0X0000180Aplugin` 的 AF_UNIX DGRAM，fd4 是 `127.0.0.1:34567` 的 UDP socket（`socket_inode_map2.txt`）。
- 函数语义：`create_mini_olt_net_dev` 创建 `AF_PACKET, SOCK_RAW, htons(ETH_P_ALL)` socket，读取 `g_szIfName`（"mini-olt"）用 `ioctl(SIOCGIFINDEX, 0x8933)` 取 ifindex，填充 `sockaddr_ll`（family=AF_PACKET、protocol=htons(ETH_P_ALL)、ifindex）并 `bind` 到该 netdev，成功后才保留 fd/stLocal。当前系统没有 `mini-olt` netdev，所以 ioctl 失败、函数提前退出、fd 被关闭后复用为其他 socket、stLocal 保持全零，导致每次 `sendto` 失败。
- `DRV_CreateCpuPktRecvTask` 在 `create_mini_olt_net_dev` 失败后仍会继续创建 CPU 包接收任务，但 OMCI/CPU 包发送与接收均缺少 `mini-olt` 通道；这精确解释了 G1610 能 O5、OMCC READY 成功但约 27 s 后被 TxRxReq 超时去激活的周期。

### 60.3 当前 ZWRT 7.3 内核为何没有 `mini-olt`，以及原厂正确实现所在

- 运行中 RAM 内核 `/sys/class/net` 只有 `lo/lan1-4/pon/phy0-ap0/phy1-ap0/br-lan`；`lan1` 绑定 `zx279133-eth`/模块 `npu`，`lan2-4` 由 `zx279133_ge`，`pon` 由 `npu_pon`。`npu` 模块参数 `companion_miniolt_netdev=N`。
- WSL 7.3 内核树 `drivers/net/ethernet/zte/zx279133-netdev.c` 虽含 mini-olt companion 注册与 `0x0701` 路径，但注册条件为 `!eth->is_zx279132 && eth->multi_port_mode && ...`；本机 ethernet DTB 节点 compatible 含 `zte,zx279132-nppt`，`eth->is_zx279132=true`，且设备树无 `zte,companion-miniolt`。所以该路径明确不适用于本机 ZX279132 外部 FPGA 方案；该 companion miniolt 是为 ZX279133 + ZX201 方案准备的。
- 原厂 4.19.136 的正确实现位于 `plat_132.ko`：`cpu_net_register(...,"mini-olt")` 注册 netdev，xmit 经 `cpu_net_tx` → `cpu_net_miniolt_omci_tx`（从 NPPT/IDM TX ring 取 descriptor，TX word 0x18=0x08070000，队列 7 等）；RX 由 `cpu_net_rx`/`idm_net_rx` 分流；`plat_132` 同时负责 XMAC/RGMII 初始化、PON/NPPT 基址与中断。`netdriver.ko` 还负责 `eth%d`/`br0`、OMCI/OAM 消息与 `PORT2MINIOLT` GEM 映射（`find_miniolt_gemport` 等）。
- 原厂启动链（静态）：`/init` → busybox init → `etc/init.d/rcS` → `rcS.d/S43BSPDriver`（`fpga_download.ko` + `bspdriver.ko`，最后 `rmmod fpga_download`）→ `S99modules`（按序 `ux3326_proc`、`UX3326.ko`、`peripheral.ko`、`rlt8226b.ko`、`tagparam_mod.ko`、`cpu_ctrl.ko`、`plat_132.ko`、`np.ko`、`zx_ponreg.ko`、`netdriver.ko`、`optical.ko`、上游 PON 模块、`switch.ko`，并 `ifconfig sw up`、`ifconfig mini-olt promisc/up`、`ifconfig idm up`）→ `pc &` → `cspd` → `ctsgw_proxyd` → `xpondrvARM32.bin`；`ctsgw_proxyd` 内含 `miniolt start fail, 5s try` 与 `xpondrvARM32.bin` 字符串。`/bin/pc` 负责启动/监控 `cspd`。
- 原厂 `fpga_download.ko` 已还原（FINDINGS §4）：`zte_get_fpga_type()` type2→`fpga_firmware_zg.bin`、type3→`fpga_firmware_zg_5.bin`、其他→`fpga_firmware.bin`；`xlinx2ZG5=1` 强制 zg_5；正常路径经 SPI `spi1.0` 发送（`SendDataByGpio` 名称是历史命名，仅 `debugsw=1` 走 GPIO 调试分支）。本机在 ZWRT 上已实证正确位流是 `fpga_firmware_zg.bin`（3,789,476 B，SHA256 `fcf018af…4ac114d1`），故 RAM 镜像内会把三份位流统一替换为该 zg 内容，避免 type 选择错误。

### 60.4 下一步路线：先做原厂 4.19 内核 RAM-only 基线，再决定 ZWRT 移植

- 目标仍是 ZWRT 下行 FTTR 适配，但当前 ZWRT 7.3 npu 驱动没有 ZX279132 外部 FPGA 的 mini-olt/IDM 数据面，继续只调 xpondrv 无法消除 27 s 周期。原厂 4.19.136 内核已从本机备份解密并符号化（`extracted/vendor_kernel1_A53_Image`、`extracted/vendor_kernel1_A53_symbolized.elf`），原厂 DTB、`kmodule`、`rootfs1` 都齐备。
- Syzygy U-Boot（M6.19-OPEN）`/boot-ram` 开源实现（`g7615-re/ref/syzygy_ref/.../g7615_boot.c`）支持标准 FIT 的 `kernel` + `fdt` + 可选 `ramdisk`：会把 ramdisk 放到 `0x86000000`、写入 `/chosen/linux,initrd-start/end`，ramdisk 上限 32 MiB，支持 `gzip/lzma` 压缩 kernel（不处理 ramdisk 压缩，由内核 initramfs 解压）。完整 `rootfs1` 的 cpio+gzip 约 32.58 MiB（太贴近上限），cpio+xz 约 24.68 MiB；将改用 gzip 并裁剪无用大文件/模块，确保 <32 MiB。
- 拟构建 RAM-only 厂商基线镜像：vendor 4.19.136 A53 Image + vendor fdt@132SC（vendor FIT 默认配置 conf@132SC）+ 修改后的 vendor rootfs initramfs（gzip cpio）。安全与可控点：
  1. 在 DTB 中禁用 NAND/SPIFC 控制器，确保内核不探测/不写 Flash；修改 vendor 启动脚本，删除 `S01userconfig` 中 mtd5/6/11 擦写与 `S02wlan` 的 mtd4 挂载，并跳过 rcS 末尾非 334 地区关闭 rgmii clk 的 `devmem2` 写（0x10e10048 等），保留 RGMII 数据通路。
  2. 用重新打包的 `kmodule.img`（三份 FPGA 位流均替换为 `fpga_firmware_zg.bin`；剔除 `mt7916.ko` 等本实验不需要的大模块）或直接 `/kmodule` 目录；保留 vendor `S43BSPDriver`（强制正确位流、加载 bspdriver）与 `S99modules` 模块顺序。
  3. 把 rootfs 中 `/bin/xpondrvARM32.bin` 暂改名为 `.hold`，让 `cspd→ctsgw_proxyd` 正常拉起但反复报 `miniolt start fail`、不自动开激光；同时通过自定义 `/init`/inittab 运行 vendor `rcS` 并启动静态 ARM64 TCP shell agent（0.0.0.0:4444）与可选 telnetd，先确认网络/模块/mini-olt/DDM 一切正常，再从 shell 恢复 xpondrv 文件名，让 ctsgw 自动启动 xpondrv 并拉起下行光。可设置长时间 watchdog，连接后立即解除。
  4. 如果原厂内核基线能让 G1610 稳定 O5 并转发业务，就以此作为硬件/协议 oracle；再决定在 ZWRT 上复用/移植 `plat_132` 的 NPPT/XMAC/mini-olt 数据面，或采用替代方案。若原厂内核 RAM 启动不成功，则回到 ZWRT 侧实现最小 mini-olt 兼容层。
- 当前状态：RAM16 已安全停在 TX-off、xpondrv 已停；下方继续完成 vendor RAM 镜像构建、warm recovery 上传和实机测试。

## 61. Vendor 4.19.136 内核 RAM 启动路线证伪：未启用 initramfs，外部 ramdisk 不会执行（2026-12-27 20:00–20:30）

> 结论：**vendor 4.19 内核 + 外部 initramfs 不可行**，不再作为主线；后续回到 ZWRT 7.3 原生 NPPT/XMAC 数据面实现 `mini-olt`。本轮未写 Flash，设备最后停在无响应的 vendor RAM v2 镜像中，需对 G7615 主光猫断电重启恢复官方 ZWRT。

### 61.1 两次实机构建与启动结果

- v1：`scripts/ram_vendor_build.sh` 生成 `build/vendor-ram/vendor_ram_test.itb`（SHA256 `a1109bb0…5970f8`，32,999,084 B）。经 warm recovery 上传返回 `bundle_valid:true, kind:FIT, mode:ram-only`，`/boot-ram` 返回 `kernel_gz:11460616, dtb:33164`；主机切到 `192.168.1.246/24` 后，192.168.1.1–40 的 4444/23/80 均无响应，Ping 192.168.1.1 失败。
- v2：`scripts/ram_vendor_build_v2.sh` 增加 `/ram_agent` 最先启动、独立 `/ram_modules.sh` 加载模块、`/ram_ip_setup.sh` 每 2 秒扫描并给所有 ARPHRD_ETHER netdev 分配 192.168.1.10 起的独立地址（日志 `logs/vendor-ram-20261227/`）。FIT SHA256 `cb52ca19…92b9b`，33,000,712 B；再次 `bundle_valid:true`、`/boot-ram` 成功，但 110 秒内 192.168.1.1–40 仍无 4444 agent，且 192.168.113.1 恢复页消失。
- 期间 UAC 提权把主机“以太网”（I225-V，ifIndex 12）设为静态 192.168.1.246/24 成功；链路 Up/2.5Gbps Connected，排除主机网卡/地址问题。

### 61.2 决定性证据：原厂内核未编译 initramfs/ramdisk 支持

- 从 `extracted/vendor_kernel1_A53_Image` 偏移 `IKCFG_ST=7575544`、`IKCFG_ED=7598780` 成功解出内嵌 config，保存为 `logs/vendor_kernel1_ikconfig.txt`（102,721 B）。
- 关键配置：
  - `# CONFIG_BLK_DEV_INITRD is not set`
  - `# CONFIG_BLK_DEV_RAM is not set`
  - `# CONFIG_MTD_PHRAM is not set`
  - `# CONFIG_MTD_BLOCK is not set`、`CONFIG_MTD_BLOCK_RO=y`
  - `CONFIG_MTD_RAM=y`、`CONFIG_MTD_PHYSMAP_OF=y`、`CONFIG_MTD_PLATRAM=y`
  - `CONFIG_SQUASHFS=y`、`CONFIG_SQUASHFS_XZ=y`、`CONFIG_UBIFS_FS=y`、`CONFIG_JFFS2_FS=y`、`CONFIG_OVERLAY_FS=y`
  - `CONFIG_USB_STORAGE=m`、`CONFIG_USB_XHCI_HCD=y`、`CONFIG_SCSI=y`、`CONFIG_BLK_DEV_SD=y`、`CONFIG_BLK_DEV_LOOP=y`
  - `CONFIG_DEVTMPFS=y`（`CONFIG_DEVTMPFS_MOUNT` 未开）、`CONFIG_ARM64_RANDOMIZE_BASE=n`、`CONFIG_ARM64_RANDOMIZE_TEXT_OFFSET=n`
- 符号表 `logs/vendor_kernel1_A53_symbols_nm.txt` 中无 `unpack_to_rootfs` / `populate_rootfs` / initramfs 相关函数；raw Image 中也没有 `initramfs`、`initrd`、`BLK_DEV_INITRD` 字串。因此 U-Boot 即使把 ramdisk 放到 0x86000000 并写 `/chosen/linux,initrd-start/end`，该内核也不会解析和执行它，`/sbin/init` 根本不会来自我们的 rootfs。

### 61.3 其他因素与剩余可行性

- 原厂 FIT 的 `kernel@A53` 要求 `load = entry = 0x80080000`；Syzygy `/boot-ram` 固定把外部 FIT 内核解压/放置到 `0x80200000` 并从该地址跳转（`ref/syzygy_ref/uboot-overlay/board/zte/zx279132_g7615/g7615_boot.c` 的 `G7615_KERNEL_LOAD_ADDR=0x80200000`、`zx279132_enter_linux_el2`）。即使 initramfs 可用也需处理入口地址；ZWRT FIT 自身也用 `0x80200000`，但 vendor 内核头 `text_offset=0x80000`、`image_size=0xbff000`，是否能在 0x80200000 自举未验证。
- vendor 内核含 `map_ram_probe`、`physmap_flash_probe` 与 `mtd-ram` 兼容串，理论上可把 RAM 区域映射成只读 MTD 并以 squashfs 作 root，但需要 DT 预留内存、ramdisk 内容改为 squashfs、root=/dev/mtdblock0 与入口地址处理，复杂且偏离 ZWRT 目标；在无 UART 串口日志的情况下盲试成本过高，暂不继续。
- 实验安全：镜像中 `xpondrvARM32.bin` 仅保留为 `.hold`，`S43BSPDriver`/`S01userconfig`/`S02wlan` 已安全化，FPGA 位流统一为已知正常的 `fpga_firmware_zg.bin`；两次 vendor RAM 启动均未自动拉起 TX。

### 61.4 转向：ZWRT 7.3 原生 `mini-olt`/NPPT 适配

- 当前运行目标回到 ZWRT 7.3.10。已知仅缺 `mini-olt` netdev 及其到 NPPT/IDM 队列的收发通路；xpondrv 的控制面、FPGA、UX3326、G1610 O5/OMCC 已在 RAM16 验证。
- ZWRT `zx279133-netdev.c` 已有同名 `mini-olt` 实现，但只服务 `zx201_tagging` 的 ZX279133+ZX201 companion 方案；本机 ZX279132 的 `zx201_tagging=false`，且该实现发送时只接受 TPID `0x0701` 并走 companion 端口。
- 后续需并行确认：ZX279132 外部 FPGA 在 ZWRT npu/NPPT/IDM 中的实际 hw_port 与 TX metadata（原厂 `PORT2MINIOLT` 为 4 或 5、OMCI CPU 队列 QID=7 → `0x08070000`），以及能否在不启用全套 ZX201 tag 逻辑的情况下注册独立 `mini-olt` netdev，仅复用 IDM TX ring 与 RX 分流。

## 62. ZX279132 外部 FPGA mini-OLT 硬件映射定论与 ZWRT 原型补丁（2026-12-27 20:30–20:55）

### 62.1 原厂板级表：G7615 V1.3 的 mini-OLT 是 0-based 端口 4 → NPPT hw_port 5（XMAC0）

- 在 vendor 4.19 内核 `plat_132.ko` 的 `.rodata/.data` 与内核板级表中定位：
  - `bspdriver.ko:roompon_xg_inner_port()` 返回 `current_board->field[0xc0]`，`roompon_xg_user_port()` 返回 `current_board->field[0x98]`；
  - `zx279132` 内核 `zte_gpio_init()` 用 `current_board = zte_boardparam + vid * 0x148`（vid=57）选择板级表项；`zte_boardparam` 基址 `0xffffff8008b20728`，共 60 项；
  - G7615 表项（index 57，`"G7615"/"V1.3"`）端口描述符数组 `[0x98..0xd4)` 首字节为 `[5,1,2,3,4,0]`。因此：
    - `roompon_xg_user_port() == 5`
    - `roompon_xg_inner_port() == 4`
  - 原厂端口号为 0-based，`cpu_net_miniolt_omci_tx` 实测将其 `+1` 后写入 `metadata[0] bits[23:16]`：`PORT2MINIOLT+1 = 5`。对应 NPPT **hw_port 5 = XMAC0**，与 ZWRT 既有注释 “XMAC0 = hw_port 5” 及 ZX279133+ZX201 companion mini-OLT 的 `primary_hw_port=5` 完全一致。
  - ZWRT G7615 实际端口映射（实机启动日志 `issue_344.txt` / `ram14_i2c1_probe_output.txt`）：lan2=HW2/SMAC1、lan3=HW3/SMAC2、lan4=HW4/SMAC3、lan1=XMAC1/HW6/RTL8221B，**HW5/XMAC0 完全空闲**，正好可给外部 FPGA mini-OLT。

### 62.2 原厂描述符与控制面关键编码

- `plat_132.ko` `.data`：`MINIOLT_OMCI_PRIVATE_TPID=0x0701`、`MINIOLT_ETH_PRIVATE_TPID=0x0702`、`def_sw_port=4`、`def_pass_through_port=255`。
- `cpu_net_register(type,name)` 的 type 值：`sw=1`、`pon=0`、`omci/oam=2`、`idm=3`、`mini-olt=4`；`cpu_net_init` 以 `cpu_net_register(4,"mini-olt")` 注册，并在上下文 `+0x878` 保存 `roompon_xg_inner_port()`。
- `cpu_net_miniolt_omci_tx()`：
  - 从全局 OMCI/companion TX ring（上下文 `+0x810`）取 descriptor；
  - `metadata[4]=0x08070000`（QID 7，严格优先级 OMCI 队列）；
  - `metadata[0]` 低 6 位写入 `PORT2MINIOLT+1 = 5`，保留高位 `0x00400000` 控制位，即 `metadata[0]=0x00450000`；
  - `length_flags`、DMA 地址由公共回调填充；不依赖 ZX201 的虚拟 UNI 56/57/58 标签。
- 原厂 `xmac_init()` 以 `xmac_init(4,4)` 调用：`xmac_init_by_work_mode()` 跳转表解析 mode4 → `xmac_2pt5gbase_x_conf`，即 XMAC0 与 XMAC1 都为 **2500BASE-X**；`PORT2MINIOLT==4` 时调用 `xmac_tx_rx_enable(0)` 使能 XMAC0。XMAC1 为 lan1 RTL8221B，XMAC0 为外部 FPGA；对应 XPCS0/Uni-SerDes lane0 与 XPCS1/lane1。

### 62.3 ZWRT DTS 资源现状

- `zx279132-xgpon-onu.dtsi` 将 `&nppt` 的 `phys` 覆盖为只有 `<&uni_serdes 1>`、`phy-names="serdes"`，并把 `xpcs0` 设为 disabled；基础 `zx279132.dtsi` 本来预留了 `zte,lan-pcs-handle = <&xpcs0>` 与 `phys=<&uni_serdes 0>`。
- 原型 DTS 在 `zx279132-zte-g7615.dts` 末尾追加：
  ```dts
  &nppt {
      zte,zx279132-miniolt;
      phys = <&uni_serdes 1>, <&uni_serdes 0>;
      phy-names = "serdes", "lan-serdes";
  };
  &xpcs0 { status = "okay"; };
  ```
- 编译后 DTB 反编译核实：`pcs-handle=<&xpcs1>`、`zte,lan-pcs-handle=<&xpcs0>`、`phys=<0x1b 1 0x1b 0>`、`phy-names="serdes\0lan-serdes"`、`xpcs0=okay`、`zte,zx279132-miniolt` 均存在；DTB 大小 23,005 B。

### 62.4 ZWRT 7.3 原型补丁（工作区 `ref/zwrt73_zte_net/`，备份 `backup/zwrt73-zte-net-before-miniolt/`）

- `zx279133.h`：新增 `zx279132_miniolt / miniolt_hw_started / mini_serdes_powered / xpcs0_runtime_held`、`mini_serdes`、`xpcs0_mdiodev` 与 `zx279133_miniolt_hw_start()` 声明。
- `zx279133-main.c`：解析 `zte,zx279132-miniolt`；获取 `lan-serdes` PHY 与 `zte,lan-pcs-handle` 对应的 XPCS0 MDIO 设备；在 `hardware_prepare()` 末尾调用 `zx279133_miniolt_hw_start()`。
- `zx279133-mac.c`：新增 XMAC0/XPCS0 专用 `2500base-x` 初始化（等比复用 XMAC1 的 XPCS 2500BASE-X quirk、XMAC0 寄存器编程、SOPC ready/send、复位 BIT(10)、XPCS0 runtime PM、lane0 `phy_set_mode_ext/power_on`），并使能 XMAC0 TX/RX；重写后的 `zx279133_spa_install_zx201_tpids()` 在 mini-OLT 场景下对 hw_port 5 安装 0x0701/0x0702/0x0703 TPID selector。
- `zx279133-netdev.c`：`zx279132_miniolt` 时允许注册 `mini-olt`；TX 分支对 mini-olt 使用 `tx_port=5` 且 `metadata[4]=ZX279133_FTTR_OMCI_TX_CTRL (0x08070000)`；carrier 依据 lan1 运行状态开启；`miniolt` 帧最小长度、HW checksum 等保持 ZX279132 限制。
- `zx279133-idm.c`：multi-port RX 中新增 `source_port==5 && TPID==0x0701` 直接投递到 `miniolt_ndev` 的分支。
- `zx279133-np.c`：`zx279132_miniolt` 时把 hw_port 5 视为 present，使 `direct_ports_bringup()` 自动编程 port5 的 SPA/PPU 基础路径。
- 编译验证：
  - `make ARCH=arm64 CROSS_COMPILE=... M=drivers/net/ethernet/zte modules` 成功生成新 `npu.ko`（`logs/miniolt_module_build.log`，大小约 1.06 MB）；
  - `make ... zte/zx279132-zte-g7615.dtb` 成功（`logs/miniolt_dtb_build.log`）；
  - `package/kernel/linux/compile` 成功，新 `npu.ko` 已进入 `packages/.pkgdir/kmod-zte-npu`；但 `package/install` 因 apk 同版本跳过覆盖 rootfs 旧文件，故临时直接把新 `npu.ko` 复制到 `root-zte` 与 `root.orig-zte` 后再跑 `target/linux/install`。
- 待完成：等待 `target/linux/install` 生成新 initramfs `zwrt-zte-zx279132-zte_g7615-initramfs.itb`，随后实机验证 XMAC0/XPCS0 link、`mini-olt` 注册、xpondrv sendto 成功、OMCI MIB reset 不再超时以及 G1610 长期 O5。

### 62.5 剩余实机不确定点

1. 外部 FPGA 位流必须先由 RAM init/兼容模块加载并使 FPGA DONE=1，否则 XMAC0 SerDes lane0 无对端 link，XMAC0 可能停在 SOPC ready timeout；需要把 FPGA 加载步骤纳入下一版 RAM init，或在加载 FPGA 后重新触发 `zx279133_miniolt_hw_start()`。
2. ZWRT 使用的 `mcode_intel.bin` 是否在 ZX279132 上原生把 hw_port 5 的 0x0701 帧 punt 到 CPU RX Q7，仍需实机验证；若未 punt，需要在 PPU 微码/SPA 表进一步挂钩。
3. 目前只处理 0x0701（OMCI）；若 xpondrv 还通过 mini-olt netdev 发 0x0702 帧，需要再确认对应 QID/TPID 路径。

### 62.6 最终 RAM17 镜像构建与嵌入验证（2026-12-27 21:08）

- `npu.ko` 增量编译成功后，初始直接放入 rootfs 的是未裁剪调试版（5,506,504 B，`a778d5ad…c729`）。随后用工具链 `aarch64-openwrt-linux-musl-strip --strip-unneeded` 裁剪为 1,062,832 B，SHA256 `4a9139c57bc68e6d104ec785f068f0c01b94bf197065e2c04decfd91c76c976f`，并同步到 `root-zte`/`root.orig-zte/lib/modules/7.3.10/npu.ko`。
- `target/linux/install` 因 rootfs 被 touch 到 SOURCE_DATE_EPOCH 而误判旧 `initrd.cpio.xz` 为新，首次重建的 ITB 内仍是旧模块。按 `include/kernel-defaults.mk: Kernel/CompileImage/Initramfs` 规则手动重建 `initrd.cpio`（`find . | sort | cpio --reproducible -o -H newc -R 0:0`）并用 `xz -T0 -9 -fz --check=crc32` 压缩后，再次运行 `target/linux/install`，最终 ITB 正确包含新模块。
- 最终产物（全部在 `logs/miniolt-20261227/`）：
  - `ram17_miniolt_initramfs.itb`：24,179,896 B，SHA256 `cdf8e9352aa0d5e94eaba77292933f8e08226f6ebc951c645529436e7af6a1c0`
  - `npu-miniolt.ko`：1,062,832 B，SHA256 `4a9139c57bc68e6d104ec785f068f0c01b94bf197065e2c04decfd91c76c976f`
  - `initrd-miniolt.cpio.xz`：16,571,520 B，SHA256 `da62f743ca2c2514a1478fa997167d30ce2dbe929b6469e8b0d1ce0b55d22bd9`
  - `zx279132-zte-g7615-miniolt.dtb`：23,005 B，SHA256 `87ad869012618ea68bc15fc8c00b6dd161abe20d4b0b146e0b83d74f0eb44c21`
- 用自写 FDT/FIT 提取脚本 `scripts/fdt_extract_prop.py` 直接解析最终 ITB 的 `/images/initrd-1/data` 与 `/images/fdt-1/data`：内嵌 ramdisk 中 `lib/modules/7.3.10/npu.ko` 的 SHA256 为 `4a9139c5…c976f`（与 stripped 产物一致），内嵌 DTB 含 `pcs-handle=<&xpcs1>`、`zte,lan-pcs-handle=<&xpcs0>`、`phys=<&uni_serdes 1>,<&uni_serdes 0>`、`phy-names="serdes","lan-serdes"`、`zte,zx279132-miniolt` 且 `xpcs0=okay`。
- `patches/741-net-zx279133-zx279132-miniolt.patch`（460 行）已生成并通过针对原始源码的 `patch -p1 --dry-run`；并已复制到 WSL `target/linux/zte/patches-7.3/`。
- `logs/miniolt-20261227/README.md` 已写入实机 runbook：warm recovery → 上传/启动 RAM17 → 检查 `mini-olt`/XMAC0 日志 → insmod bitbang loader 完成 FPGA DONE → UX3326 静态初始化 → TX lease/心跳下 PTY 启动 xpondrv → 观察 G1610 O5/OMCC、`sendto`/OMCI 结果。
- 当前设备仍停在无响应的 vendor RAM v2 镜像中（192.168.1.1/113.1 无响应），需用户对 **G7615 主光猫**断电 10–15 秒回官方 ZWRT 后才能部署 RAM17。

## 63. RAM17 实机里程碑：ZX279132 `mini-olt` 打通，G1610 长期 O5、OMCI 稳定且无 27 s 去激活（2026-12-27 21:09–21:35）

> 本轮为 RAM-only（U-Boot `zero_boot_writes=true`、0 flash writes）。证据目录 `logs/miniolt-20261227/`。

### 63.1 部署与启动日志

- 从已恢复的官方 ZWRT `r0-b3bbdd6` 通过 warm recovery 上传并启动 `ram17_miniolt_initramfs.itb`（SHA256 `cdf8e935…6a1c0`）；恢复页返回 `bundle_valid:true, kind:FIT`、`/boot-ram` 返回 `kernel_gz:7583484, dtb:23005`。
- RAM17 启动后驱动日志：
  - `zx279133-uni-serdes 16100000.phy: Uni SerDes lane 1 2500base-x profile ready, status 0xfff77ce1/0x5`
  - `zx279133-uni-serdes 16100000.phy: Uni SerDes lane 0 2500base-x profile ready, status 0xfff7706e/0x11`
  - `zx279133-eth 19000000.ethernet: ZX279132 mini-OLT XMAC0/XPCS0 ready: hw_port 5 link_status=0x00000002`
  - `ZX279132` 的 `link_status=0x2` 表示 bit1（XMAC1/lan1）已 link、bit0（XMAC0/FPGA）尚未 link（FPGA 尚未加载）。
- `/sys/class/net` 出现 `mini-olt`（MTU 1504，随机 MAC `be:f8:8b:03:a7:09`）；`ip link set mini-olt up promisc on` 后状态 `UP,LOWER_UP`、`qdisc mq`、`carrier=1`。

### 63.2 FPGA 位流与 XMAC0/lane0 对端

- 在 RAM 系统上 `insmod /tmp/g7615_gpio_probe.ko experiment_done=1` 与 `insmod /tmp/g7615_bitbang_loader.ko do_load=1`，返回 0；dmesg：
  - `g7615_bitbang: start len=3789476 bank1 DATA=27d0 ...`
  - `g7615_bitbang: done len=3789476 bank1 DATA=3690 (before 27d0) DONEbit12=1 ...`
- FPGA DONE=1 后，`/dev/mem` 未启用无法直接读 NPPT 0x84，但 `mini-olt` 与 xpondrv 的收发已实证链路工作。

### 63.3 G1610 O5 与 OMCI 稳定性（关键结果）

- 加载新编译的 `g7615_peripheral_compat.ko allow_writes=1 trace_limit=0 lease_ms=5000` 与 `g7615_tx_heartbeat`，通过 `/tmp/arm32` 的 ARM32 loader/libs 以 `g7615_pty_run` 启动原厂 `xpondrv`（PTY 日志 `/tmp/arm32/log/run_pty_long.log`）。
- 启动后 15–30 秒内 `mini-olt` 计数增长到 **RX 847 帧 / TX 845 帧**（约 94,864 / 91,260 B），之后保持稳定；`/sys/class/net/mini-olt` 全程 UP。
- `minioltdebug OmciDebug_PrintTxRxProcInfo 0 0 1` 输出：
  - `[OltId,OntId]=[0,1]`
  - `[online,mibuploadSucc,work,almSyncSucc,mibResetSucc]=[1,1,1,0,1]`
  - `highPriMsgList/lowPriMsgList/vrgMsgList count=0`，日志含 `newOntHandler`、`handleMibUploadFinished`、`MibUpload`、`deliverFinished`、`GponNp_SetGemportEncrypt` 等成功记录。
- 该状态在 **>3 分钟**（xpondrv 启动 uptime≈303s，最终确认 uptime≈548s）内保持不变；对 `/tmp/arm32/log/run_pty_long.log` 计数：
  - `DEACTIVE=0`
  - `ResetRsp=0`
  - `MuxIoCtrlErr=0`
  - `sendto=0`
  - 原先每约 27s 必现的 `MUX DEACTIVE ONU ... task name:TxRxReq` 与 `OmciDeactiveOnt` 已消失。
- DDM 实测（TX 开启时）：`temp=35.491 C, vcc=3.2329 V, bias=23.883 mA, txp=3.638 dBm`，证明下行激光真实发光且 G1610 确实经该链路完成 O5/OMCI，而不是空跑状态机。
- 说明：xpondrv 输出仍可见大量 `ioctl failed!`（如 `g7615_peripheral_compat: unsupported ioctl 0x17` 读 SFP EEPROM 返回 `-ENOSYS`），属于兼容层未实现的 EEPROM/SFP 访问噪声，不影响 `mini-olt`、OMCI、O5 与激光控制；后续可补 0x17/0x18 EEPROM 模拟以清理日志。
- 本次心跳/进程管理教训：`ps | grep` 在 PowerShell→SSH 命令字符串中会被拆坏，不能据其空输出判断进程死亡；改用上传脚本/`ps` 在脚本内执行后确认 xpondrv、`g7615_pty_run`、`g7615_tx_heartbeat` 在测试全程均存活。

### 63.4 安全收尾

- 证据采集完成后执行：`killall -9 xpondrv g7615_tx_heartbeat g7615_pty_run`，再 `/tmp/g7615_fpga_txoff /dev/spidev1.0`：
  - `BEFORE=0x00000036 txen=1 pondis_soft=0`
  - `WRITE raw0x4400=0x00000005 rc=0`
  - `readback=0x00000005 txen=0 pondis_soft=1`
- DDM 复核：`bias=0.000 mA`、`txp=-40.000 dBm`，确认收尾后无残留激光。RAM17 系统仍在运行（B 需后续测试可继续，或 `sync; reboot` 回官方 ZWRT）。

### 63.5 当前结论与下一步

- **核心目标已达成**：G7615 V1 在 ZWRT 7.3 原生 `npu` 驱动下通过新增的 ZX279132 `mini-olt`/XMAC0 适配，完成了 G1610 长期 O5、OMCI MIB reset/upload、业务配置下发与 OMCC 稳定；原 27s 去激活根因（缺少 mini-olt）已闭环。
- 尚待完成：**业务数据转发**。当前 `mini-olt` 只验证 0x0701 OMCI 控制面（TX/RX 均 845/847 帧）；数据面（G1610 桥接 LAN 与 G7615 LAN/WAN 之间的 0x0702/未标记以太网帧）还需要：
  1. 确认下游/上游 FPGA 数据帧的 TPID（可能为 0x0702 或裸以太网）以及 PPU 对 hw_port 5 的转发/punt 行为；
  2. 将 `mini-olt`/hw_port 5 与 `br-lan`/lan1 做 L2 桥接或配置 NPPT 硬件桥/流表，处理 0x0702 标签（插入/剥离/映射 GEM）；
  3. 验证 G1610 桥接 LAN 与 G7615 LAN 之间的 ping/吞吐，再扩展到 TR069/INTERNET/IPTV 业务。

### 63.6 收尾状态

- RAM17 实验结果归档后执行 `sync; reboot`；约 31 秒后官方 ZWRT 恢复在线：`r0-b3bbdd6`，`/sys/class/net/mini-olt` 不存在，RAM 临时模块/接口全部消失。
- 最终确认：TX 关闭时 DDM `bias=0.000 mA`、`txp=-40.000 dBm`；G7615 已回到官方 ZWRT，无残留激光/RAM 模块。证据汇总见 `logs/miniolt-20261227/`（含 `ram17_long_test_output.txt`、`omci_query_console.txt`、`run_pty_long.log`、`safe_stop_output.txt`、`official_after_ram17.txt`）。

## 64. RAM18/RAM18b 数据面实机验证：fttr0 软件桥接打通（2026-12-27 22:00–22:05）

- 首次 RAM18（仅替换 rootfs 的 npu.ko）启动约 30 s 后回落官方 ZWRT。排查发现 rootfs 中 `npu-pon.ko`、`fnoffload.ko`、`zx279133-ge.ko` 仍是 00:34 的旧构建，与新增 `struct zx279133_eth` 字段后的新 npu.ko 布局不一致；将四个 zte 模块一并重新构建、strip 并写入 rootfs 后得到 RAM18b。
- RAM18b ITB：`logs/miniolt-20261227/ram18b_miniolt_fttr0_initramfs.itb`，24,180,344 B，SHA256 `c67bfc2315e80331bcb34e872ad7857f70adcb7dbd5b97a107d03eaa9fddb5e9`。配套模块：npu.ko `ffbdfe96…8468da3`（1,066,648 B）、npu-pon.ko `012e75cc…bcf96d`（233,840 B）、fnoffload.ko `7cef19e1…69e783`（147,608 B）、zx279133-ge.ko `b83dfcb8…ba055e`（17,024 B）。
- RAM18b 启动后 `/sys/class/net` 同时出现 `mini-olt`（MTU 1504，MAC …a7:09）与 `fttr0`（MTU 1500，MAC …a7:0a）。FPGA bitbang 成功（DONE=1），UX3326 静态初始化成功（bias=0），加载 peripheral_compat（lease_ms=5000）并启动 heartbeat（900 次）与 xpondrv PTY。
- 约 25 s 后：`mini-olt` TX/RX=422/423 帧，xpondrv 日志 `DEACTIVE|ResetRsp|MuxIoCtrlErr|sendto` 计数为 0，TX 状态 `0x4400=0x36 txen=1 pondis_soft=0`。
- 将 `fttr0` `ip link set fttr0 up` 并 `ip link set fttr0 master br-lan` 后，执行 `ip addr add 192.168.0.2/24 dev br-lan`，从 G7615 ping G1610 LAN 网关 `192.168.0.1`：4 发 4 收，0% 丢包，RTT 0.859/1.026/1.490 ms（min/avg/max）。
- 期间 `fttr0` 计数从 3 包/7 包增长到 148 包/145 包（RX 29,095 B，TX 25,347 B），ARP 表学到 `192.168.0.1 → 40:0e:f3:4c:b9:92 dev br-lan`。`tcpdump -i fttr0` 抓到真实 LAN 侧流量：IPv6 TCP（fe80::8788:… ↔ fe80::b719:…，含 1514 B 大帧）、WS-Discovery 组播（239.255.255.250:3702 / ff02::c:3702）及 192.168.0.10/192.168.1.246 的 mDNS/IGMP/MLD 报文，证明 0x0702+GEM256 双向帧已实际承载用户流量（不仅 ICMP）。
- 结论：固定 GEM256 + 4B 0x0702 标签的软件桥接方案有效；QID4 metadata（0x08040000）与 RX source_port=5 剥离路径均按设计工作。证据：`ram18b_start_output.txt`、`ram18b_status_output.txt`、`ram18b_bridge_test_output.txt`。

## 65. 持久化可分享固件：g7615-miniolt 1.0 构建、刷写与冷启动验证（2026-12-27 22:07–22:27）

### 65.1 固件构建与内容
- 在 ZWRT 构建树新增/固化：
  - target/linux/zte/base-files 与 root-zte 中加入 `etc/init.d/g7615-miniolt`（procd，START=99）、`/usr/sbin/g7615-miniolt-supervisor`、`/etc/config/g7615_miniolt`（enabled=1, auto_bridge=1）、`/etc/hotplug.d/iface/90-g7615-miniolt`、`/etc/uci-defaults/99-g7615-miniolt`、`/etc/g7615-miniolt.version`；
  - 模块：`g7615_gpio_probe.ko`、`g7615_bitbang_loader.ko`、`g7615_peripheral_compat.ko` 放入 `/lib/modules/7.3.10/`；
  - AArch64 工具：`g7615_miniolt_cal_extract`（静态链接，从 `/dev/mtd2` JFFS2 解析每机唯一的 1344B UX3326 校准，CRC 通过；设备上实测与 `bob_ux3326_real.bin` 完全一致，SHA256 9d464d9f…3497e97）、`g7615_pty_run`（256KiB 日志自动截断）、`g7615_ux3326_init_stage`、`g7615_fpga_txoff`、`g7615_tx_heartbeat` 等；
  - 原厂 ARM32 运行时：`/usr/libexec/g7615-miniolt/{xpondrv,minioltdebug,lib/*}`。
- supervisor 启动流程：确认 npu/mini-olt/fttr0 → 加载 gpio_probe(experiment_done=1)+bitbang_loader(do_load=1,DONE=1) → 从本机 mtd2 提取校准 → UX3326 分阶段初始化 → 加载 peripheral_compat(allow_writes=1,lease_ms=5000) → mini-olt/fttr0 up、fttr0 加入 br-lan → 启动心跳 + PTY 包装的 xpondrv；xpondrv 或心跳退出时立即写 0x4400=0x05 并在 5s 后重启；服务停止时 trap 强制关光。
- 同步更新 DTS 注释（保留 `zte,zx279132-miniolt`、`&i2c1 okay`、`&xpcs0 okay`、`phys` 双 lane、spidev），重建后 sysupgrade 内 kernel FIT 仍含 `zte,zx279132-miniolt`（kernel 成员 SHA256 aae7e976…d4cdea，7,608,148B）。
- 最终镜像：
  - `G7615V1-miniolt-fttr-r0-b3bbdd6-sysupgrade.bin` 29,767,973B，SHA256 `146e8ae154e170aba9a7a726058cd473a55e2709f22f8f5ade3553ae79d00ba4`；rootfs 成员 22,151,168B。
  - `G7615V1-miniolt-fttr-r0-b3bbdd6-initramfs.itb` 26,299,024B，SHA256 `f96a411612c3ad28b1e46bedc00990bf4d6e90c55db73e1a504ba69de42a660c`。
- RAM19（initramfs 同 rootfs）先做过自动启动验证：无需上传任何文件，开机后服务自动提取校准（ino=2 ver=4）、FPGA DONE、UX3326 初始化、xpondrv 启动；DDM 24.210mA/+3.638dBm；`OmciShowOntState` 返回 `[1,1,1,0,1]`；fttr0 自动 br-lan 后 ping 192.168.1.190 4/4（平均 0.902ms），fttr0 393/374 包。

### 65.2 持久化刷写（Syzygy Web Recovery）
- RAM19 上 `/etc/init.d/g7615-miniolt stop` 安全停止；TX 0x4400=0x05、DDM bias=0.000mA/txp=-40.000dBm；加载 warm_recovery.ko 进入恢复页。
- 恢复页读取分区表：kernel 12MiB@0x00d00000、rootfs 104MiB@0x01a00000、rootfs_data 125MiB@0x08200000（prod-single-104；factory/param 锁定）。
- 上传最终 sysupgrade.bin：`kind=SYSUPGRADE-TAR, bundle_valid=true, size=29767973, sha256=146e8ae1…d00ba4, kernel=7608148, rootfs=22151168`。
- 执行 `POST /flash-combo?confirm=146e8ae1&reset_data=1`：`ok:true, mode:SYSUPGRADE-TAR, reset_data:true, rootfs.part=rootfs written=22151168 pages_verified=10816, overlay.action=ubi_formatted blocks_erased=1000, kernel.part=kernel written=7608148 pages_verified=3715, total_ms=14611, sha256=146e8ae1…d00ba4`。
- `POST /reboot` 后约 30s SSH 就绪；新固件默认 root 空密码（reset_data 清空旧 overlay 后为 ZWRT/OpenWrt 默认，none-auth 可登录），首次登录应立即 `passwd`。

### 65.3 持久系统首次启动与重启复验
- `/rom` 为 squashfs、`/overlay` 为 ubifs、`/` 为 overlayfs:/overlay；`/etc/g7615-miniolt.version` 存在。
- 服务日志：开机自动 cal_extract（mtd2 offset 0x12046c ino=2 ver=4，CRC 0xbf8ebd1d）→ xpondrv started（约 34s 后，含 FPGA bitbang 24s）；模块 `g7615_bitbang_loader/gpio_probe/peripheral_compat` 已加载，npu/npu_pon 正常。
- `mini-olt` UP PROMISC；`fttr0` UP 且 master br-lan；`fttr0` RX/TX 69/82（首次检查）与 16/64（重启后早期）持续增长。
- DDM：首次 `bias=24.538mA txp=+3.560dBm`，重启后 `bias=24.210mA txp=+3.560dBm`；`0x4400=0x36 txen=1 pondis_soft=0`；`mini-olt` TX/RX 422/423 帧。
- OMCI：`[online,mibuploadSucc,work,almSyncSucc,mibResetSucc]=[1,1,1,0,1]`；G1610 地址 192.168.1.190（MAC 40:0e:f3:4c:b9:92）ping 3/3（0.878~0.919ms）；PC 端 ping 4/4（1ms）。
- 对持久系统执行 `sync; reboot` 后再次复验：约 31.7s SSH 就绪，约 86s uptime 时服务/DDM/O5/ping 全部复现，证明冷启动持久化可用。
- 已生成分享包 `firmware/out/README.md`、`SHA256SUMS` 与 `firmware/G7615V1-miniolt-fttr-r0-b3bbdd6-share.zip`（55,054,006B，SHA256 `a97fd89db4394f8d2a2534350a9e576040648923169bb9c0429a66663bae3e75`）。注意：分享包不含本机 mtd2 校准/序列号；仅适用于已具备 Syzygy M6.19 U-Boot（prod-single-104 布局）的 G7615 V1。

## 66. 持久固件 1.1：G7615AV5 风格「FTTR 全光组网」LuCI 页面适配与实机验证（2026-12-27 22:28–23:15）

### 66.1 包定位与确认
- 用户提供两张 G7615AV5 ZWRT「FTTR 全光组网」截图。源码树中对应包为 `package/zte/luci-app-zte-fttr`（Makefile 原依赖 `+zte-fttrd`，目标说明为 ZX279201 FTTR 下联与光拓扑），已复制到 `g7615-re/ui-luci-app-zte-fttr/`，原包备份在 `g7615-re/backup/luci-app-zte-fttr-upstream/`。
- 原包前端正是截图的样式：概览页 3 张卡片、总览统计、端到端 SVG 拓扑（运营商 OLT → 主网关 → 分光器 → 从光猫节点）和下挂从光猫列表。当前 V1 固件原先没有任何 FTTR LuCI 菜单/配置/ucode。

### 66.2 为 V1 重写的数据源与功能边界
- 固定运行 `g7615-miniolt`（FPGA mini-OLT + 原厂 xpondrv + UX3326 + 0x0702/GEM256 软件桥接），不启用 zte-fttrd，也不改 pinmux/PWM。新后端 `root/usr/share/rpcd/ucode/luci.zte_fttr` 改为读取真实数据：
  - 上游 PON：`/usr/sbin/zte-ponctl status-json`（实测 `XGPON O1 (Initial)`、`GN28L95`、RX -40 dBm）；
  - 主光猫下行 DDM：`/usr/bin/g7615_ux3326_diag /dev/i2c-1 /tmp/g7615-miniolt/bob_ux3326.bin` 只读 I2C1，实测校准 CRC `0xbf8ebd1d`、温度约 38.8°C、bias≈24.86 mA、txp≈3.64 dBm、Vcc≈3.233 V；
  - 从光猫：只读调用原厂 `minioltdebug` 的 `OmciShowOntState 0 1` 与 `showOltMacMuxOnuTable 0 1`，从 `xpondrv.log` 解析真实 SN `ZTEGD211A61B`、O5/OMCI 标志 `[1,1,1,0,1]`；`[OltId,OntId]=[0,1]`；
  - 管理地址/MAC：`bridge fdb show brport fttr0`（过滤 permanent 项）+ `/tmp/dhcp.leases`，实测 `192.168.1.190` / `40:0e:f3:4c:b9:92`；
  - `fttr0` 流量与桥接：`/sys/class/net/fttr0/statistics/*` 和 `/sys/class/net/fttr0/master`（sysfs 实测已指向 br-lan，不能用 UCI br-lan ports 判定，因为 supervisor 是运行时动态加入）；
  - 服务运行：`pidof ld-linux.so.3`（xpondrv 进程名被 loader 占据，`pidof xpondrv` 不可用）、`g7615_tx_heartbeat`、`g7615-miniolt-supervisor`；laser_on 由运行状态 + DDM bias/tx 综合判定。
- 新增只读状态采集器 `root/usr/sbin/g7615-fttr-statusd`（procd 服务 `g7615-fttr-ui`，START=98），每约 5 秒刷新 `/tmp/g7615-miniolt/ui_status`；`g7615-fttr-scan` 响应用户“立即扫描从光猫”，异步刷新 vendor 状态表。`set_global` 只写 `g7615_miniolt.main.enabled`/`auto_bridge` 并安全启停/重启 miniolt；`save_onu` 将房间别名/型号存到 `zte_fttr.onu_*`。AV5 专属 LOID/管理 VLAN/DBA/隔离/重启 ONU 等功能明确返回不支持错误，页面不伪装可用。
- 页面适配：
  - `overview.js`/`api.js` 保留原 AV5 视觉样式，替换硬编码文案：主网关为 `G7615 V1 主网关` / `ZX279132 + XC7A100T FPGA + UX3326`，路径说明为 `0x0702/GEM256 软件桥接`；从光猫节点第二行显示 `SN · 管理 IP`；从光猫收光/突发收光/测距未暴露时显示 `--` 并加说明；V1 详情弹窗显示真实 SN/型号/别名/状态/管理地址/MAC/GEM 与 LAN DHCP 租约，可保存别名/型号。
  - `provision.js` 新增 V1 服务配置页（启用下行 FTTR、自动桥接、真实服务/激光/上游/桥接状态、下挂从光猫表、AV5/V1 功能边界说明）；`optical.js` 显示真实 UX3326 DDM 和从光猫状态表，不显示虚构收光值。

### 66.3 实机部署与验证（先 overlay 部署，随后正式刷写）
- 通过 `g7615-flash-kit/ont_put.py` 将上述文件 SFTP 部署到当前持久固件的 overlay（rootfs 为 squashfs，`/overlay` 为 ubifs，root 已改密码 `<ROOT_PASSWORD>`）；新增 `/etc/rc.d/S98g7615-fttr-ui` 开机软链，启动 `g7615-fttr-ui` procd 服务并重启 `rpcd`。**未重启 mini-OLT/xpondrv，未关闭激光，G1610 业务不中断**；全程 `ping 192.168.1.190` 正常（0.827–0.868 ms）。
- 设备上 `ubus call luci.zte_fttr get_dashboard` 真实返回：`v1_mode=true`, `service_running=true`, `onus[0]={sn:ZTEGD211A61B,alias:G1610,model:ZTE G1610,online:true,state:"O5 · OMCI 就绪",mgmt_ip:192.168.1.190}`, `upstream_pon.state="O1 (Initial)"`, `datapath.in_br_lan=true`, `olt.laser_on=true`, `olt.calibrated=true`。
- 无头 Edge（CDP，脚本 `scripts/ui_screenshot.js`）实际登录 LuCI 后渲染并验证三个页面，输出在 `g7615-re/logs/ui-20261227/`：
  - 侧栏出现「FTTR 全光组网」及三个子页；overview `root=true`、3 张卡片、1 个 SVG 从光猫节点、0 个运行时错误；截图 `ui_overview.png` 与 AV5 截图同风格，显示 `#1 G1610`、`ZTEGD211A61B · 192.168.1.190`、1/1 台在线、发光中约 3.6 dBm、fttr0 累计流量；
  - 点击拓扑节点可打开 `ui_overview_modal.png`，显示真实 SN/型号/别名/O5/管理地址/MAC/GEM，0 个运行时错误；
  - provision、optical 均成功渲染且 0 个运行时错误，optical 真实显示 UX3326 校准/DDM。

### 66.4 构建树固化与最终镜像
- `scripts/sync_ui_to_build.sh` 将全部 UI 文件、ucode、采集脚本、init 脚本、通用 `/etc/config/zte_fttr` 同步到 `/root/ZWRT-build/target/linux/zte/base-files/`（含 `etc/rc.d/S98g7615-fttr-ui` 软链）。
- **重要构建坑**：默认 `CONFIG_USE_SSTRIP=y` 会对 base-files 包中二进制做 sstrip，实测会把 `xpondrv` 从 6,947,896 B 裁成 5,802,696 B（并去掉 `minioltdebug` 等符号），可能使依赖符号解析的 `minioltdebug` 调试命令失效。临时 `CONFIG_NO_STRIP=y` 的全量重建又会让未重新编译的 prplmesh 等包变成巨幅未裁剪镜像（57.4 MB），不可作为交付镜像。最终方案：恢复原 `SSTRIP` 配置（备份 `g7615-re/build/config.before-ui-nostrip`），将 `xpondrv/minioltdebug/lib/*`、`g7615_*` 工具和 `g7615_*.ko` 放入 OpenWrt 顶层 `files/` 最终覆盖层（`prepare_rootfs` 在 strip 之后复制），并对被临时 NO_STRIP 污染的 `prplmesh`/`prplmesh-helper` 单独 clean 后重建。
- 最终固件（解包核验通过，**已正式刷入当前设备并验证**）：
  - 补充：最终刷写前再次对比发现 5 个内核模块（`fnoffload.ko`、`nft_fullcone.ko`、`npu-pon.ko`、`npu.ko`、`zx279133-ge.ko`）因构建链的 strip/重编状态与旧版不同；内核成员哈希相同（`aae7e97647cdf91b8ebad320eab5fb7931d5c5e2e6d15ad0914df51183d4cdea`），因此把旧版可工作镜像中的这 5 个模块原样放入 `files/lib/modules/7.3.10/` 覆盖层重新打包。最终新旧 `/lib/modules/7.3.10` 全部文件哈希一致。
  - 最终 `g7615-re/firmware/out-ui/G7615V1-miniolt-fttr-ui-r0-b3bbdd6-sysupgrade.bin`，29,767,973 B，SHA256 `82d9f9e016cfad7bee9423cf497fe6ae48a5c8856a3765517c918bc2753fe1c8`；`...initramfs.itb`，26,317,760 B，SHA256 `7984e6d2dc5433634e95b3b1948e3b6821193770aa38580a429194d8f18f6551`。
  - 分享包 `g7615-re/firmware/G7615V1-miniolt-fttr-ui-r0-b3bbdd6-share.zip`，55,096,057 B，SHA256 `8050ce71d1fd55fc44ea2c49117a073a7385bc1e1a4da127bf692a6ae5dc9ad8`；附新版 `README.md`、`SHA256SUMS`。
  - 解包最终 squashfs 逐项确认：UI `api.js`/CSS/3 页面/菜单/ACL/ucode/采集器/init 脚本/配置/开机软链全部存在且哈希与工作区一致；`xpondrv`、`minioltdebug`、`g7615_ux3326_init_stage`、`g7615_tx_heartbeat`、`g7615_ux3326_diag`、`g7615_fpga_txoff`、`g7615_miniolt_cal_extract`、`g7615_pty_run`、`g7615_peripheral_compat.ko` 及全部内核模块均与旧版可工作镜像哈希逐一匹配。
- 当前设备实际运行的是带内置 1.1 UI 的完整持久固件（`/rom` squashfs + 新建 `/overlay` ubifs），即本轮最终 `sysupgrade.bin`。

### 66.5 正式刷写（2026-12-27 23:13，Syzygy Web Recovery `/flash-combo`）
- 刷前：通过当前固件 root SSH 上传 `/tmp/g7615_warm_recovery.ko`，执行 `/etc/init.d/g7615-miniolt stop`（`DDM` 确认 `bias=0.000 mA, txp=-40.000 dBm`），再 `insmod /tmp/g7615_warm_recovery.ko`（`SYZH cookie armed at 9fffff80`）并 2 秒后重启。主机网卡切到 `192.168.113.108/24`，恢复页返回 `recovery_reason=warm_force_httpd`、`zero_boot_writes=true`。
- 上传：`POST /upload` 返回 `ok:true, kind:SYSUPGRADE-TAR, size:29767973, sha256:82d9f9e016cfad7bee9423cf497fe6ae48a5c8856a3765517c918bc2753fe1c8, kernel:7608148, rootfs:22151168, bundle_valid:true`。
- 刷写：`POST /flash-combo?confirm=82d9f9e0&reset_data=1` 返回 `ok:true, reset_data:true, rootfs.written=22151168, pages_verified=10816, overlay.action=ubi_formatted, blocks_erased=1000, kernel.written=7608148, pages_verified=3715, total_ms=14609, sha256=82d9f9e0…e1c8`。随后 `POST /reboot`；主机改回 `192.168.1.246/24`，约 38 秒后 `192.168.1.1` HTTP/SSH 就绪。
- 首次启动：rootfs 中 `/etc/shadow` 的 root 为空；由于 Windows OpenSSH `PreferredAuthentications=none` 连接会挂起，改用 Paramiko `Transport.auth_none("root")` 登录成功（脚本 `scripts/ont_none_exec.py`、`scripts/set_root_pw_none.py`），用 `passwd root` 将 root 密码恢复为用户原密码，并验证密码 SSH 登录成功。随后 `ui_status` 显示 `xpondrv=1/heartbeat=1/supervisor=1/online=1`、`sn=ZTEGD211A61B`、`cal_crc=0xbf8ebd1d`、`bias_ma=24.538`、`tx_dbm=3.638`；`fttr0` 与 `mini-olt` 均 UP，`ping 192.168.1.190` 3/3（0.767–0.898 ms），`ubus call luci.zte_fttr get_dashboard` 返回 `service_running=true`、`online_count=1`、`in_br_lan=true`、`laser_on=true`。当前 `/etc/config/zte_fttr` 为通用默认（`default_onu_model='ZTE G1610'`），页面节点显示 `ZTE G1610`（原 overlay 中别名 `G1610` 随 overlay 清空，符合预期）。
- 刷后无头 Edge 再次实际登录并渲染 overview/provision/optical 三页，全部 `root=true` 且运行时错误为 0；截图与文本在 `g7615-re/logs/ui-after-flash-20261227/`。
