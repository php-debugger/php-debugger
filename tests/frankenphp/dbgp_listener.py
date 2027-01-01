#!/usr/bin/env python3
"""Minimal DBGp listener, used by run-worker-tests.sh and for manual probing.

On accept:
  1. Read init packet.
  2. breakpoint_set on lib.php line 4 (`$a = $iter * 2;`).
  3. run.
  4. Print any subsequent <response> packets until disconnect.

DBGp framing: <length>\0<xml>\0
"""
import os
import socket
import sys
import threading
import time

HOST = "0.0.0.0"
PORT = int(os.environ.get("DBGP_PORT", "9003"))
# What to break on. A line breakpoint is served by the statement handler; a
# call breakpoint is served by the observer's begin handler, so the two cover
# different halves of the plumbing. Empty means: set no breakpoint, step
# once and then run.
BREAKPOINT = os.environ.get("DBGP_BREAKPOINT", "-t line -f file:///app/lib.php -n 4")

def read_packet(sock):
    """Read one DBGp packet: length\\0xml\\0."""
    length_buf = b""
    while True:
        ch = sock.recv(1)
        if not ch:
            return None
        if ch == b"\x00":
            break
        length_buf += ch
    length = int(length_buf)
    data = b""
    while len(data) < length:
        chunk = sock.recv(length - len(data))
        if not chunk:
            return None
        data += chunk
    trailing = sock.recv(1)
    if trailing != b"\x00":
        print(f"!! expected null terminator got {trailing!r}", flush=True)
    return data.decode("utf-8", errors="replace")

def send(sock, cmd):
    sock.sendall(cmd.encode("utf-8") + b"\x00")
    print(f">>> {cmd}", flush=True)

def handle_one(conn, addr, label):
    print(f"[{label}] connected from {addr}", flush=True)
    init = read_packet(conn)
    print(f"<<< init: {init}", flush=True)
    if init is None:
        print(f"[{label}] disconnected", flush=True)
        return

    txn = 1
    if BREAKPOINT:
        send(conn, f"breakpoint_set -i {txn} {BREAKPOINT}")
        txn += 1
        resp = read_packet(conn)
        print(f"<<< {resp}", flush=True)
    else:
        # Stop inside the handler first, so that 'run' turns the observer and
        # the statement handler off part-way through a call
        send(conn, f"step_into -i {txn}")
        txn += 1
        resp = read_packet(conn)
        print(f"<<< {resp}", flush=True)

    send(conn, f"run -i {txn}")
    txn += 1
    while True:
        resp = read_packet(conn)
        if resp is None:
            print(f"[{label}] disconnected", flush=True)
            return
        print(f"<<< {resp}", flush=True)
        if "status=\"break\"" in resp:
            print(f"!!! BREAKPOINT HIT in [{label}]", flush=True)
            # The stack is built by the observer handlers, which are a
            # separate mechanism from the statement handler that fires the
            # breakpoint. Ask for it so a regression in either shows up.
            send(conn, f"stack_get -i {txn}")
            txn += 1
            stack = read_packet(conn)
            print(f"<<< {stack}", flush=True)
            if stack and 'where="workload"' in stack:
                print(f"!!! STACK OK in [{label}]", flush=True)
            send(conn, f"run -i {txn}")
            txn += 1
        elif "status=\"stopping\"" in resp or "status=\"stopped\"" in resp:
            send(conn, f"stop -i {txn}")
            txn += 1
            return

def main():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((HOST, PORT))
    s.listen(8)
    print(f"listening on {HOST}:{PORT}", flush=True)
    n = 0
    while True:
        conn, addr = s.accept()
        n += 1
        label = f"conn#{n}"
        t = threading.Thread(target=handle_one, args=(conn, addr, label), daemon=True)
        t.start()

if __name__ == "__main__":
    main()
