#!/usr/bin/env bash
cd "/Users/zhangxin/Downloads/vibe_coding_wand/host-bridge" || exit 1
export PYTHONUTF8=1
export PYTHONIOENCODING=utf-8
nohup "/Users/zhangxin/Downloads/vibe_coding_wand/.venv/bin/python" -X utf8 -u "/Users/zhangxin/Downloads/vibe_coding_wand/host-bridge/main.py" --with-sogou-revival >/tmp/vibewand_host.log 2>&1 &
echo "Vibe Coding Wand Host Bridge started (PID $!). Log: /tmp/vibewand_host.log"
