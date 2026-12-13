#!/usr/bin/env python3
"""PC side of the wiiukit remote: drive a kit game running on a Wii U (or in Cemu,
or on the desktop) over the network. The game must have the remote switched on:
an empty file sd:/wiiu/wiiukit-remote on the console's SD card.

  remote.py [--host IP] COMMAND...

  find                     listen for a console announcing itself (UDP 4407), save its IP
  ping
  shot [FILE] [MAXW]       save the TV picture as PNG (default shots/remote-<time>.png, 960 wide)
  press BUTTON [MS]        a b x y plus minus l r up down left right ls rs
  button BUTTON down|up
  axis AXIS VALUE          lx ly rx ry zl zr, VALUE -1..1 (0 releases)
  key NAME down|up|press [MS]   SDL key names: Return Escape Left Space A ...
  touch X Y [MS]           tap at window pixel X,Y
  finger X Y [MS]          touch the GamePad screen at pixel X,Y (of 854x480)
  drag X0 Y0 X1 Y1 [MS]    drag a finger across the GamePad screen
  wait MS                  pause between commands
  log                      print the game's log lines since the last `log`
  set [NAME VALUE]         set a switch in the game (no args: list them). wkgl's:
                           stats 1 = log draws, vertices, GPU ms every 5 s; tiny 1 = clip
                           draws to 8x8 px; nofbo 1 = skip draws into framebuffer
                           objects (shadow maps); nodraw 1 = skip every draw
                           fullsync 1 = old swap (CPU and GPU take turns); res H = draw
                           at height H (720, 900...; 0 = screen's) and scale up
  put LOCAL PATH           write a file to sd:/wiiu/PATH (PATH sd:/... for the card's root,
                           e.g. sd:/install/NAME/... for WUP Installer GX2)
  get PATH LOCAL           read sd:/wiiu/PATH (or sd:/... from the card's root) into LOCAL
  rm PATH                  delete a file, or a folder with everything in it (same paths)
  push DIR APP             copy DIR (a build's wk_content) to sd:/wiiu/apps/APP/content,
                           only files changed since the last push (remembered in .wiiu-pushed)
  install DIR              copy a built project to the card (DIR/build-wiiu/sdcard/wiiu/apps/...),
                           only files changed since the last install. Needs a kit game with
                           the remote on, or the SD Installer app (installer/), running
  quit                     ask the game to exit
Several commands may be joined with ';' in one call:
  remote.py "press a; wait 500; shot title.png"
The host comes from --host, $WIIU_HOST, or the file .wiiu-host next to the kit (written by `find`).
"""
import os, socket, sys, time

KIT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST_FILE = os.path.join(KIT, '.wiiu-host')
PORT, ANNOUNCE_PORT = 4406, 4407


def find(timeout=8.0):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('', ANNOUNCE_PORT))
    s.settimeout(timeout)
    try:
        data, (ip, _) = s.recvfrom(256)
    except socket.timeout:
        sys.exit('no console announced itself within %.0f s (is the game running with the remote on?)' % timeout)
    open(HOST_FILE, 'w').write(ip + '\n')
    print(f'{ip}  {data.decode(errors="replace")}')
    return ip


class Conn:
    def __init__(self, host):
        self.host = host
        try:
            self.s = socket.create_connection((host, PORT), timeout=10)
        except OSError as e:
            sys.exit(f'cannot reach {host}:{PORT} ({e.strerror or e}): is the game running, with the remote '
                     'switched on (sd:/wiiu/wiiukit-remote), and on this network?')
        self.f = self.s.makefile('rb')

    def cmd(self, line):
        self.s.sendall((line + '\n').encode())
        head = self.f.readline().decode(errors='replace').strip()
        if not head:
            sys.exit('connection closed')
        word, _, rest = head.partition(' ')
        if word in ('png', 'log'):
            n = int(rest)
            data = self.f.read(n)
            return word, data
        if word == 'err':
            print('error:', rest, file=sys.stderr)
        return word, rest


def put(c, local, path):
    data = open(local, 'rb').read()
    # the console writes to the SD card at about 0.8 MB/s and stalls while it does:
    # allow 30 s plus 2 s a megabyte (a 56 MB file failed at the 10 s default)
    c.s.settimeout(30 + 2 * len(data) / (1024 * 1024))
    c.s.sendall(f'put {path} {len(data)}\n'.encode() + data)
    head = c.f.readline().decode(errors='replace').strip()
    c.s.settimeout(10)
    if not head.startswith('ok'):
        sys.exit(f'put {path}: {head}')


