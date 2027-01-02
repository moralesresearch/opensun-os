#!/usr/bin/env python3
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""Starts the live image in QEMU, installs with the graphical installer's test
mode, and starts the installed disk. Everything goes over the serial line.

  boot.py ISO OUTPUT_FOLDER [bios|uefi [whole|beside|keep]]

beside: next to another system; keep: into the pool of OpenSun OS 1.
"""
import json, os, re, socket, subprocess, sys, time

iso, out, firmware = sys.argv[1], sys.argv[2], (sys.argv[3:] or ['bios'])[0]
way = (sys.argv[4:] or ['whole'])[0]
os.makedirs(out, exist_ok=True)
PASSWORD = 'opensun-test'


class Machine:
    def __init__(self, name, *args):
        self.name, self.text = name, ''
        self.log = open(f'{out}/{name}.log', 'wb')
        ser, qmp = f'/tmp/{name}.ser', f'/tmp/{name}.qmp'
        for p in (ser, qmp):
            if os.path.exists(p):
                os.unlink(p)
        if firmware == 'uefi':
            subprocess.run(['cp', '-n', '/usr/share/OVMF/OVMF_VARS_4M.fd', f'{out}/vars.fd'])
            args = ('-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd',
                    '-drive', f'if=pflash,format=raw,file={out}/vars.fd') + args
        self.p = subprocess.Popen(['qemu-system-x86_64', '-enable-kvm', '-cpu', 'host', '-smp', '4', '-m', '8192', '-machine', 'q35',
                                   '-display', 'none', '-vga', 'std', '-usb', '-device', 'usb-tablet',
                                   '-serial', f'unix:{ser},server=on,wait=off', '-qmp', f'unix:{qmp},server=on,wait=off',
                                   '-netdev', 'user,id=n', '-device', 'e1000,netdev=n', *args])
        time.sleep(2)
        self.ser, self.qmp = socket.socket(socket.AF_UNIX), socket.socket(socket.AF_UNIX)
        self.ser.connect(ser); self.qmp.connect(qmp); self.ser.settimeout(1)
        self.qf = self.qmp.makefile('r'); self.qf.readline(); self.q('qmp_capabilities')

    def q(self, cmd, **args):
        self.qmp.sendall((json.dumps({'execute': cmd, 'arguments': args}) + '\n').encode())
        while True:
            r = json.loads(self.qf.readline())
            if 'return' in r or 'error' in r:
                return r

    def shot(self, what):
        ppm = f'/tmp/{self.name}-{what}.ppm'
        self.q('screendump', filename=ppm)
        time.sleep(1)
        subprocess.run(['convert', ppm, f'{out}/{self.name}-{what}.png'])
        print(f'picture: {self.name}-{what}', flush=True)

    def read(self):
        try:
            d = self.ser.recv(65536)
        except (TimeoutError, socket.timeout):
            return
        self.log.write(d); self.log.flush()
        self.text += d.decode(errors='replace')

    def wait(self, pattern, seconds, every=None):
        """Read until PATTERN; EVERY takes a picture each so many seconds."""
        end, pic, n = time.time() + seconds, time.time() + (every or 1e9), 0
        while time.time() < end and self.p.poll() is None:
            m = re.search(pattern, self.text)
            if m:
                got, self.text = self.text[:m.end()], self.text[m.end():]
                return got
            if time.time() > pic:
                n += 1; self.shot(f'wait{n:02}'); pic = time.time() + every
            self.read()
        return None

    def send(self, s):
        for c in s:                                # the line drops characters sent in a burst
            self.ser.sendall(c.encode()); time.sleep(0.01)

    def sign_in(self, seconds):
        if self.wait(r'login: ', seconds, 60) is None:
            return False
        time.sleep(3)
        self.send('root\r')
        self.wait('assword:', 60)
        self.send(PASSWORD + '\r')
        if self.wait(r'[#$] ', 60) is None:
            return False
        self.run('PS1=; stty -echo; export TERM=dumb PAGER=cat')
        return True

    def run(self, cmd, seconds=60):
        self.text = ''
        self.send(f'{cmd}; echo "=END"$?=\r')
        got = self.wait(r'=END\d+=', seconds) or '(no answer)\n' + self.text
        print(f'\n[{self.name}] # {cmd}\n{got}', flush=True)
        return got

    def end(self):
        self.q('quit'); self.p.wait(30)


disk = f'{out}/disk.raw'
subprocess.run(['truncate', '-s', '40G', disk])
if way != 'whole':
    subprocess.run(['sudo', 'bash', f'{os.path.dirname(os.path.abspath(__file__))}/disks.sh', way, 'fill', disk], check=True)
hd = ('-drive', f'file={disk},format=raw,if=none,id=d', '-device', 'ahci,id=a', '-device', 'ide-hd,drive=d,bus=a.0')
m = Machine('live', '-cdrom', iso, '-boot', 'd', *hd)
ok = m.sign_in(900)
print('LIVE: ' + ('signed in on the serial line' if ok else 'NO SIGN-IN'), flush=True)
m.shot('console')
if ok:
    time.sleep(60)
    for c in ('uname -a; df -h; prtconf | head -3', 'svcs -xv | head -80', 'svcs -a | grep -vE "^disabled|legacy" | grep -v "^online" | head -40',
              'ps -ef | tail -40', 'tail -30 /var/svc/log/*lightdm*', 'tail -40 /var/log/lightdm/lightdm.log', 'tail -30 /var/log/lightdm/x-0.log',
              'grep -E "EE|WW" /var/log/Xorg.0.log | head -40', 'tail -30 /liveuser/.xsession-errors', 'pkg list -H | wc -l; pkg list "desktop/*" | wc -l',
              'echo | format 2>&1 | head -20'):
        m.run(c)
    m.shot('desktop')
    d = m.run("echo | format 2>&1 | sed -n 's/^ *[0-9]*\\. \\(c[0-9td]*\\) .*/\\1/p' | head -1")
    d = re.search(r'c\d+(t\w+)?d\d+', d)
    if d:
        m.run("X=$(ls /var/run/lightdm/root/:0 /var/lib/lightdm/.Xauthority 2>/dev/null | head -1); export DISPLAY=:0 XAUTHORITY=$X XDG_DATA_DIRS=/opt/opensun/share:/opt/local/share; echo $X")
        m.run(f'VOLTOS_INSTALLER_TEST={d.group(0)} VOLTOS_INSTALLER_TEST_WAY={way} nohup /opt/opensun/bin/gui-install > /tmp/gui.log 2>&1 &')
        for i in range(120):
            time.sleep(15)
            if i % 4 == 1:
                m.shot(f'install{i:03}')
            r = m.run('cat /tmp/voltos-installer-test.result 2>/dev/null; tail -1 /tmp/install_log 2>/dev/null; pgrep gui-install >/dev/null || echo GONE')
            if re.search(r'^(ok|failed.*)|^GONE', r, re.M):
                break
        m.shot('installed')
        m.run('cat /tmp/gui.log | tail -30'); m.run('tail -150 /tmp/install_log', 120)
        m.run('zpool list; zfs list; beadm list'); m.run('sync; sync')
        if way == 'keep':
            m.run("zfs set mountpoint=/mnt/h rpool/export/home; zfs mount rpool/export/home; cd /mnt/h/abdon && ls -lan . && "
                  "for f in Documents/thesis .profile; do cksum $f; grep \" $f$\" sums; done; cd /; zfs unmount rpool/export/home; "
                  "zfs set mountpoint=/export/home rpool/export/home")
        m.run('zpool export rpool; true')
m.end()
if ok:
    m = Machine('installed', *hd)
    ok = m.sign_in(900)
    print('INSTALLED: ' + ('signed in on the serial line' if ok else 'no sign-in as root, which is as it should be; see the pictures'), flush=True)
    time.sleep(90); m.shot('screen')
    m.end()
if way != 'whole':
    subprocess.run(['sudo', 'bash', f'{os.path.dirname(os.path.abspath(__file__))}/disks.sh', way, 'check', disk])
