# Helper scripts

- `device/ont_none_exec.py`：首次启动 root 密码为空时，通过 SSH `none` 认证执行命令（需 `pip install paramiko`）。
- `device/set_root_pw_none.py`：首次启动后通过 `none` 认证调用 `passwd root` 设置密码，密码从环境变量 `ONT_SSH_PASS` 读取，不写入脚本。
- `ui_screenshot.js`：用无头 Edge 渲染并截图 LuCI FTTR 三个页面，默认目标 `192.168.1.1`，需要设置 `ONT_SSH_PASS`；仅作为页面回归测试参考。

这些脚本带有开发环境假设（设备地址、浏览器路径等），使用前请按实际环境调整，不要把真实密码/token 写入仓库。
