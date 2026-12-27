#!/usr/bin/env python3
"""Set the G7615 root password after a reset_data flash using SSH none auth."""
import os

import paramiko

pw = os.environ.get("ONT_SSH_PASS", "")
if not pw:
    raise SystemExit("ONT_SSH_PASS required")
if "'" in pw:
    raise SystemExit("single quote not supported in this helper")

host = os.environ.get("ONT_HOST", "192.168.1.1")
t = paramiko.Transport((host, 22))
t.start_client(timeout=8)
t.auth_none("root")
ch = t.open_session(timeout=10)
cmd = "printf '%s\\n%s\\n' '%s' '%s' | passwd root" % (pw, pw, pw, pw)
ch.exec_command(cmd)
ch.settimeout(15)
out = b""
while True:
    try:
        d = ch.recv(4096)
    except Exception:
        break
    if not d:
        break
    out += d
err = ch.recv_stderr(4096) if ch.recv_stderr_ready() else b""
rc = ch.recv_exit_status()
print(out.decode("utf-8", "replace") + err.decode("utf-8", "replace"))
print("passwd_rc=%d" % rc)
t.close()
