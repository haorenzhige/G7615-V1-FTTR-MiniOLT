# G7615 V1 FPGA 实机实验记录（已验证配置成功）

> 仅用于 **RAM-only** 实验镜像。不要把这里的临时诊断/实验模块当作长期驻留服务。

## 已实机验证的结果

- 目标：ZX279132 + XC7A100T 外置 FPGA，原厂用户态编号 GPIO63=复位候选、GPIO28=DONE候选。
- 正确位流：`fpga_firmware_zg.bin`（3,789,476 B，SHA-256 `fcf018af2582e83d19a56c2107a320d3cc4a9897491357b830a956ee4ac114d1`）。
  - 标准 `fpga_firmware.bin` 多次发送后 DONE=0；
  - `zg` 位流两次独立发送及最终模块验证后 DONE bit12=1。
- 成功路径：GPIO slave-serial 位操作（由原厂 `fpga_download.ko` debugsw==1 分支重建）；用户态 `/dev/spidev1.0` + `g7615_fpga_loader` 路径未拉起 DONE，仅保留作实验记录。
- 只读诊断模块需要在 **RAM 系统** 中先加载，并临时把 p2-3/pin28 切回 GPIO 才能读取真实 DONE：
  ```sh
  insmod /usr/lib/g7615/g7615_gpio_probe.ko experiment_done=1
  cat /proc/g7615_gpio_probe
  # bank1 DATA bit12 = 真实 DONE 候选
  ```
- 然后执行位操作加载：
  ```sh
  insmod /usr/lib/g7615/g7615_bitbang_loader.ko do_load=1
  echo RC=$?
  dmesg | grep g7615_bitbang | tail
  ```
  默认读取 `/lib/firmware/fpga_firmware_zg.bin`，DONE=1 时返回0，DONE=0返回 `-EIO`。
- 实机成功样例：
  ```text
  g7615_bitbang: start len=3789476 bank1 DATA=2690 ...
  g7615_bitbang: done  len=3789476 bank1 DATA=7690 (before 2690) DONEbit12=1 ...
  ```

## 最终实验固件内嵌件

- `/usr/lib/g7615/g7615_gpio_probe.ko`：SHA-256 `99757d9b878195169f4be2bc3e961e72a9c56d07957cab974a805d77b532baef`
- `/usr/lib/g7615/g7615_bitbang_loader.ko`：SHA-256 `b4e48ebbe4216714ce2a921f2a6c01e73bc21dbeacb3a5f896e32eab699d6a9c`
- `/lib/firmware/fpga_firmware_zg.bin`：SHA-256 `fcf018af2582e83d19a56c2107a320d3cc4a9897491357b830a956ee4ac114d1`
- `/usr/sbin/g7615_fpga_loader`：SHA-256 `14ed1ff3b472fba70d10c0dfd05609b66c8f500f0d133b604179fc76f03710da`，保留供后续 SSP 研究，目前未证明可配置 FPGA。

## RAM 进入与退出

1. 在官方系统临时加载 `g7615_warm_recovery.ko`，它只在 `/chosen/syzygy,warm-cookie` 指定的保留 DDR 写 `SYZH/~SYZH`。
2. 正常 `reboot` 后进入 `http://192.168.113.1/` Web Recovery，`/status` 应显示 `recovery_reason=warm_force_httpd`。
3. `curl -F file=@<initramfs.itb> http://192.168.113.1/upload` 后 `curl -X POST http://192.168.113.1/boot-ram`；恢复页返回 `0 flash writes`。
4. 测试完直接重启即回到持久化官方系统，临时模块全部消失。

## 尚未完成

- FPGA 配置成功后，如何通过 `pon_base` 等窗口初始化内部 OLT 寄存器；
- UX3326 下行光 BOB 的上电复位/I2C/温度补偿与激光控制；
- GPON/EPON OLT MAC、DBA、PLOAM、OMCI，以及 G1610 注册。

所以当前成果是“成功加载位流并证明 FPGA 配置完成”，不等于 G1610 已经能接入。

## 2026-12-27 第二轮：最终 initramfs 复验 + 配置后只读寄存器探测

- 最终重打的 `build/output/…initramfs.itb`（SHA-256 `89b0d7c0…7fced`）已通过 **RAM-only** 再次实机启动；`g7615_gpio_probe.ko experiment_done=1` + `g7615_bitbang_loader.ko do_load=1` 返回 0，dmesg `done len=3789476 bank1 DATA=7690 (before 27d0) DONEbit12=1`。详证与原始日志见 `../FINDINGS.md` 第17节和 `../logs/ram2-20261227/`。
- 配置成功后，用 RAM 系统已有 `/dev/spidev1.0`（SSP0）按原厂 `peripheral.ko→bspdriver spi_readbs` 帧格式只读访问 mini-OLT 寄存器：`tx={addr_hi7,addr_lo,0x00}` + 4 字节大端返回。`probe/g7615_spidev_miniolt` 已实机读取完整 `0x0000–0x7fff`，1525 个非零寄存器，两次扫描稳定（仅 `0x000f` 动态）；`0x0000=0x20230703`、`0x2300=0x20180601` 等。CSV 见 `../logs/ram2-20261227/fpga_regmap_run2_nonzero.csv`。
- 修正：原厂 `np.ko` 的 `fpga_*` 与 `zx_ponreg`/`/dev/fpga` 指向 SoC 内部 PON/NPPT/PPS MMIO（`pon_base` 上游硬编码 `0x17000000` 长 3 MiB；pps `0x18000000`；nppt `0x19000000`），不是外部 FPGA 的配置/管理口；请勿写这些窗口。
- UX3326 静态：原厂 `UX3326.ko` 经 `bspdriver` 的 `bob_i2c1_*` 访问 7-bit 地址 `0x60`，`bspdriver i2c1_setup()` 从 `i2c_get_adapter(1)` 注册 `i2c1-0@0x60` / `i2c1-1@0x54`，复位走 `bsp_ux3326_reset(1)→约11 ms→0`。RAM 系统只有 `i2c-0`，只读探测 `i2c-0@0x60` 返回 `-ENXIO`；V1 的 adapter 1 归属/引脚与复位 GPIO 尚未确认，切勿盲目改 p0-9/p0-10（Buck PWM）。
- 测试后 `sync; reboot`，官方持久 ZWRT（overlayfs、`r0-b3bbdd6`、7.3.10）已恢复在线，RAM 临时文件/模块全部消失；全程未写 Flash。G1610 尚未接入，OLT MAC/DBA/PLOAM/OMCI 与激光控制仍未完成。

## 离线静态突破（不改设备）：原厂 FPP 寄存器数据库已解码

