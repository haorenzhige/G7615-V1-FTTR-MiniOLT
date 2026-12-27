# G7615 V1 阶段2只读探测工具（RAM-only）

> 这些工具只在 RAM 实验系统里使用；当前持久官方 ZWRT 没有 `spidev`/`i2c-dev` 对应的实验节点。全程只发读请求，不写 FPGA/光模块寄存器。

## `g7615_spidev_miniolt`

静态 AArch64 ELF，SHA-256 `7c0f9a1839a74520474ba445e206497129bb7fab6cde7fe593f764ad729dd134`。
源码 `g7615_spidev_miniolt.c`，交叉编译：
`aarch64-linux-gnu-gcc -Os -s -static -Wall -Wextra -o g7615_spidev_miniolt g7615_spidev_miniolt.c`

原厂链路（由 `peripheral.ko`/`bspdriver.ko`/`libminiolt.so` 反汇编还原）：

```
libminiolt miniolt_reg_read(addr)  -> ioctl(/dev/peripheral, 0x35, req[16])
peripheral.ko cmd 0x35             -> spi_readbs(req[0]=0, &req[2], 7, &req[12])
bspdriver spi_readbs(bus, buf, val) -> spi_write_then_read(spi"spi0.0", buf, 3, rx, 4)
value = rx[0]<<24 | rx[1]<<16 | rx[2]<<8 | rx[3]
```

- 读帧在一根 CS 周期内完成：MOSI 前 3 字节 `{(addr>>8)&0x7f, addr&0xff, 0x00}`，随后继续 4 个字节时钟（MOSI=0），把收到的 4 字节按大端组装为 u32。本工具用一笔 7 字节 full-duplex `SPI_IOC_MESSAGE(1)`（mode0/8bit/1 MHz）实现。
- 写帧（本工具**未实现**，仅供后续有依据时使用）：`{0x80|((addr>>8)&0x7f), addr&0xff, val_be32}`，共 7 字节缓冲。
- ZWRT RAM 系统里 SSP0(`14f05000.spi`) 是 `/dev/spidev1.0`；原厂代码里的 `spi0.0` 不可直接照搬（ZWRT 的 spi0.0 是 SPI-NAND）。实机验证 SSP0 即可达该 mini-OLT 寄存器帧的控制器。

用法（在 RAM 系统）：

```sh
/tmp/g7615_spidev_miniolt /dev/spidev1.0 0x0000 0x0002 0x4400      # 指定地址，逐址打印原始 rx 与组装值
/tmp/g7615_spidev_miniolt /dev/spidev1.0 range 0x0000 0x03ff         # 只打印非零且非 ffffffff 的寄存器
/tmp/g7615_spidev_miniolt /dev/spidev1.0 range 0x0000 0x003f all     # 打印全部（含 0/ffffffff）
```

实机结果见 `../logs/ram2-20261227/fpga_regs_full_run2.txt` 与 `fpga_regmap_run2_nonzero.csv`；语义尚未确定，勿据猜测写寄存器。

## `g7615_i2c_tool`

静态 AArch64 ELF，SHA-256 `540b1302f658660a0b5200a17976e05b5eb905b2c74b7794acc62b7b7f8b0d25`。
源码 `g7615_i2c_tool.c`，同样的交叉编译命令。纯只读：`scan [first last]`、`read <addr> <reg> [len]`（`I2C_RDWR` 先写 reg 再读）、`dump <addr> [first last]`（逐寄存器读）。不包含写操作。

实机：RAM ZWRT 当时只有 `/dev/i2c-0` = `14f03000.i2c`。`g7615_i2c_tool 0 read 0x60 0x00 1` -> `rc=-6 (ENXIO)`，即 `i2c-0` 上 0x60 无应答。原厂 `UX3326.ko` 走 `i2c_get_adapter(1)` 的 `i2c1-0@0x60`；V1 的 adapter 1 引脚/复位尚未确认，见 `../FINDINGS.md` §17.5。

## 证据目录

`../logs/ram2-20261227/`：本轮所有原始输出，包括 `recovery_status.json`、`upload_response.json`、`boot_ram_response.json`、`ram_system_identity.txt`、`gpio_probe_before.txt`、`bitbang_after.txt`、`fpga_regs_full_run2.txt`、`fpga_regs_1000_3fff_scan.txt`、`fpga_regs_4000_7fff_scan.txt`、`fpga_dynamic_0x000f.txt`、`i2c0_probe_0x60.txt`、`official_after_reboot.txt`。

