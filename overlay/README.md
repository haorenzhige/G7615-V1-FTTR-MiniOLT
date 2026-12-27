# overlay/

这里的文件对应 G7615 V1 mini-OLT 需要加入 ZWRT 根文件系统的文本文件：

- `etc/config/g7615_miniolt`：下行 mini-OLT 服务开关（默认 `enabled=1, auto_bridge=1`）
- `etc/config/zte_fttr`：LuCI FTTR 页面默认配置（默认型号 `ZTE G1610`）
- `etc/init.d/g7615-miniolt`、`etc/init.d/g7615-fttr-ui`
- `etc/rc.d/S99g7615-miniolt`、`etc/rc.d/S98g7615-fttr-ui`（init 开机软链）
- `etc/hotplug.d/iface/90-g7615-miniolt`、`etc/uci-defaults/99-g7615-miniolt`
- `etc/g7615-miniolt.version`
- `usr/sbin/g7615-miniolt-supervisor`、`g7615-fttr-statusd`、`g7615-fttr-scan`
- `usr/share/luci/menu.d/luci-app-zte-fttr.json`
- `usr/share/rpcd/acl.d/luci-app-zte-fttr.json`
- `usr/share/rpcd/ucode/luci.zte_fttr`
- `www/luci-static/resources/zte-fttr/{api.js,zte-fttr.css}`
- `www/luci-static/resources/view/zte-fttr/{overview.js,provision.js,optical.js}`

把这些文件合并到 `target/linux/zte/base-files/`（本仓库最终测试固件的做法）或顶层 `files/` 都可以；构建说明见 `docs/BUILDING.md`。

## 不在此目录中的必需文件

完整固件还需要以下内容，它们要么由源码编译、要么来自使用者的原厂设备：

- `xpondrv`、`minioltdebug`、`lib/`：ZWRT 原厂 G7615 V1 运行时（闭源，不随本仓库分发）；
- `fpga_firmware_zg.bin`：XC7A100T 位流（从使用者的原厂固件中提取）；
- `src/kernel/` 编译产生的 `.ko`；
- `src/tools/` 编译产生的 AArch64 可执行文件；
- 本机 `mtd2` 中的 UX3326 校准数据：**无需也不应预置**，开机时由 `g7615_miniolt_cal_extract` 从本机读取。
