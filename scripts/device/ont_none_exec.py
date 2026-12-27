#!/usr/bin/env python3
"""Run commands on the G7615 using SSH 'none' auth (first boot, empty root password)."""
import os
import sys

import paramiko

host = os.environ.get("ONT_HOST", "192.168.1.1")
cmd = " ".join(sys.argv[1:])
t = paramiko.Transport((host, 22))
t.start_client(timeout=8)
t.auth_none("root")
ch = t.open_session(timeout=10)
ch.exec_command(cmd)
ch.settimeout(30)
out = b""
while True:
    try:
        data = ch.recv(65536)
    except Exception:
        break
    if not data:
        break
    out += data
err = b""
if ch.recv_stderr_ready():
    err = ch.recv_stderr(65536)
rc = ch.recv_exit_status()
sys.stdout.write(out.decode("utf-8", "replace"))
if err:
    sys.stdout.write("\n[stderr]\n" + err.decode("utf-8", "replace"))
sys.stdout.write("\n[none_ssh_rc=%d]\n" % rc)
t.close()