## `g7615_spidev_led`（白名单写测试工具）

静态 AArch64 ELF，SHA-256 `30795e33714a5c6dd7cf1e1e4854b9c7b3efdd94d63e4e7b11efefc340119de2`，源码 `g7615_spidev_led.c`。这是目前唯一带写能力的工具，**只允许** `olt_led0`(raw `0x0007`) / `olt_led1`(raw `0x0008`) 的 bit0；其它地址/位一律拒绝：

```sh
/tmp/g7615_spidev_led --set-led 0 0 /dev/spidev1.0   # olt_led0.light_on = 0
/tmp/g7615_spidev_led --set-led 0 1 /dev/spidev1.0   # 恢复 1
```

写帧 7 B：`{0x80|addr_hi7, addr_lo, val_be32, 0x00}`。2026-12-27 RAM 会话（`../logs/ram3-20261227/`）实机验证：LED0 清0→回读 raw0x0007=0 而 0x0008=1；恢复1；LED1 清0→raw0x0008=0 而 0x0007=1；恢复1；其它顶层寄存器与 DONE 不变。详证见 `../FINDINGS.md` §19。未写激光/TX/SerDes/MAC。高地址重叠视图（如 raw0x4800）在同一会话出现与上一会话不同的读数，候选 HD 状态字段仍待验证。

## `g7615_spi_diag` / `g7615_spi_validate`（只读异常诊断与幽灵校验）

- `g7615_spi_diag.c` → `g7615_spi_diag`，SHA-256 `3f5522d3eee97ce449c95ba1e51376390ebbb368a5bbccdd74fcfaf3a8b27a65`。用法：`g7615_spi_diag <dev> <speed_hz> <delay_us> <dummy_00|ff> <addr...>`，打印每次读的单调时间戳、ioctl 返回、原始7字节RX与组装值；只发读帧。
- `g7615_spi_validate.c` → `g7615_spi_validate`，SHA-256 `1f1b93915149c15fe75229a8834a0d150c0d0aa809743af0d8ed5f1cd5319597`。用法：`g7615_spi_validate <dev> <speed_hz> <first_raw> <last_raw> [all]`。对每个候选地址交替读三个真实 seed（raw0x4400=5、0x4413=0x01a00080、0x4410=0xb6ab31e0）；若候选在三次中分别返回对应 seed 值则判为 ghost/mirror，不打印；否则打印真实非零值及三次试验值并检查一致性。只读，无写帧。
- 实机结论（`../logs/ram4-20261227/`，`../FINDINGS.md` §20）：配置后未实现高地址会镜像上一次有效 PONMAC 读值；raw0x44d0/0x44f0/0x4500…0x49ff/0x4800 等为幽灵，**不是真实寄存器**。剔除幽灵后真实非平凡非零寄存器共184个（183稳定+0x000f动态），163个具名。权威清单 `../logs/ram4-20261227/validated_regmap.csv`；旧的 ram2 `fpga_regmap_run2_nonzero.csv` 仅作原始历史数据，不再作为有效寄存器表。

## `g7615_ponmac_an_test`（单比特 PONMAC 可逆写试验工具）

静态 AArch64 ELF，SHA-256 `eeab439752f15827db8847959d24af5d32a4be6adfc0f63b6fd7c37e9c8cd3d2`，源码 `g7615_ponmac_an_test.c`。**只操作 raw `0x4412` bit12**（FPP `edtx_an_ctrl[0].an_en` 候选）：要求原值必须是已知复位态 `0x3e8`，否则不写直接退出；写 `0x13e8` 后每100ms回读控制与只读状态 `0x4413/0x4414/0x4415/0x4400`，持续2s，最后写回 `0x3e8` 并校验。不触碰 `0x4400 edtx_tx_cfg`、激光或其它寄存器。

实机结果（`../logs/ram5-20261227/ponmac_an_toggle_test.txt`，FINDINGS §21）：写后100ms–2s的20次回读 `0x4412` **始终为 `0x3e8`**，`an_en` 未保持；`0x4413` 始终 `0x01a00080`（an_complete=0,link_status=0），`0x4414=0xb6,0x4415=0xab31e055,0x4400=5` 全程不变；最终恢复校验OK。说明写帧对 mod0 LED 有效但对 PONMAC 该位未生效（只读/锁定/自清零/模式别名待查）。工具退出码0仅表示最终恢复成功，不代表写生效。

