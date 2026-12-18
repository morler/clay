#!/usr/bin/env python3
"""Exercise subagent cancellation and branch progress using a real terminal."""
import os
import pty
import select
import signal
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_plan_pty import pty_output, screen

for scenario in ('double_escape', 'escape_sigint', 'late_escape', 'late_sigint'):
  master, slave = pty.openpty()
  with tempfile.TemporaryDirectory() as home:
      proc = subprocess.Popen([sys.argv[1]], stdin=slave, stdout=slave, stderr=slave,
                              env={**os.environ, 'HOME': home})
      output = bytearray()

      def wait_for(marker):
          deadline = time.monotonic() + 5
          while marker not in output:
              remaining = deadline - time.monotonic()
              if remaining <= 0 or not select.select([master], [], [], remaining)[0]:
                  raise AssertionError((marker, bytes(output)))
              output.extend(os.read(master, 65536))

      try:
          wait_for(b'READY')
          os.write(master, b'\x0f')
          time.sleep(0.3)
          assert proc.poll() is None and b'CANCELLED' not in output
          os.write(master, b'\x1b\x1b' if scenario == 'double_escape' else b'\x1b')
          if scenario == 'escape_sigint':
              os.kill(proc.pid, signal.SIGINT)
          wait_for(b'CANCELLED')
          if scenario == 'late_escape':
              os.write(master, b'\x1b')
          if scenario == 'late_sigint':
              os.kill(proc.pid, signal.SIGINT)
          wait_for(b'SECOND')
          wait_for(b'INPUT')
          os.write(master, b'x')
          wait_for(b'PRESERVED')
          assert proc.wait(timeout=5) == 0
      finally:
          if proc.poll() is None:
              proc.kill()
              proc.wait()
          os.close(master)
          os.close(slave)
with tempfile.TemporaryDirectory() as home:
    env = {**os.environ, 'HOME': home, 'TERM': 'xterm', 'NO_COLOR': '1',
           'CLAY_PTY_PROGRESS': '1'}
    output = pty_output(env)
    rows = screen(output, 30, 80)
    branches = [row.strip() for row in rows if ' branch' in row]
    assert len(branches) == 2, rows
    assert 'First branch' in branches[0] and 'Second branch' in branches[1], rows
    assert any(row.startswith('✓') and ' · read (' in row for row in branches), rows
    assert any(row.startswith('✗') and ' · grep (' in row for row in branches), rows
    assert any('● First branch' in line for line in output.splitlines()), output
    assert 'AFTER BATCH' in rows, rows

    env['CLAY_PTY_PERMISSION'] = '1'
    output = pty_output(env, width=55, reply=(b'Skip this call', b'\r'))
    rows = screen(output.replace('\x1b]9;Clay permission required: Read: fixture.txt\a', ''),
                  30, 55)
    for marker in ('Read: fixture.txt', '✓ Allowed once', 'AFTER BATCH'):
        assert any(marker in row for row in rows), rows
    assert max(i for i, row in enumerate(rows) if 'First branch' in row) > next(
        i for i, row in enumerate(rows) if '✓ Allowed once' in row), rows

    output = pty_output(env, width=36, reply=(b'Skip this call', b'1\n'))
    assert 'Allowed once' in output and 'AFTER BATCH' in output, output
print('subagent PTY tests passed')
