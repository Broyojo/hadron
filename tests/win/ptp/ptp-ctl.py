#!/usr/bin/env python3
"""Sends commands to usbredir-ptp.py's control port and waits for each to be played.
Usage: ptp-ctl.py [--port 47900] 'swipe 30 300' 'wait 1000' ...   (or commands on stdin)"""
import socket
import sys

args = sys.argv[1:]
port = 47900
if args[:1] == ['--port']:
    port, args = int(args[1]), args[2:]
commands = args or [line.strip() for line in sys.stdin if line.strip()]
s = socket.create_connection(('127.0.0.1', port))
f = s.makefile('rw')
for c in commands:
    f.write(c + '\n')
    f.flush()
    print(c, '->', f.readline().strip(), flush=True)
s.close()