- `xpondrvARM32.bin` 未 strip，内嵌 2546 条具名寄存器 + 位域描述；`fpp_pci_read32/write32` 将 byte offset `>>2` 后调用 `miniolt_reg_read/write`，故 FPP base = 实机 SPI raw index × 4。解析脚本 `scripts/fpp_regdb_dump.py`/`fpp_field_db.py`，产物 `logs/xpondrv/`，详见 `../FINDINGS.md` §18。
- 实机 DONE=1 只读快照 1525 个非零寄存器中 820 个已匹配具名直接寄存器并解码。可靠示例：`0x0000 version_data=0x20230703`；`0x0005 init_sta`: `pub_init_done=1,p0_init_done=1,lb_pub_init_done=1`；`0x0009 serdes_rst_state`: `gt0_txresetdonw=1,gt0_rxresetdonw=1`；`0x000a optical_state`: `pon_falut=0,pon_absent=0`；`0x2301 p_version[0]=1`、`0x2302 init_done[0]=1`。候选 TX 字段 `edtx_tx_cfg[0]`@raw `0x4400`: `txen=0,pondis=1`（多模式别名，未写未开激光）。仍未让 G1610 注册。

## 首次可控写验证（RAM-only，`logs/ram3-20261227/`）

- 第三次 RAM-only 启动终版 initramfs，`g7615_gpio_probe experiment_done=1` + `g7615_bitbang_loader do_load=1` 均返回 0；dmesg `start bank1 DATA=67d0 → done bank1 DATA=7690 DONEbit12=1`，最终 `bank1 DATA=7690`。
- 新工具 `probe/g7615_spidev_led`（SHA256 `30795e33…119de2`）**只允许**写 `olt_led0`(raw0x0007)/`olt_led1`(raw0x0008) 的 bit0。实机：写 LED0=0 → raw0x0007 从1变0、raw0x0008仍1；写回1恢复；写 LED1=0 → raw0x0008变0、0x0007仍1；写回1恢复。其它顶层寄存器与 DONE 未变。证明原厂0x36写帧经 SSP0 在本机有效，可做白名单、可回滚的单寄存器写。
- 未写激光/TX/SerDes/MAC/DBA/PLOAM。发现高地址重叠视图读数跨会话不一致（本次 raw0x4800/0x4801/0x4814 回读 `0x01a00080`，上次为3），因此 §18 中 `edtx_an_status.link_status=0` 等仅保留静态候选，待用分离 tx3/rx4 时序或读一致性校验复核。详证 `../FINDINGS.md` §19。
- 测试后已重启，官方持久 ZWRT 恢复在线、RAM 制品消失，Flash 未改。

## 幽灵读数根因定位与权威有效寄存器地图（RAM-only，`logs/ram4-20261227/`）