**后续更正（§22）**：实测 `0x4400–0x44ef` 的复位值逐项精确匹配 FPP 的 `dtx_*` 寄存器集默认值，active 别名是 `dtx_idle_insertcnt[10:0]=1000` 而非 `edtx_an_ctrl`；bit12 是11位字段之外的保留位，写它被忽略是正常的。因此上面的 `g7615_ponmac_an_test` 试验实际是“向 idle_insert_cnt 的保留位写1”，不能说明写保护/AN；其 `an_en` 语义不适用于当前 active 模式，勿再据此推断链路。

## `g7615_ponmac_idle_test`（有效字段写读闭环试验）

静态 AArch64 ELF，SHA-256 `10bf0857adee582450a47ec3b3dbb5b5926ff47f55f2e9645b74ecebe83ed27e`，源码 `g7615_ponmac_idle_test.c`。只操作 raw `0x4412` 的有效11位字段 `dtx_idle_insertcnt.idle_insert_cnt[10:0]`：要求基线 `0x4400==5 && 0x4412==0x3e8`，否则中止；写 `0x3e9`(1001)，每100ms回读共10次，再恢复 `0x3e8` 并校验。不写 `txen/pondis` 或其它寄存器。

实机（`../logs/ram6-20261227/ponmac_idle_insertcnt_write_test.txt`，FINDINGS §22）：配置前自动中止不写；配置后10次回读全部 `0x3e9 STUCK_NEW`，`0x4400=5`、`0x4413=0x01a00080` 全程不变；恢复 `0x3e8` 回读 `RESTORED_OK`，`RESULT: field_write_was_observable`。证明真实 PONMAC 有效字段可写、可保持、可回读恢复。

## `g7615_dtx_cfg_prep_test`（非发射类多比特配置可逆试验）

静态 AArch64 ELF，SHA-256 `f61aff8f62d13661d72f646c63e1d61d10f98a5f132c9b590817e5a6566c2fc2`，源码 `g7615_dtx_cfg_prep_test.c`。**只写 raw `0x4400`（`dtx_tx_cfg[0]`）**：要求原值严格为 `0x05`，否则中止；写 `0x35`（`0x05` 基础上增加 `aesen=1, tx_bit_order_cfg=1`，而 **`txen` bit1 保持0**、`scren=1, fecen=0, pondis_soft=1` 不变）；每100ms回读共10次并检查其它只读寄存器，再写回 `0x05` 校验。不写任何其它寄存器，不使能发射。

实机（`../logs/ram7-20261227/ram_boot_and_cfg_write_test.txt`，FINDINGS §25）：配置前基线`0xffffffff`自动中止不写；配置后 `0x4400=5→0x35`，10次回读均 `0x35 txen=0 STUCK_NEW`，`0x4410/0x4412/0x4413/0x0000/0x0009/0x000a` 全部不变；恢复 `0x05` 回读 `RESTORED_OK`，`RESULT: non_tx_cfg_write_was_observable`。这只是发射前配置位可编程验证，不代表发射/激光已使能。

## `g7615_dtx_key_read`（GDTX DGEMM active-key RAM 只读探测）

静态 AArch64 ELF，最终 SHA-256 `6e4c11c4f1c61e4c259ca0e1ba5e59b110401baaf2941dee6771352475744dea`，源码 `g7615_dtx_key_read.c`。参数 `[dev] [max_index 0..127] [speed]`。按 FINDINGS §28/§29 静态推导：要求基线 `dtx_tx_cfg raw0x4400==0x05`（txen=0）否则中止不写；对每个 index 写 raw `0x4405 dtx_cmd` = `0x10100000|index`（bit28=1 的读命令），回读命令，轮询 raw0x4406 `dtx_sta` 至非零（最多2000×100µs），成功后读 raw0x4407..0x440a 四字并按回调倒序组成 KEY[0..3]=[bus3,bus2,bus1,bus0]；最后恢复 raw0x4405 原值并校验。**唯一被写的寄存器是 raw0x4405，且只写读命令/恢复原值；不写 tx_cfg、密钥RAM、激光。**