def get(c, path, local):
    c.s.sendall(f'get {path}\n'.encode())
    head = c.f.readline().decode(errors='replace').strip()
    if not head.startswith('ok '):
        sys.exit(f'get {path}: {head}')
    n = int(head.split()[1])
    data = c.f.read(n)
    if len(data) != n:
        sys.exit(f'get {path}: connection lost')
    open(local, 'wb').write(data)
    print(f'{local}: {n} bytes')


def sync(c, src, dest, key):
    """Put every file under SRC to sd:/wiiu/DEST/..., skipping the ones sent
    before unchanged (sha1s remembered in .wiiu-pushed under KEY)."""
    import hashlib, json
    state_file = os.path.join(KIT, '.wiiu-pushed')
    state = json.load(open(state_file)) if os.path.exists(state_file) else {}
    sent = state.setdefault(f'{key}@{c.host}', {})   # each console (and Cemu) has its own card
    n = total = 0
    for root, _, files in os.walk(src):
        for name in sorted(files):
            local = os.path.join(root, name)
            rel = os.path.relpath(local, src).replace(os.sep, '/')
            digest = hashlib.sha1(open(local, 'rb').read()).hexdigest()
            if sent.get(rel) == digest:
                continue
            put(c, local, f'{dest}/{rel}' if dest else rel)
            sent[rel] = digest
            n += 1
            total += os.path.getsize(local)
            json.dump(state, open(state_file, 'w'), indent=0)
    return n, total


def push(c, src, app):
    n, total = sync(c, src, f'apps/{app}/content', app)
    print(f'pushed {n} file(s), {total // 1024} KiB')


def install(c, src):
    # SRC: a project folder (its build-wiiu/sdcard/wiiu is used) or a folder laid out like sd:/wiiu
    for cand in (os.path.join(src, 'build-wiiu', 'sdcard', 'wiiu'), os.path.join(src, 'sdcard', 'wiiu'), src):
        if os.path.isdir(os.path.join(cand, 'apps')):
            src = cand
            break
    else:
        sys.exit(f'install: no apps/ folder under {src} (build the project first)')
    for app in sorted(os.listdir(os.path.join(src, 'apps'))):
        n, total = sync(c, os.path.join(src, 'apps', app), f'apps/{app}', f'install:{app}')
        print(f'{app}: sent {n} file(s), {total // 1024} KiB')
        c.cmd(f'note done: {app} installed ({n} file(s) sent, {total // 1024} KiB)')


def run(host, commands):
    c = None
    for raw in commands:
        parts = raw.split()
        if not parts:
            continue
        name, args = parts[0], parts[1:]
        if name == 'wait':
            time.sleep(int(args[0]) / 1000.0)
            continue
        if c is None:
            c = Conn(host)
        if name == 'put':
            put(c, args[0], args[1])
            continue
        if name == 'get':
            get(c, args[0], args[1])
            continue
        if name == 'push':
            push(c, args[0], args[1])
            continue
        if name == 'install':
            install(c, args[0])
            continue
        if name == 'shot':
            path = args[0] if args and not args[0].isdigit() else None
            maxw = next((a for a in args if a.isdigit()), '960')
            word, data = c.cmd(f'shot {maxw}')
            if word != 'png':
                continue
            if not path:
                os.makedirs(os.path.join(KIT, 'shots'), exist_ok=True)
                path = os.path.join(KIT, 'shots', time.strftime('remote-%Y%m%d-%H%M%S.png'))
            open(path, 'wb').write(data)
            print(path)
        elif name == 'log':
            word, data = c.cmd('log')
            sys.stdout.write(data.decode(errors='replace'))
        else:
            word, rest = c.cmd(raw.strip())
            if word == 'ok' and rest:
                print(rest)


def main():
    argv = sys.argv[1:]
    host = os.environ.get('WIIU_HOST')
    if len(argv) >= 2 and argv[0] == '--host':
        host, argv = argv[1], argv[2:]
    if not argv or argv[0] in ('-h', '--help', 'help'):
        print(__doc__)
        return
    if argv[0] == 'find':
        find()
        return
    if not host and os.path.exists(HOST_FILE):
        host = open(HOST_FILE).read().strip()
    if not host:
        host = find()
    run(host, ' '.join(argv).split(';'))


if __name__ == '__main__':
    main()
