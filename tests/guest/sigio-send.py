#!/usr/bin/env python3
"""Have the kernel send one signal with a positive si_code to a process (man7.org sigaction(2),
https://man7.org/linux/man-pages/man2/sigaction.2.html, and fcntl(2),
https://man7.org/linux/man-pages/man2/fcntl.2.html).

Usage: python3 -I tests/guest/sigio-send.py <pid> <signal name, e.g. INT>

kill(2) sends SI_USER (0); only the kernel writes a positive si_code for SIGINT, SIGHUP or
SIGTERM (a tty's ^C or hangup: SI_KERNEL). This uses the one such path a test can drive:
a pipe's read end owned by <pid> with O_ASYNC and F_SETSIG: a write to the pipe sends the
signal with si_code POLL_IN (1). The same path sent to this process first, and the code it
delivers checked: it must be > 0, or the test would pass with and without svc.cpp's fix.
Exit 0 sent, 1 refused.
"""
import fcntl
import os
import signal
import sys

F_SETSIG = 10  # <bits/fcntl-linux.h>; Python's fcntl module does not name it


def send(pid, sig):
    r, w = os.pipe()
    try:
        fcntl.fcntl(r, fcntl.F_SETOWN, pid)
        fcntl.fcntl(r, F_SETSIG, sig)
        fcntl.fcntl(r, fcntl.F_SETFL, os.O_ASYNC | os.O_NONBLOCK)
        os.write(w, b"x")
        # One signal only: the close of the write end would send a second one (POLL_IN again),
        # which then meets the default action that the first one's handler put back.
        fcntl.fcntl(r, fcntl.F_SETFL, os.O_NONBLOCK)
        fcntl.fcntl(r, fcntl.F_SETOWN, 0)
    finally:
        os.close(w)
        os.close(r)


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: sigio-send.py <pid> <signal name>")
    pid, sig = int(sys.argv[1]), getattr(signal, "SIG" + sys.argv[2])
    signal.pthread_sigmask(signal.SIG_BLOCK, [sig])
    send(os.getpid(), sig)
    info = signal.sigtimedwait([sig], 2.0)
    if info is None or info.si_code <= 0:
        print(f"sigio-send: the kernel's code for SIG{sys.argv[2]} is "
              f"{None if info is None else info.si_code}, not > 0", file=sys.stderr)
        sys.exit(1)
    send(pid, sig)
    print(f"sigio-send: SIG{sys.argv[2]} to {pid} with si_code {info.si_code}")


main()
