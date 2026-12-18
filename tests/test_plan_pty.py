#!/usr/bin/env python3
"""Replay the transcript's cursor operations against a fixed-height PTY screen."""
import errno
import fcntl
import os
import pty
import re
import select
import struct
import subprocess
import sys
import tempfile
import termios
import time


def screen(output, height, width):
    rows = [''] * height
    y = x = 0
    saved = (0, 0)
    for match in re.finditer(r'\x1b\[([0-9?;]*)([A-Za-z])|\x1b([78])|([\s\S])', output):
        args, command, save, char = match.groups()
        if save == '7':
            saved = (x, y)
        elif save == '8':
            x, y = saved
        elif command in ('A', 'B', 'G'):
            n = int(args or '1')
            if command == 'G':
                x = n - 1
            else:
                y = max(0, min(height - 1, y + (n if command == 'B' else -n)))
        elif command == 'K':
            assert args == '2', match[0]
            rows[y] = ''
        elif command:
            assert command in ('h', 'l', 'm'), match[0]
        elif char == '\r':
            x = 0
        elif char == '\n':
            if y == height - 1:
                rows = rows[1:] + ['']
            else:
                y += 1
        elif char >= ' ':
            assert x < width, (x, y, rows[y])
            row = rows[y].ljust(x)
            rows[y] = row[:x] + char + row[x + 1:]
            x += 1
    return rows


def pty_output(env, height=30, width=80, reply=None):
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', height, width, 0, 0))
    proc = subprocess.Popen([sys.argv[1]], stdin=slave, stdout=slave, stderr=slave, env=env)
    os.close(slave)
    output = bytearray()
    deadline = time.monotonic() + 5
    try:
        while select.select([master], [], [], max(0, deadline - time.monotonic()))[0]:
            try:
                chunk = os.read(master, 65536)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
                break
            if not chunk:
                break
            output.extend(chunk)
            if reply and reply[0] in output:
                os.write(master, reply[1])
                reply = None
        assert proc.wait(timeout=1) == 0, bytes(output)
        return output.decode()
    finally:
        os.close(master)
        if proc.poll() is None:
            proc.kill()
            proc.wait()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as home:
        env = {**os.environ, 'HOME': home, 'TERM': 'xterm'}
        env.pop('CLAY_PTY_ABORT', None)
        env.pop('CLAY_PTY_TALL', None)
        tall = pty_output({**env, 'CLAY_PTY_TALL': '1'}, height=8, width=24)
        assert '  … +2' in tall and 'Fifth' not in tall and 'Sixth' not in tall, tall
        assert 'First step with a …' in tall, tall
        for abort in (False, True):
            output = pty_output({**env, 'CLAY_PTY_ABORT': '1'} if abort else env)
            assert 'Build · Reading: fixture.txt' in output, output
            assert '0/4 complete' in output and '  … +2' in output, output
            rows = screen(output, 30, 80)
            assert sum('Release checklist' in row for row in rows) == 1, rows
            for text in ('1/3 complete · 1 failed · 1 skipped', '✓ Build',
                         '✗ Deploy', '- Notify', 'Intermediate answer',
                         'Second response line', 'AFTER TURN',
                         'Operation aborted by user.' if abort else 'Final answer intact'):
                assert any(text in row for row in rows), (text, rows)
            assert not any('Build ·' in row for row in rows), rows
        piped = subprocess.run([sys.argv[1]], stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               env=env, check=True, timeout=5).stdout.decode()
        assert '\x1b' not in piped, piped
        for text in ('0/3 complete', '1/3 complete · 1 failed · 1 skipped', '✗ Deploy', 'AFTER TURN'):
            assert text in piped, (text, piped)
    print('plan PTY tests passed')