实机（`../logs/ram8-20261227/`，FINDINGS §29）：配置前全FF自动中止不写；配置后基线 `0x4400=5, dtx_cmd=0, dtx_sta=1`。写 `cmd=0x10100000` 后命令字回读保持，`dtx_sta` 从1变0，但短轮询50次及改进版约2000×100µs（约200ms）均未变非零，未读取数据；恢复 `dtx_cmd=0` 校验OK，`0x4400=5 txen=0`、init_sta=0x15。RC=4、success=0、errors=1。**命令被硬件感知但未观测完成，未读出密钥；不得把未读数据当全0密钥。**

## `g7615_dtx_key_aes_probe`（临时非发射 AES/bit-order 预备后重试 key 读）

静态 AArch64 ELF，SHA-256 `0d5ed429c6a6926d43aed1c8dd6e476b987ed44d84ed8ef389566b2611a39b51`，源码 `g7615_dtx_key_aes_probe.c`。要求基线 `0x4400==0x05`；写 `0x4400=0x35`（`aesen=1,bit_order=1,scren=1,pondis_soft=1,fecen=0`，**txen bit1=0**）等待100ms回读；再对 index0..max 写 raw0x4405读命令`0x10100000|index`并轮询raw0x4406至非零（最多5000×100µs≈500ms），成功才读raw0x4407..0x440a；**无论成败先恢复dtx_cmd原值、再恢复txcfg=0x05并回读校验**。只写raw0x4400/0x4405这两个寄存器，不写密钥/激光。

实机（`../logs/ram9-20261227/key_ram_aes_probe_idx0.txt`，FINDINGS §30）：配置前自动中止；配置后基线`0x4400=5,dtx_cmd=0,dtx_sta=1`；写0x35回读`PREP_OK txen=0`；写cmd后回读保持`0x10100000`，约500ms状态一直0，未读取数据，`KEY_AES_RC=4 success=0 errors=1`；恢复cmd0与txcfg5均`RESTORED_OK`，最终`init_sta=0x15,dtx_sta=0`。仅aesen/bit_order不足以完成该读；未读出key。

## `g7615_dtx_key_timeout_diag` / `g7615_dtx_key_cmd_probe`（key读超时后的数据窗口与可选只读命令诊断）

- `g7615_dtx_key_timeout_diag.c` → SHA256 `8343dd10ec9e7a48eb2f7d9232a1357a2aaed59d1346e6f0f543c2bf2b664f95`。要求`0x4400==0x05`；只写raw0x4405读命令`0x10100000`，轮询raw0x4406（5000×100µs）；无论状态是否完成都读取raw0x4407..0x440a数据窗口并打印前/后值；恢复raw0x4405原值。RC=0只表示恢复成功，不代表key读成功。
- `g7615_dtx_key_cmd_probe.c` → SHA256 `5495865f127960ff80bc37357a73b3e9890d09076fa34c2ca87c09fa77a151c0`。同上但允许第3参数指定只读命令字；实机额外尝试`0x90100000`（read bit28 + auto_incr_en bit31）。
- 实机（`../logs/ram10-20261227/`，FINDINGS §34）：配置前自动中止；配置后新鲜启动基线`0x4400=5 txen=0, dtx_cmd=0, dtx_sta=1, DATA_BEFORE=全0`。普通cmd`0x10100000`回读保持，5000次约500ms状态始终0，`DATA_AFTER`仍全0；恢复cmd0 OK，最终txcfg5 txen0。随后auto命令`0x90100000`同样回读保持、状态始终0、DATA前/后全0、恢复OK。**超时下全0数据无效，不能当空密钥；未完成读取。**

## `g7615_phys_read`（严格只读 /dev/mem 物理内存查看器，当前RAM环境未能打开）

静态 AArch64 ELF，SHA256 `18c3a1d01c32377c19c8fbc71277f4ea47b4e94fbaa11eb612895e1140f742ba`，源码 `g7615_phys_read.c`。用法 `<hex_phys_addr> <count_u32>`，仅以 `O_RDONLY|O_SYNC` 打开 `/dev/mem` 并 `PROT_READ` mmap，无写映射/写寄存器路径。实机（`../logs/ram12-20261227/`，FINDINGS §43）：RAM ZWRT 初始无 `/dev/mem`；`mknod /dev/mem c 1 1` 后 `open O_RDONLY` 返回 `ENXIO`，未读到任何物理寄存器。未成功读取，不应以此工具结果推断寄存器值；读取 pinmux 改用既有内核模块的只读 `ioremap` 输出或另编只读模块。
