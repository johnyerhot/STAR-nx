#!/usr/bin/env python3
"""Remote test runs on the Switch (switch/README.md, "Remote test runs").

Sends STAR.nro to star-loader.nro on the Switch, which starts it with the given arguments, then follows the run's
network log (netlog.txt on the SD card points at a TCP listener that writes session-*.log files into --logs) and, for a
--bench run, prints the speed over the measured seconds and the profile.

  python3 -I switch/bench.py <switch-ip> --nro build-switch/bin/STAR.nro --bench 60 --walk
  python3 -I switch/bench.py <switch-ip> --bench 60      (the STAR.nro already on the Switch)
"""
import argparse
import os
import re
import socket
import sys
import time

PORT = 28771


def send(ip, nro, star_args):
    data = open(nro, 'rb').read() if nro else b''
    syms_path = os.path.join(os.path.dirname(nro), 'prof_syms.txt') if nro else None
    syms = open(syms_path, 'rb').read() if syms_path and os.path.exists(syms_path) else b''
    if nro and not syms:
        # the Switch then keeps the prof_syms.txt of an earlier run: the profile names the wrong functions
        print('warning: no prof_syms.txt next to %s; the profile will use stale symbols' % nro, file=sys.stderr)
    with socket.create_connection((ip, PORT), timeout=30) as s:
        s.sendall(('STARRUN %d %d %s\n' % (len(data), len(syms), ' '.join(star_args))).encode())
        s.sendall(data)
        s.sendall(syms)
        s.settimeout(60)
        reply = s.recv(16)
    if not reply.startswith(b'OK'):
        sys.exit('the loader did not accept the build: %r' % reply)


def put(ip, local, remote):
    """One file to sdmc:/switch/<remote> through the loader (STARFILE); the loader goes on waiting."""
    size = os.path.getsize(local)
    with socket.create_connection((ip, PORT), timeout=30) as s, open(local, 'rb') as f:
        s.sendall(('STARFILE %d %s\n' % (size, remote)).encode())
        sent = 0
        while True:  # streamed: a disc image does not have to fit in memory
            chunk = f.read(1 << 20)
            if not chunk:
                break
            s.sendall(chunk)
            sent += len(chunk)
            if size >= 64 << 20 and sent % (128 << 20) < (1 << 20):
                print('  %s: %d of %d MB' % (remote, sent >> 20, size >> 20), flush=True)
        s.settimeout(120)
        reply = s.recv(16)
    if not reply.startswith(b'OK'):
        sys.exit('the loader did not take %s: %r' % (remote, reply))


def _reply_line(s):
    line = b''
    while not line.endswith(b'\n'):
        c = s.recv(1)
        if not c:
            break
        line += c
    return line.decode(errors='replace').strip()


def get(ip, remote, local):
    """sdmc:/switch/<remote> into <local> through the loader (STARGET); the loader goes on waiting."""
    with socket.create_connection((ip, PORT), timeout=30) as s:
        s.sendall(('STARGET %s\n' % remote).encode())
        head = _reply_line(s)
        if not head.startswith('SIZE '):
            sys.exit('the loader could not send %s: %r' % (remote, head))
        size = int(head[5:])
        got = 0
        with open(local + '.part', 'wb') as f:
            while got < size:
                chunk = s.recv(min(1 << 20, size - got))
                if not chunk:
                    break
                f.write(chunk)
                got += len(chunk)
    if got != size:
        os.remove(local + '.part')
        sys.exit('%s: connection lost after %d of %d bytes' % (remote, got, size))
    os.replace(local + '.part', local)


def listing(ip, remote):
    """[(bytes or -1 for a folder, name)] of sdmc:/switch/<remote> (STARLIST)."""
    with socket.create_connection((ip, PORT), timeout=30) as s:
        s.sendall(('STARLIST %s\n' % remote).encode())
        out = []
        while True:
            line = _reply_line(s)
            if line in ('END', 'ERR', ''):
                return out
            size, _, name = line.partition(' ')
            out.append((int(size), name))


def get_tree(ip, remote_dir, local_dir):
    os.makedirs(local_dir, exist_ok=True)
    for size, name in listing(ip, remote_dir):
        if size == -1:
            get_tree(ip, remote_dir + '/' + name, os.path.join(local_dir, name))
        elif size >= 0:
            get(ip, remote_dir + '/' + name, os.path.join(local_dir, name))


def put_tree(ip, local_dir, remote_dir):
    for root, _, files in os.walk(local_dir):
        for f in sorted(files):
            path = os.path.join(root, f)
            put(ip, path, remote_dir + '/' + os.path.relpath(path, local_dir).replace(os.sep, '/'))


def newest_log(folder, after):
    logs = [os.path.join(folder, f) for f in os.listdir(folder) if f.startswith('session-') and f.endswith('.log')]
    logs = [f for f in logs if os.path.getmtime(f) >= after]
    return max(logs, key=os.path.getmtime) if logs else None