- 第四次 RAM-only 启动终版 initramfs；配置前 `/dev/spidev1.0` 对所有读帧返回全 `0xff`（对照）；配置后 `DIAG_RC=0/BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=7690 DONEbit12=1`，最终 `bank1 DATA=3690`。
- 根因：该 bitstream 下部分高地址未实现，读它们会回显上一次有效 PONMAC 寄存器读值（例：读 `0x4413→0x01a00080` 后读 `0x4800` 得 `0x01a00080`；读 `0x4400→5` 后读 `0x4800` 得 `5`）。`0x4800/0x4801/0x4814/0x44d0/0x44f0/0x4500..0x49ff` 等为幽灵镜像，不是真实寄存器。
- 三 seed 只读校验工具 `probe/g7615_spi_validate`（seed `0x4413→0x01a00080`、`0x4400→5`、`0x4410→0xb6ab31e0`）：**剔除幽灵后真实非平凡非零寄存器共184个（183稳定+`0x000f`动态），163个具名**。旧 ram2 “1525非零”作废；权威表 `logs/ram4-20261227/validated_regmap.csv`、逐位解码 `validated_regs_decoded.txt`。
- 幽灵校验后仍真实的关键值：mod0 `version_data=0x20230703`,`init_sta=0x15`(pub/p0/lb_pub_init_done=1),`serdes_rst_state=0x63`(gt0 tx/rx reset done=1),`optical_state=4`(pon_falut=0,pon_absent=0)；PONMAC `0x4400=5`(`edtx_tx_cfg[0].txen=0,pondis=1`),`0x4413=0x01a00080`(`edtx_an_status[0].link_status=0,an_complete=0`），二者为真实地址；DBA `0x4a89=7`(`bwmap_init_done=1,br_init_done_1/2=1`)。`edtx_an_status` 是否就是下行 HSGMII 对 host 链路仍需硬件事件验证。详见 `../FINDINGS.md` §20。
- 本轮只读；测试后已重启回官方持久 ZWRT，RAM 制品消失，Flash 未改。

## PONMAC `0x4412` bit12 单比特可逆写试验（RAM-only，`logs/ram5-20261227/`）

- 第五次 RAM-only 启动终版 initramfs，配置前读全FF；`DIAG_RC=0,BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=7690 DONEbit12=1`，最终 `bank1 DATA=7690`。
- 真实 PONMAC 基线：`0x4400=5`（`edtx_tx_cfg[0]`: pondis=1,txen=0，发送禁用）；`0x4412=0x3e8`（`edtx_an_ctrl[0]`: an_en bit12=0）；`0x4413=0x01a00080`（`edtx_an_status[0]`: an_complete=0,link_status=0）；`0x4414=0xb6`、`0x4415=0xab31e055`、`0x4416=0`、`0x4a89=7`。
- 用 `probe/g7615_ponmac_an_test`（仅写 raw0x4412 bit12，原值必须0x3e8否则中止）发送 `0x3e8→0x13e8`：**100 ms–2000 ms 共20次回读 `0x4412` 始终 `0x3e8`，写入未保持**；`0x4413` 全程 `0x01a00080`（an_complete=0,link_status=0），`0x4400=5` 等均未变。最后写回原值校验OK，DONE保持，dmesg无新错误。
- 结论：LED 写读闭环成立，但真实 PONMAC 寄存器不等于可直接写；`an_en` 可能只读/被锁定/自清零或 active 语义不同。**未使能 AN、未改 TX cfg、未开激光**。需继续静态追踪 PONMAC 全局时钟/复位/模式与厂商初始化写序列。测试后已重启，官方 ZWRT 在线、RAM 制品消失、Flash 未改。详证 `../FINDINGS.md` §21。

## 更正与有效字段写闭环（RAM-only，`logs/ram6-20261227/`，FINDINGS §22）

- 实机值与 FPP 的 `dtx_*` 寄存器集默认值逐项精确吻合：`0x4400=5 dtx_tx_cfg{pondis_soft=1,txen=0,scren=1}`、`0x4410=0xb6ab31e0 psync_cfg`、`0x4412=1000 dtx_idle_insertcnt[10:0]`、`0x4413=0x01a00080 dtx_idle_level{thrsvh_up=0x1a0,thrsvh_down=0x80}`、`0x4414=0xb6 dtx_idle_cfg0`、`0x4415=0xab31e055 dtx_idle_cfg1`、`0x4417=0x20 dtx_send_delay`、`0x4421=2 dtx_disfrag`。**active 别名是 `dtx_*`，不是 `edtx_an_*`**；§21 的 bit12 是11位字段外保留位，被忽略属正常，§21 的 AN/link 解读作废。
- 第六次 RAM-only：配置前测试工具自动中止不写；配置后 `DIAG_RC=0/BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=7690 DONEbit12=1`，快照 `bank1 DATA=3690`。
- `probe/g7615_ponmac_idle_test` 仅写 `dtx_idle_insertcnt` 有效字段：`0x3e8(1000)→0x3e9(1001)`，100ms–1000ms共10次回读全部 `0x3e9 STUCK_NEW`；`0x4400=5`（txen=0,pondis_soft=1）与 `0x4413=0x01a00080` 全程不变；恢复 `0x3e8` 回读 `RESTORED_OK`，`RESULT: field_write_was_observable`。**真实 PONMAC 有效字段可写、可保持、可恢复；仍未使能发射/未开激光。**
- 透明说明：收尾快照命令误把测试工具经 `head -3` 再次运行，可能瞬时留下1001后即 `sync; reboot`；已改名日志并写 `NOTE_final_snapshot.txt`。权威试验记录 `ponmac_idle_insertcnt_write_test.txt` 完整含10次回读与恢复校验。重启后官方持久 ZWRT 在线、FPGA 未配置、RAM 制品消失、Flash 未改。

## 离线静态：厂商 `gdtx_*` API 与 active `dtx_*` 寄存器对应（`logs/xpondrv/gdtx_link_sequence.disasm.txt`，FINDINGS §23）

- `set_gdtx_tx_cfg(channel,u32)` @0x18cb30 / `get_gdtx_tx_cfg` @0x18cbfc 直接调用 `hal_fpp_direct_reg_write/read(channel, reg_id=1433, …)`；FPP #1433 = `dtx_tx_cfg` @ base0x11000 → raw `0x4400`，与实机默认值吻合。字段级 setter 用24B解码结构，偏移：0 `tx_bit_order_cfg`,4 `aesen`,8 `fecen`,12 `scren`,16 `txen`,20 `pondis_soft`。
- 静态调用点：`Drv_G_LinkDeactive` @0x17e124 `set_gdtx_tx_cfg_txen(ch,0)`；`Drv_G_LinkCfgSet` @0x17cfec先get，再设 bit_order=1,aes=1,fecen=配置,scren=1 后 @0x17d0ac写回；`Drv_G_LinkActive` @0x17dc6c/74 设 `txen=1` 且 `pondis_soft=1` 后写回；`Drv_Gpon_LinkTxOpen` @0x17df8c 设 `txen=1` 后写回。`txen=0` 是关闭/未使能依据；`pondis_soft=1` 的极性不能按名字猜测（Active 路径也写1）。
- 以上为离线静态语义线索；**未执行任何 TX 使能写**，未改 `0x4400`，UX3326/激光路径未明前不打开 `txen=1`。G1610 尚未接入。
- 外部参考：上游 ZWRT PR #240 显示在 ZX279201 伴芯片方案中 UX3326 RST_N 低有效，需在 SerDes 上电后由用户态显式释放复位，否则1490nm泵无法偏置；但该 GPIO6 属 ZX279201，不能直接套到 ZX279132+FPGA 的 V1，V1 的 `bsp_ux3326_reset` 的 `current_board` 命令表引脚仍未解。详见 FINDINGS §23.4。

## 离线静态：厂商 DBA 默认配置例程（`logs/xpondrv/dba_default_cfg.disasm.txt`，FINDINGS §24）

- `Drv_Tdmdba_SetDefaultCfg` @0x17a9dc..0x17b590 直接以 `hal_fpp_direct_reg_read/write(channel, reg_id, …)` 读写 FPP DBA 寄存器组：**2343 dba_access1(raw0x4ac0)、2344 dba_access2(0x4ac1)、2351 dba_su_cfg2(0x4ac8)、2346 dba_asc_cfg(0x4ac3)、2350 dba_su_cfg1(0x4ac7)、2354 dba_br_cfg0(0x4acb)、2355 dba_br_cfg1(0x4acc)**，并调 `set_tdmdba_ploam_ctrl`、`get/set_tdmdba_cpu_ctrl`。`Drv_TdmXg_DbaSetDefaultCfg` @0x17b590 为 XG 变体（读2344→`set_tdmdba_plo_bytex_xg`→写回2344）。
- 实机只读 `0x4ac0=0x00040200, 0x4ac1=0x44282020, 0x4ac3=0x0012fc04, 0x4ac7=0x201fff00, 0x4ac8=0x00012ef4, 0x4acc=0x6411b4c3` 与该 FPP ID 组/默认值对应，说明 §20 的 DBA 只读表与厂商默认配置函数访问同一组寄存器。
- 仅离线静态，未执行该例程写操作、未改 DBA/TX/激光；该函数也可能服务通用GPON路径，对下行OLT是否必需/顺序未验证。官方系统在线，G1610尚未接入。

## 第七次 RAM-only：非发射类多比特配置可逆写 `dtx_tx_cfg 0x05→0x35→0x05`（`logs/ram7-20261227/`，FINDINGS §25）

- 官方 warm recovery 进入恢复页（zero_boot_writes=true）；上传终版 initramfs `89b0d7c0…` 并 RAM 启动。配置前新工具读到 `0x4400=0xffffffff` 自动中止不写；配置后 `DIAG_RC=0/BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=3690 DONEbit12=1`；首次 `/proc` 快照 `bank1 DATA=7690`，写后最终 `bank1 DATA=3690`，DONE bit12均=1。
- 工具 `probe/g7615_dtx_cfg_prep_test`（SHA256 `f61aff8f…6c2fc2`）只写 raw `0x4400`：基线必须 `0x05`；写 `0x35` 即 `pondis_soft=1, txen=0, scren=1, fecen=0, aesen=1, tx_bit_order_cfg=1`，**txen(bit1)=0 全程保持**。10次回读均 `0x35 txen=0 STUCK_NEW`；`0x4410=0xb6ab31e0, 0x4412=0x3e8, 0x4413=0x01a00080, 0x0000=0x20230703, 0x0009=0x63, 0x000a=4` 不变；恢复 `0x05` 回读 `RESTORED_OK`，`RESULT: non_tx_cfg_write_was_observable`。
- 结论：PONMAC `dtx_tx_cfg` 多位配置字段可写、保持、可恢复，AES/scrambler位序配置在发射禁用下可编程；**未写 txen=1、未开激光、未写 DBA/OMCI**。测试后已重启，官方 ZWRT 在线、RAM制品消失、Flash未改。G1610尚未接入。

## 离线静态：DTX DGEMM 密钥 RAM 初始化路径（`logs/xpondrv/dtx_key_ram.disasm.txt`，FINDINGS §26）

- `Sub_InitDtxDgemKeyRam` @0x182e74：`JudgeXponOrPonType` → GPON 分支 `init_gdtx_dgem_shadow_key`(0x18c8f8) 或 XG 分支 `init_xgdtx_dgem_key`(0x1b3c0c)，并有 `memset`、`set_gdtx_idleframe_level`。
- 密钥 RAM 通过 FPP 间接 API 访问：`read_gdtx_dgem_active_key` @0x18ca0c → `hal_fpp_ind_reg_read(channel, reg_id=2470, …)`；`init/write_gdtx_dgem_shadow_key` → `hal_fpp_ind_reg_write(channel, reg_id=2471, …)`。FPP #2470 `dgem_active_key` base0x04100000、#2471 `dgem_shadow_key` base0x05200000，均16×128、自定义间接回调（非直接SPI窗口），字段 `key_value0..3/onuid/update_en`。
- 这是 `txen=1` 之前可能的密钥 RAM 前置初始化线索；未验证当前 key RAM 状态/OLT模式分支，**未写任何密钥/DTX/DBA寄存器，未开TX/激光**。官方系统在线，G1610尚未接入。

## 离线静态：密钥 RAM 间接访问完整调用链（FINDINGS §27）

- `read_gdtx_dgem_active_key(channel,index,out)` @0x18ca0c 调 `hal_fpp_ind_reg_read(channel,2470,index,out24)`，成功后复制4个u32 key字到调用者。`hal_fpp_ind_reg_read` @0x217cbc 校验 channel/reg_id<=2544/AnyponLinkidValid，经 `convert_linkid_to_device_id_n_offset` 得到 device_id/offset，再调 `fpp_reg_read(device_id,reg_id,offset,…,out)`。
- FPP #2470 rr=0x27ce24 = `fpp_gpon_gdtx_indir_read`；#2471 rw=0x27cb44 = `fpp_gpon_gdtx_indir_write`。回调内取锁后核心调用 `fpp_pon_ind_read` @0x277e9c（写路径对应间接写）。因此密钥 RAM 最终走 PON 间接引擎，不是直接SPI窗口；具体 `fpp_pon_ind_read` 命令字/轮询编码尚待继续解析。
- 仅离线分析，未执行任何间接读写/密钥初始化/TX使能；官方系统在线，G1610尚未接入。

## 离线静态：`fpp_pon_ind_read` 协议步骤（`logs/xpondrv/fpp_pon_ind_read.disasm.txt`，FINDINGS §28）

- 反汇编得七参数流程：`fpp_module_pon_baddr_get(r1,r2,&baddr)` → 构造 `cmd=((r3&0xff)<<20)|(arg5&0xfffff)|0x10000000` → `fpp_dev_write_channel(dev,baddr,1,&cmd)` → 循环读 `baddr+4` 状态（最多约50次，非零完成）→ 从 `baddr+8+4*i` 读 `arg6_count` 个字到输出缓冲（按 `count-i-1` 倒序填充）。
- GDTX 回调传参：`r1=8; r2=desc>>28; r3=(desc>>20)&0xf; arg5=desc&0xfffff; arg6=(desc>>24)&0xf; arg7=outptr`。仍需静态确认 `desc` 生成、`fpp_module_pon_baddr_get(8,x)` 返回的具体 FPP raw 地址及 `fpp_dev_*_channel` 编码，才能落成只读裸SPI工具。
- 仅离线，未向任何命令寄存器写入/未读密钥RAM/未开TX；官方系统在线，G1610尚未接入。

## 第八次 RAM-only：GDTX active-key RAM 间接读命令实机尝试（`logs/ram8-20261227/`，FINDINGS §29）

- 补齐静态映射：`convert_linkid_to_device_id_n_offset` 恒输出 device_id=0 offset=0；#2470 flags2 `fpp_reg_get_reg_addr` 得 `desc=0x04100000+index` → count=4,r3=1,low20=index → `cmd=0x10100000|index`；`fpp_module_pon_baddr_get(8,0)` 选 FPP#1436 `dtx_cmd` base0x11014 → raw0x4405；status=raw0x4406 `dtx_sta`；data=raw0x4407..0x440a，KEY[0..3]=总线字倒序[3,2,1,0]。
- 第八次启动：warm recovery `zero_boot_writes=true`，终版 initramfs RAM 启动，配置前探测工具因 `0x4400=0xffffffff` 自动中止不写；配置后`DIAG_RC=0,BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=7690 DONEbit12=1`，`/proc bank1 DATA=7690`。
- `probe/g7615_dtx_key_read`（最终SHA256 `6e4c11c4…744dea`）只写 raw0x4405 的读命令`0x10100000|index`并恢复0：基线 `0x4400=5 txen=0, dtx_cmd=0, dtx_sta=1`；写后 **cmd回读保持0x10100000**，`dtx_sta`由1变0，短轮询50次及改进版2000×100µs（约200ms）均未变非零；未读取数据，`success=0 errors=1 RC=4`；恢复cmd=0回读OK，`0x4400=5, init_sta=0x15`，dmesg无新错误。
- 结论：`dtx_cmd` 接受了读命令并清掉初始完成位，但完成位未在约200ms内置位，**未读出key RAM，不能声称密钥已初始化/为空**。可能仍需 `aesen=1` 时钟/其它DGEMM初始化或编码修正。测试后已重启，官方ZWRT在线、RAM制品消失、Flash未改。G1610尚未接入。

## 第九次 RAM-only：临时非发射 `aesen=1,bit_order=1` 后重试 key 读（`logs/ram9-20261227/`，FINDINGS §30）

- warm recovery `zero_boot_writes=true`，终版initramfs RAM启动；配置前新工具自动中止不写；配置后`DIAG_RC=0,BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=7690 DONEbit12=1`，`/proc bank1 DATA=7690`。
- `probe/g7615_dtx_key_aes_probe`（SHA256 `0d5ed429…1a39b51`）只写 raw0x4400与raw0x4405：基线 `0x4400=5,dtx_cmd=0,dtx_sta=1`；写0x35回读`0x35 txen=0 PREP_OK`；写cmd`0x10100000`后回读保持，`dtx_sta`约500ms(5000×100µs)一直0，超时未读数据，RC=4。
- 结束先恢复dtx_cmd=0回读OK，再恢复txcfg=5回读OK(txen=0)，最终init_sta=0x15,dtx_sta=0，dmesg无新错误。**仅aesen/bit_order不足以让key读完成；未读出key/未写key/未开TX或激光**。测试后重启，官方ZWRT在线、RAM制品消失、Flash未改。G1610尚未接入。

## 离线静态：UX3326 复位命令表查找细化到 `do_cmd_set` 条目165（FINDINGS §31）

- `bspdriver.ko`（AArch64未strip）`bsp_ux3326_reset` @0x5988：从 `.bss+0x6d8` 全局表（+0有符号count，+8指针，每项0x108字节）按 **entry byte1==0xA5** 查找，取 **entry byte2**；调用 `do_cmd_set(0xA5(165), reset_arg!=0, entry_byte2)`。`bsp_xgphy_reset` @0x58f0 同模式用命令0x31。
- `do_cmd_set` @0x5878：`current_board` → `table=*(current_board+72)`，`entry=table+165*24(0x18)`；要求 `*(u32*)(entry+12)==1`；`gpio_raw=*(u32*)(entry+0)&0xff`；按 `entry_byte2==desired` 决定 `zte_gpio_set_value(gpio_raw,desired或0)`。因此最终是命令表项165的raw GPIO。
- 缺口未变：`current_board` 为外部未定义符号，推断来自原厂内置内核/板级描述，不在已提取kmodule；运行时bss表在文件中也无现成条目。**raw GPIO仍未知，未碰任何引脚/未启用激光**。官方系统在线，G1610尚未接入。

## 外部资料核对：其他机型UX3326复位与本机GPIO1.10排除（FINDINGS §32）

- 上游 DCMG150 文档：该机是ZX279133+ZX279201A伴芯片+UX3326C，其DTS用ZX279201 GPIO6复位、GPIO0.9/0.10软件I²C；文中的“一台V1样机原厂资料指向主SoC GPIO1.10，复位接线仍需确认”属DCMG150 V1，不是G7615 V1。
- 本机 G7615 V1 上游DTS `zx279132-zte-g7615.dts` 明确把 **gpio1.10用作面板reset按键**（active-low），基于原厂vid57/91/141/155板级表核验；因此**排除将GPIO1.10直接当UX3326复位输出**。
- 上游PR#347：G7615A同样是ZX279132+外置FPGA+UX3326，未适配下行；其注释称原厂vmlinux gpio_table可用于核验板级GPIO，提示若有本机对应vid的原厂vmlinux/全分区备份可定位current_board命令表165。当前工作区没有该vmlinux，raw GPIO仍未知。仅离线检索，未碰GPIO/PWM/激光；官方系统在线，G1610尚未接入。

## 原厂备份内核容器复核（FINDINGS §33）

- 更正：本地确有完整原厂备份 `g7615-backup-20261227/`（whole 256MiB SHA256 `d97387e0…ce8237` + raw分区）。缺的是明文vmlinux。
- `mtd7_kernel1.bin`/`mtd8_kernel2.bin`前0x520000为高熵(Z≈8.0) ZTE加密封装内核，头部仅明文版本串(V2.0.5P1N35/N24等)，无可直接提取FDT/gzip/xz/zstd/lz4流；因此不能从备份直接取内置 `current_board` 表。
- `mtd1_u-boot.bin`只读strings见 `U-Boot 2016.01-rc3`、`Board: ZTE zx279132evb`及通用 `invalid current_board!!!!use default!!!`；未见UX3326/do_cmd_set/gpio_table符号，未证明含Linux板级表项165。仅离线复核，未操作设备；raw GPIO仍未知，不盲写GPIO/PWM/激光。官方系统在线，G1610尚未接入。

## 第十次 RAM-only：key读超时后的数据窗口诊断与auto_incr只读命令（`logs/ram10-20261227/`，FINDINGS §34）

- warm recovery `zero_boot_writes=true`；配置前工具自动中止不写；配置后`DIAG_RC=0,BITBANG_RC=0`，dmesg `start bank1 DATA=67d0 → done bank1 DATA=7690 DONEbit12=1`，快照`bank1 DATA=7690`。
- `probe/g7615_dtx_key_timeout_diag`（SHA256 `8343dd10…64f95`）只写raw0x4405读命令`0x10100000`/恢复0：新鲜基线 `0x4400=5 txen0, dtx_cmd=0, dtx_sta=1, DATA_BEFORE=00000000×4`；写后cmd回读保持`0x10100000`，5000×100µs状态始终0，`DATA_AFTER`仍全0；恢复cmd0回读OK，最终txcfg5,txen0,dtx_sta0，dmesg无新错误。
- `probe/g7615_dtx_key_cmd_probe`（SHA256 `5495865f…a151c0`）额外试只读命令`0x90100000`（bit28read+bit31auto_incr_en）：命令回读保持，状态仍始终0，数据前/后全0，恢复OK。工具RC=0只代表恢复成功，**超时下全0数据无效，不能当空密钥；未完成key读取**。未写AES/密钥/激光，未置txen。测试后已重启，官方ZWRT在线、RAM制品消失、Flash未改。G1610尚未接入。

## 离线静态：DGEMM AES使能与key更新状态/时间访问器（FINDINGS §35）

- `write/read_gdtx_dgem_aesen_cfg` @0x18f43c/0x18f538 → `hal_fpp_ind_reg_write/read(channel,2469,…)`。FPP#2469 `dgem_aesen` flags2 base0x01000000、16×4096，共用 `fpp_gpon_gdtx_indir_write/read`；字段 `aes_en` bit0,`onuid` bits7..1,`aesfrmflag` bit8。尚无该表项实机读值。
- `set_gdtx_key_update_state` @0x18e000经direct读改写FPP#1452 `dtx_keyup_sta` raw0x441c：`dtx_keyup_en` bit0(默认0),`dtx_uptime_cfg_err` bit1RO；调用者`Drv_G_KeySwitchStatusSet`@0x185214。`set_gdtx_key_update_time` @0x18e3d0写FPP#1453 `dtx_keyup_time` raw0x441d bits29..0默认0；调用者`Drv_G_KeySwitchFrmNumSet`@0x184fdc。
- 这些是密钥路径额外的AES使能/key-update控制面，是否读取前置未证；本轮仅离线，未写dgem_aesen/keyup/keyRAM，未置txen或开激光。官方系统在线，G1610尚未接入。

## 第十一次 RAM-only（只读）：新鲜配置后keyup寄存器与dtx基线（`logs/ram11-20261227/`，FINDINGS §36）

- warm recovery `zero_boot_writes=true`；仅用既有只读`g7615_spi_diag`（无写帧），配置前raw0x441c/0x441d/0x4410全FF；加载既有诊断/位操作模块后`DIAG_RC=0,BITBANG_RC=0`，dmesg `start bank1 DATA=27d0 → done bank1 DATA=3690 DONEbit12=1`；`/proc`快照`7690`，最终`3690`，DONEbit12=1。
- 新鲜配置后只读：`0x4418..0x4420=0`（含`0x441c dtx_keyup_sta=0,0x441d dtx_keyup_time=0`）；`0x4421=2,0x4422=1`；`0x4400=5(txen0),0x4405=0,0x4406=1(dtx_sta done),0x4407..0x440a=0`；顶层`0x0000=0x20230703,0x0005=0x15,0x0009=0x63,0x000a=4`。
- `0x4423..0x4428`紧接0x4422=1后读到全1，§20三seed校验未列为真实有效，视为可能ghost镜像，不计入新寄存器。keyup寄存器为0与FPP默认一致，但本轮未写它们/未读间接#2469，零值本身不证明写入路径有效。只读，无寄存器写；测试后重启，官方ZWRT在线、RAM制品消失、Flash未改。G1610尚未接入。

## 离线初探：原厂U-Boot明文段的字符串/代码xref（FINDINGS §37）

- `mtd1_u-boot.bin`分块熵显示0x00000–0x0a0000多为明文AArch64代码+rodata（含U-Boot2016.01、Board ZTE zx279132evb、invalid current_board等字符串），0x140000–0x1affff有相似副本，其余FF/0。它是引导器，不等于Linux内核`current_board`表。
- 用pydeps capstone脚本`scripts/uboot_find_xref.py`扫描0x10000..0xa0000，得203条ADRP指向0x68000/0x6b000/0x77000数据页；对每条后8条指令查是否直接ADD到`invalid current_board`/Board字符串低12位，无命中（不排除文字池/表驱动引用）。未定位板级GPIO表项165，raw GPIO仍未知；不盲写GPIO/PWM/激光。官方在线，G1610尚未接入。

## 离线：外部ZTE内核AES-ECB线索与本机U-Boot token假设试测（FINDINGS §38）

- 公开issue cnjn/immortalwrt#7：他机ZX279133 U-Boot用`generate_zte_token()`得到16字节token，AES-128-ECB解内核为FIT；H5745 V3嵌入串`H5745a6e83b765b6`，实际key为保留模型前缀、后缀逆序。仅他机结果，不能直接套用。
- 本地mtd1_u-boot strings只见`G7615`型号表/`G7610V9.020200309`/`decry kernel...`，未见SR1010/H5745形式的16字节token；mtd7前0x300为头部，0x300后高熵。
- `scripts/try_uboot_tokens.py`只读本地备份：提取U-Boot明文区580个alnum16字节滑窗，对每个尝试原样及保留前缀/后缀逆序的15种变换，AES-128-ECB解mtd7多个候选块偏移，共86550次；**无FIT/gzip/xz/zstd/lz4/uImage魔数或合理明文头**（可打印≥14的7条为随机假阳性）。未解密内核/未得raw GPIO；未操作设备。官方ZWRT在线，G1610尚未接入。

## 离线发现：原厂备份内嵌明文内核模块nand.ko（FINDINGS §39）

- `mtd1_u-boot.bin` raw `0x140040`与`0x180040`各嵌入相同ELF64 AArch64 `ET_REL`，各0x2c000=180224字节。pyelftools解析`.modinfo`：多个NAND驱动合并、`name=nand`,`vermagic=4.19.136 SMP mod_unload aarch64`,`alias=of:N*T*Czxic,zx-denali-nandC*`。
- 已切出派生离线副本`extracted/nand_embed_mtd1_140040.ko`，SHA256 `f6205e4246f792d750fba8a6429ac919030352abb53f9412d57e392c81b77983`；未加载/执行。
- 符号表有定义`zte_decry_buf`(FUNC .text 0xd87c size0x138,STB_GLOBAL)、`is_need_decry_fs`(data)、`set_decrypt_key_once/userkey/aes_key`(.bss)；导入`AES_set_decrypt_key`/`AES_decrypt`。这是厂商NAND模块内的AES辅助路径，不是vmlinux，无`current_board/do_cmd_set/bsp_ux3326_reset`符号，不直接给UX3326 raw GPIO或解密mtd7。仅离线分析，未操作设备；官方在线，G1610尚未接入。

## 重大离线进展：成功解密并解压原厂kernel1为明文ARM64 Image（FINDINGS §40）

- 反汇编`zte_decry_buf`：输入ASCII `G7610V9.020200309`(17B) → SHA256 `c34e3c4c…d8743441` → 取digest[8:24] = AES-128 key `e33ad622e5c3fc4914581cf60f7b669b` → AES-128-ECB解NAND解密缓冲。
- 对本地原厂`mtd7_kernel1.bin`离线测试：密文offset **0x240** 首块解出 `d00dfeed 00502b9b…` FIT magic，totalsize **5,254,043B**。`scripts/decrypt_vendor_fit.py`解密出 `extracted/vendor_kernel1_decrypted_fit.bin` SHA256 `15abb9dae42a715ad308414f85c4570013d330c9882eff21bc54c5b3c16717df`。
- `scripts/extract_fit_images.py`解析FIT：`kernel@A53` gzip 5,183,481B SHA256 `cbb8f90b…1f1944f`；`fdt@132SG` 35,677B、`fdt@132SC` 33,164B。Python gzip解压得 **`extracted/vendor_kernel1_A53_Image` 11,460,616B SHA256 `13e84bf9acc68f492ccd2e413caff8faec535f8ff63f60083c3c3bab27c280b5`**，ARM64 Image头 text_offset0x80000,image_size0xbff000,flags0xa。
- 明文Image搜索：`current_board`日志格式串在0x921fb7/df，变量名在0x9ba871导出符号名区；尚未恢复kallsyms/虚拟地址及板级表项165，raw GPIO仍待下一步。全程离线仅读备份，未操作设备/Flash；官方ZWRT在线，G1610尚未接入。

## 符号化突破与静态定位：`BOB_CHIP_RESET`命令0xA5 → raw GPIO52（FINDINGS §41，尚未实机驱动）

- 用本地`vmlinux-to-elf 1.4.0`处理明文Image得`extracted/vendor_kernel1_A53_symbolized.elf`(14.2MB)，恢复61376符号；`linux_banner`/`init_task`校验地址可靠。`__ksymtab_current_board`解码`value=ffffff8008c098f0, name→"current_board"`；变量在.bss运行时赋值。
- `zte_gpio_init`@ffffff80083a9dcc：`zte_get_vid`读strap GPIO18,17,43,44,42,41,40,39拼VID；`x1=&zte_boardparam[vid]`，每项0x148；存`current_board=x1`(结构+8 at c098f0)。vid合法性不等于项+16则fallback vid59=`&zte_boardparam+0x4b98`。
- 从RAM GPIO快照推算strap VID=116(0x74)，表项116无效→应fallback59；旧候选117亦精确保留。entry59与entry117的`+0x48`均=`ffffff8008b3a5d0` `g7612_gpio_map_tbl_si`，`+0x60`均=`g7612_GpioInfoTbl_si`，故两路线结果一致。
- 命令表每项24B：`idx165 VA=ffffff8008b3b548`，u32首字段`0x34`，valid@+12=1，末qword名指针→字符串 **`BOB_CHIP_RESET`**。`bsp_ux3326_reset`的0xA5=165→`do_cmd_set`取low8=**52(0x34)=vendor bank3,4＝GPIO3.4**。`zte_gpio_set/get_value`确认vendor raw=bank*16+pin(<=95)。
- **安全边界**：上游G7615 V1 DTS警告pins52..57(gpio3.4..9)用于SPIFC；本轮未写GPIO52/任何引脚、未开激光。需先核对vendor/上游pinmux与运行时GpioInfoTbl差异，再设计RAM-only可逆脉冲/DDM实验。仅离线分析，官方ZWRT在线，G1610尚未接入。

## 板级表交叉核对：所有G7615/G7612 profile项165均BOB_CHIP_RESET raw52（FINDINGS §42）

- 扫描zte_boardparam有效profile：vid57,59,109,117,135,141,143用g7612_map；vid149用g7615nfc_map(180项)；两者map[165]均raw52名BOB_CHIP_RESET。vid121/127(g100_map)raw38；F4602表无有效项165。
- zte_gpio_init后续循环：valid@+12==1且byte4==1的项在vendor启动时set_value(raw,value@+8=1)并direction_output；项165 raw52/value1/valid1，项164 raw3 PON_POWER_ON同理。故vendor会把raw52初始化为输出高。
- 冲突仍在：上游称pins52..57(gpio3.4..9)是SPIFC引脚。需只读核对vendor/上游pinmux与运行时GpioInfoTbl后再考虑RAM-only可逆脉冲。**本轮未写GPIO52/任何GPIO，未开激光/PWM**；仅离线分析，官方在线，G1610尚未接入。

## 第十二次 RAM-only：只读GPIO3/pinmux对照（`logs/ram12-20261227/`，FINDINGS §43）

- warm recovery zero_boot_writes=true；终版initramfs启动；`DIAG_RC=0,BITBANG_RC=0`，dmesg done bank1 DATA=3690 DONEbit12=1。既有gpio_probe显示bank3 DIR=8077 DATA=8073（bit4即raw52为输出高），bank3对应word3=`5569b6db`与vendor板级初值相同。
- `/proc/g7615_gpio_probe` pinmux六字（experiment_done改word2后）：`1e00c8e7 096d8000 0007fbef 5569b6db 00000fa5 000000fb`；vendor entry117初值：`1e00c8e7 096d8258 0007fbff 5569b6db 000007a5 000000fb`，word0/3/5相同，word1/2/4有差异。尚不能由`bank3 DATA bit4=1`推出mux已选GPIO或安全；需解码word3中bank3 pin4字段/kernel只读ioremap全页。
- 新`g7615_phys_read`尝试O_RDONLY /dev/mem失败：原始无节点，mknod c1,1后ENXIO，未读到值也未写。仅既有诊断模块和位操作模块按流程加载；未驱动raw52/未写GPIO52/PWM/激光。重启后官方ZWRT在线、RAM制品消失、Flash未改，G1610尚未接入。

## 外部同板型风险证据：上游PR#343确认SPI-NAND pins52..57共用（FINDINGS §44）

- 读取fxfall/ZWRT PR#343 diff（HX5-FM1Pro，同ZX279132+外置FPGA+UX3326平台）：DTS注释明确pins52..57(p3-9..p3-14,gpio3.4..9)承载SPIFC SPI-NAND CLK/CS/SIO0..3，**OEM SPI-NAND GpioInfoTbl标valid=0**；举例pad54(gpio3.6/p3-11)与WiFi3v3 enable共用SIO0，被hog抢占会让SPI-NAND读ID超时-110/VFS panic，只能短暂脉冲后pinctrl交还SPIFC。
- 因此静态vendor表中的`BOB_CHIP_RESET raw52`不能直接当可安全驱动GPIO；原厂运行时表可能屏蔽这些项。需只读导出运行时GpioInfoTbl/pinmux字段确认，或查复位是否实际由FPGA/其它GPIO控制。未写GPIO52/PWM/激光；仅检索，官方在线，G1610尚未接入。

## 第十三次 RAM-only：只读模块实测pinctrl全页，raw52 mux=1≠GPIO2（`logs/ram13-20261227/`，FINDINGS §45重大纠偏）

- 新只读内核模块`live/pinctrl_probe/g7615_pinctrl_probe.c/.ko`（SHA256 `873a86c46a4226462813cb11536f71c2298f88b2b781961990ad7c2510e29e31`，ioremap 10e20000 0x1000，只readl，无writel）在第十三次RAM-only加载成功。配置前页：word0..5=`1e00c8e7 096d8000 0007fbcf 5569b6db 00000fa5 000000fb`，完整256行存`pinctrl_page_before.txt`。
- 加载既有experiment_done+bitbang RC0，DONEbit12=1（done bank1 DATA=7690）；之后仅word2变`0007fbef`，其余pinmux不变。未写GPIO52。
- 用现有`decode_pinmux_constants.py`上游pin_data：raw52=p3-9位于bank3 word3(offset0x0c)，shift24,width2；GPIO mux function应为**2**。实际word3=`5569b6db` → `(>>24)&3 = 1`。vendor entry59/117/149初值word3同样5569b6db→vendor该pad mux也非GPIO。
- **结论：raw52不是当前可由GPIO DATA/DIR直接控制的物理复位脚；GPIO控制器bit4输出高只是无效寄存器状态，vendor静态BOB_CHIP_RESET表项很可能为SPI-NAND屏蔽/遗留。不再计划驱动GPIO52，避免破坏SPI-NAND；下一步查FPGA/其它GPIO真实复位路径。**重启后官方ZWRT在线、RAM模块消失、Flash未改，G1610尚未接入。

## 离线转查真实复位/I2C路径：vendor DTB i2c1=14f04000但引脚p0-9/10锁定Vcore PWM（FINDINGS §46）

- vendor解密DTB别名`i2c1="/soc/i2c@14f04000"`，compatible zte,zx-i2c，reg1000，irq0x2c，clocks/resets phandle15，100k，status okay；RAM ZWRT只有i2c-0@14f03000。确认UX3326的adapter1对应缺失的SoC I2C1控制器，但vendor DTB `function="i2c1"; pins="p0-9","p0-10"`。上游G7615 DTS明确这两脚永久锁定为A53 Vcore Buck PWM，不能运行中改mux/I2C/bitbang，否则Vcore/PMIC风险。
- 因此不直接添加i2c1节点或动p0-9/10 pinmux。下一步离线逆向bspdriver i2c1_setup/UX3326初始化，查是否走14f04000/备用pin组/FPGA桥，以及原厂是否经FPGA寄存器控制复位/激光。本轮仅离线，无硬件新数据，仍不写GPIO52/PWM/激光；官方在线，G1610尚未接入。

## 离线逆向进展：bspdriver i2c1_setup明确走标准adapter1，无GPIO/FPGA替代（FINDINGS §47）

- `i2c1_setup` @bspdriver.ko 0x12b0：`mov w0,#1; bl i2c_get_adapter`，NULL即报错返回-1；成功则两次`i2c_new_device(adapter, .data+0x150 / +0x1a0)`创建两个client，保存指针/put adapter。即原厂UX3326服务明确要求Linux I2C adapter1存在，无软件GPIO bitbang。当前ZWRT仅i2c0，故vendor初始化前提不成立。
- `bob_i2c1_writeb` @0xc00→`generic_addr_to_client1`(按地址查bus1已注册client)→mutex→`i2c_transfer_buffer_flags`→unlock。标准Linux I2C客户端路径，无直接GPIO/FPGA寄存器访问。两个board_info地址/名称待解。
- 仍不能直接启用i2c1@14f04000：vendor pin组p0-9/p0-10是上游确认永久锁定的A53 Vcore Buck PWM。下一步离线解码board_info设备地址/名称及vendor zx-i2c时钟复位/启动mux顺序；不写GPIO52/PWM/激光，官方在线，G1610尚未接入。

## 离线解码bspdriver两个I2C client：i2c1-0@0x60与i2c1-1@0x54（FINDINGS §48）

- `.data+0x150` board_info type字符串`i2c1-0`，+0x16 u16小端`0x0060`→7-bit addr0x60，正是UX3326 `bob_i2c1_*`目标。
- `.data+0x1a0`(+0x50)第二board_info type`i2c1-1`，addr u16小端`0x0054`→7-bit addr0x54，用途待确认，不凭地址猜芯片。
- 两者由i2c1_setup在标准adapter1 i2c_new_device注册。仍离线分析、未加载vendor模块/未访问I2C；p0-9/p0-10与Vcore PWM冲突未解，官方在线，G1610尚未接入。

## 离线审计原厂启动脚本/ux3326_proc：先FPGA→bspdriver，后UX3326；工具仅同步BOB配置（FINDINGS §49）

- `S43BSPDriver`：按setmac2855/flag_type选参数`insmod fpga_download.ko [xlinx2ZG5=1]`→`ex_gpio.ko`→`bspdriver.ko`→可选vpnled→`rmmod fpga_download.ko`。脚本无i2c1/reset/pwm直接命令。
- `S99modules`：先`/bin/ux3326_proc`再`insmod UX3326.ko`等。ux3326_proc为5884B ARM32 ELF，只处理`/userconfig/bob_ux3326.bin`↔`/tagparam/bob_ux3326.bin` CRC/512B分块读写，不含GPIO/ioctl/寄存器操作，不是复位/激光工具。rootfs BOB_UX3326.bin1344B配置blob。
- 结论：无用户态GPIO复位/备用I2C通道线索；闭环仍在闭源内核/bootloader的i2c1 mux/PWM顺序与bsp_ux3326_reset有效性。仅静态读vendor rootfs，未执行vendor脚本/模块，未操作硬件；官方在线，G1610尚未接入。

## 源码级确认mux编码：SPIFC硬件值1，raw52实测1=SPIFC；ZX279132 I2C1被驱动拒绝（FINDINGS §50）

- `ref/110-pinctrl-zx279133.patch` `zx279133_set_mux`：MUX_GPIO传`gpio_mux[group]`(raw52=2)；MUX_SPIFC仅group52..57传硬件值**1**；MUX_I2C1在is_132时直接-EINVAL。故§45 word3 bits24..25实测1=SPIFC，不是GPIO；enum索引不是寄存器值。raw52排除结论源码级确认。
- ZX279132 PWM仅p0-13/14，I2C0用p0-7/8；注释明确p0-9/10驱动vcc0v8_a53 Buck PWM反馈，HIGH触发PMIC UVLO硬复位，拒绝写这两pin mux。再次禁止ZWRT启用i2c1/改p0-9/10；仅离线读patch，无硬件操作，官方在线，G1610尚未接入。

## xpondrv I2C/BOB线索排查：未发现UX3326间接入口（FINDINGS §51，否定线索）

- xpondrv符号有miniolt_i2c_read/write、xpondrv_i2c_read/write、fpp_cpld_i2c_*等，但字符串无ux3326/bosa；i2c相关上下文为optical module offline/read Trx Info/寄存器0x7b..0x7f、0xc1、0xb5，邻近handleOnuTxRssi/checkOnuSupportCpl，属上游ONU光模块DDM遥测/通用诊断，不能当UX3326旁路。
- miniolt_i2c符号地址反汇编呈函数尾片段，需校正地址/指令集后才可判断，不作功能断言。仅离线扫描，未执行xpondrv/操作硬件；官方在线，G1610尚未接入。

## 全局模块/FPGA字段再排查：仅UX3326.ko+bspdriver引用BOB，无第三控制驱动（FINDINGS §52）

- 扫描全部extracted/kmodule/*.ko：只有UX3326.ko(35,488B)与bspdriver.ko(133,280B)含UX3326/bsp_ux3326_reset/BOB_CHIP_RESET/i2c1-0/bob_i2c1；其它vendor模块无引用。
- FPP regdb无UX3326/BOB字段；仅通用PONMAC光复位opt_rst_*（#869/#1132/#1598/#1599等，含未验证区），属上游PON光学框架，不能当BOB复位写。已验证寄存器表亦无BOB标识。
- 结论：唯一已知UX3326访问=bspdriver标准I2C1；名义reset raw52=mux SPIFC非GPIO。未找到第三驱动或安全公开FPGA复位字段；下一步静态UX3326.ko完整初始化/无reset工作条件及vendor i2c1安全路由。仅离线，未操作硬件；官方在线，G1610尚未接入。

## UX3326.ko反汇编：init_module不调用reset，默认释放后直接探测；func_reset仅ioctl路径（FINDINGS §53）

- init_module@0x223c：安装函数指针，delay常量0x418958循环11次约11ms，随后bob_i2c1_reads_UX3326(addr参数0xffffffc0,1字节)——无bsp_ux3326_reset调用、无GPIO。读取<0或首字节0xff→错误并bob_exit_iicmux返回-1；否则init_UX3326成功才register_chrdev(0xa3)。
- init_UX3326@0x1e54：memset、ReadConfigFile(1344B/0x540)、CRC/比较、条件save/WriteConfigFile，随后bob_i2c1_writes_UX3326(addr -64,w1=0,stackbuf,len0x28)。func_reload_data可重调init_UX3326。
- func_reset@0xe00：bsp_ux3326_reset(1)→11×__const_udelay(0x418958)约11ms→reset(0)，清响应首字节并copy0x108给用户；不查reset返回值。仅ioctl路径，init_module不自动调它；raw52 mux=SPIFC已证GPIO位无效。真正阻塞init的是标准I2C1@14f04000未注册/引脚Vcore PWM冲突，而非必须先reset。仅离线反汇编，未加载vendor模块/操作硬件；官方在线，G1610尚未接入。

## 阶段2C结论（Round38，FINDINGS §54）：被核心供电复用阻塞，目标未完成

- 证据链：RAM-only终版initramfs可启动且DONE=1；raw52实测mux1=SPIFC非GPIO；vendor UX3326唯一入口=标准adapter1的两个client(i2c1-0@0x60/i2c1-1@0x54)，init无需先reset直接探测；vendor i2c1 pins p0-9/p0-10却与上游确认的A53 vcc0v8_a53 Buck PWM反馈冲突，HIGH可触发PMIC UVLO硬复位，驱动拒绝mux写。rootfs/全部kmodule/FPGA regdb/xpondrv均无安全备用访问/复位驱动/BOB专用FPGA字段。
- 在新增硬件资料（安全隔离/分时I2C1证据、原理图/早期mux配置或其它物理接口）前，不再重复纯软件重启或高风险mux/激光试验。官方持久ZWRT在线、Flash未改、G1610尚未接入；完整证据见FINDINGS §1–54与logs。

## 重大纠偏 + RAM14 实机只读成功（FINDINGS §55–56）

- 离线重新核对原厂 U-Boot/内核发现：`zte_gpio_init` 与 U-Boot 板级初始化均把 `current_board+0x2c` 的 6 个 pinmux 字写入 `0x10e20000`；G7615 V1（VID59）word0=`1e00c8e7`，p0-9/p0-10 均为 mux0。原厂 DTB `i2c1-pins` 的 mux 值正是 0；U-Boot PWM 命令直接代码证明 p0-9 mux1=PWM0、p0-10 mux1=PWM1(VCC0V8_A53)、p0-13 mux2=PWM2。正常 `bootcmd` 不调用 pwm 命令，原厂内核也未注册标准 pinctrl 驱动。故原厂运行时 p0-9/p0-10 是 **I2C1**，不是 PWM；核心电压依赖固定/硬件默认值。
- RAM14 新 initramfs 只在 DTB 增加 `&i2c1 { status="okay"; };`（不加 pinctrl-0），SHA256 `f7005c59…339f8d`。RAM 启动后 `/dev/i2c-1` 注册为 `zx279133-i2c (14f04000.i2c)`，100 kHz；pinctrl-handles 无 `14f04000.i2c`，word0 前后均为 `1e00c8e7`。
- `g7615_i2c_tool` 纯读：0x60 每次 ACK；读 reg0x00–0x37（vendor `func_read_regs` 合法范围）得到结构化 56 字节：`00 80 00… 01 f7 9a 08 40 48 22 60 8c 7f 7f … 00 7f 4c c0 89 …`。未写 UX3326 配置、未开激光；0x54 仅首轮 ACK，后续无 ACK/NXIO，暂未确认；宽范围扫地址会出现 -110 timeout，不宜重复。
- 测试后重启回官方 ZWRT，`overlayfs`、`r0-b3bbdd6`，所有 RAM 模块/设备均消失；Flash 未改、G1610 未接入。证据目录 `logs/ram14-20261227/`。