def summary(text):
    lines = text.splitlines()
    try:
        start = next(i for i, l in enumerate(lines) if l.startswith('[bench] measuring start'))
        end = next(i for i, l in enumerate(lines) if l.startswith('[bench] measuring end'))
    except StopIteration:
        return 'no measured window in the log'
    fields = flips = slept = windows = 0
    for l in lines[start:end]:
        m = re.search(r'\[vblank-stats\] t=([\d.]+) fields=(\d+) (?:flips=(\d+) )?.* slept (\d+) ms', l)
        if m:
            fields += int(m.group(2))
            flips += int(m.group(3) or 0)
            slept += int(m.group(4))
            windows += 1
    out = []
    if windows:
        secs = windows * 2.0
        out.append('speed: %.1f fields/s of 59.94 = %.0f%% (%d windows); game frames (display flips) %.1f/s; EE slept %.0f ms/s' %
                   (fields / secs, 100 * fields / secs / 59.94, windows, flips / secs, slept / secs))
    prof, on = [], False
    for l in lines[end:]:
        if l.startswith('[prof] ---- bench'):
            on = True
        elif on and l.startswith('[prof]'):
            prof.append(l)
        elif on and l.startswith('[bench] done'):
            break
    shown, per = [], 0
    for l in prof:
        if re.match(r'\[prof\] thread', l):
            per = 0
            shown.append(l)
        elif per < 10:
            shown.append(l[:200])
            per += 1
    return '\n'.join(out + shown)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('ip')
    p.add_argument('--nro', help='send this STAR.nro (default: run the one on the Switch)')
    p.add_argument('--bench', type=int, default=60)
    p.add_argument('--load-at', type=int, default=10)
    p.add_argument('--back', action='store_true', help='walk slowly back the whole time (half the left stick)')
    p.add_argument('--strafe', action='store_true', help='the left stick left 2 s, right 2 s')
    p.add_argument('--walk', action='store_true')
    p.add_argument('--lag', action='store_true', help='input lag: 2 s still, turn right 1 s, 2 s still, turn left 1 s (logged)')
    p.add_argument('--lag-right', action='store_true', help='input lag, right turns only: 2 s still, turn right 1 s (logged)')
    p.add_argument('--lag-left', action='store_true', help='input lag, left turns only: 2 s still, turn left 1 s (logged)')
    p.add_argument('--turn', action='store_true', help='turn slowly right 3 s, left 3 s, a step forward and back (right stick half way)')
    p.add_argument('--press', action='append', type=int, default=[], metavar='S',
                   help='press Circle S seconds after the start (several allowed; from the boot: --load-at -1 --press 8)')
    p.add_argument('--env', action='append', default=[], help='NAME=VALUE for the run (several allowed)')
    p.add_argument('--logs', default=os.environ.get('STAR_NETLOGS', 'netlogs'))
    p.add_argument('--put', action='append', default=[], metavar='LOCAL:REMOTE',
                   help='copy a file or folder to sdmc:/switch/REMOTE first (several allowed)')
    p.add_argument('--put-only', action='store_true', help='only copy the --put files, start nothing')
    p.add_argument('--get', action='append', default=[], metavar='REMOTE:LOCAL',
                   help='copy sdmc:/switch/REMOTE (a file, or a folder with its contents) here, then start nothing')
    p.add_argument('--ls', action='append', default=[], metavar='REMOTE', help='list sdmc:/switch/REMOTE, then start nothing')
    a = p.parse_args()
    for remote in a.ls:
        for size, name in listing(a.ip, remote):
            print('%12s  %s' % ('<dir>' if size == -1 else size, name))
    for item in a.get:
        remote, local = item.split(':', 1)
        entries = listing(a.ip, remote)
        if entries:  # a folder
            get_tree(a.ip, remote, local)
        else:
            get(a.ip, remote, local)
        print('got', 'sdmc:/switch/' + remote, '->', local, flush=True)
    if a.ls or a.get:
        return
    for item in a.put:
        local, remote = item.rsplit(':', 1)
        (put_tree if os.path.isdir(local) else put)(a.ip, local, remote)
        print('put', local, '->', 'sdmc:/switch/' + remote, flush=True)
    if a.put_only:
        return
    star_args = ['--bench', str(a.bench), '--load-at', str(a.load_at)] + (['--walk'] if a.walk else []) + (['--back'] if a.back else []) + (['--strafe'] if a.strafe else []) + (['--turn'] if a.turn else []) + (['--lag'] if a.lag else []) + (['--lag-right'] if a.lag_right else []) + (['--lag-left'] if a.lag_left else [])
    for s in a.press:
        star_args += ['--press', str(s)]
    for e in a.env:
        star_args += ['--env', e]
    sent = time.time()
    send(a.ip, a.nro, star_args)
    print('sent; waiting for the run (%d s)...' % (a.load_at + 8 + a.bench), flush=True)
    deadline = sent + a.load_at + a.bench + 150
    log = None
    while time.time() < deadline:
        time.sleep(3)
        log = log or newest_log(a.logs, sent)
        if log and '[bench] done' in open(log, errors='replace').read():
            break
    if not log:
        sys.exit('no log arrived (is netlog.txt on the SD card, and the listener running?)')
    print('log:', log)
    print(summary(open(log, errors='replace').read()))


if __name__ == '__main__':
    main()
