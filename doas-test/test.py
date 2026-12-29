# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""Asks doas for things as different people, over a terminal as a person would."""
import os, pty, pwd, re, select, signal, subprocess, sys, time

D, GOOD = '/opt/opensun/bin/doas', 'Correct-Horse-7'
bad = 0


def ask(user, argv, password=None, env={}):
    """Exit status, output, and whether a password was asked for."""
    pid, fd = pty.fork()
    if pid == 0:
        p = pwd.getpwnam(user)
        os.initgroups(user, p.pw_gid); os.setgid(p.pw_gid); os.setuid(p.pw_uid); os.chdir('/')
        os.execve(argv[0], argv, {'PATH': '/usr/bin:/bin:/opt/opensun/bin', 'HOME': p.pw_dir, 'USER': user, 'LOGNAME': user, 'SHELL': '/bin/bash', 'TERM': 'xterm', **env})
    out, asked, end = '', 0, time.time() + 25
    while time.time() < end:
        if not select.select([fd], [], [], 1)[0]:
            continue
        try:
            b = os.read(fd, 4096)
        except OSError:
            break
        if not b:
            break
        out += b.decode(errors='replace')
        if len(re.findall(r'assword[^\n]*: ', out)) > asked:
            asked += 1; time.sleep(.3)
            os.write(fd, ((password if password is not None else '') + '\n').encode())
    else:
        out += '[TIMED OUT]'; os.kill(pid, signal.SIGKILL)
    st = os.waitpid(pid, 0)[1]
    return os.waitstatus_to_exitcode(st), out.replace('\r', ''), asked


def check(name, ok, got):
    global bad
    bad += not ok
    print('doas:', 'ok  ' if ok else 'FAIL', name, '' if ok else repr(got), flush=True)


SHOW = 'id -u; id -un; echo "path=$PATH user=$USER ed=$EDITOR x=$XSECRET ld=$LD_PRELOAD"; pcred $$; ppriv $$; exit 7'
root = lambda r: r[0] == 0 and re.search(r'^0$', r[1], re.M)
r = ask('alice', [D, 'id', '-u'], GOOD); check('an administrator with the right password is root', root(r) and r[2] == 1, r)
r = ask('alice', [D, 'id', '-u'], 'wrong'); check('a wrong password is refused', r[0] == 1 and 'Authentication failed' in r[1] and not root(r), r)
r = ask('alice', [D, 'id', '-u'], ''); check('an empty answer is refused', r[0] == 1 and not root(r), r)
r = ask('bob', [D, 'id', '-u'], GOOD); check('someone else is refused without a question', r[0] == 1 and r[2] == 0 and 'not permitted' in r[1].lower() + ' not permitted' * ('Operation not' in r[1] or 'Not owner' in r[1]), r)
r = ask('carol', [D, 'id', '-u'], ''); check('an administrator without a password is refused', r[0] == 1 and not root(r), r)
r = ask('alice', [D, '-n', 'id', '-u'], GOOD); check('-n never asks', r[0] == 1 and r[2] == 0 and 'required' in r[1], r)
r = ask('alice', [D, 'sh', '-c', SHOW], GOOD, {'EDITOR': 'pico', 'XSECRET': 'yes', 'LD_PRELOAD': ''})
print(r[1]); check('exit status, PATH and variables', r[0] == 7 and 'path=/usr/bin:/usr/sbin:/sbin:/opt/opensun/bin:/opt/opensun/sbin user=root ed=pico x= ld=' in r[1], r)
d = pwd.getpwnam('dave')
r = ask('alice', [D, '-u', 'dave', 'sh', '-c', SHOW], GOOD); print(r[1])
check('as another person, nothing of root or of who asked is left', re.search(rf'e/r/suid={d.pw_uid}\s+e/r/sgid={d.pw_gid}\s*(groups={d.pw_gid})?\s*$', r[1], re.M)
      and not re.search(r'(P|E):.*(all|file_dac|proc_setid)', r[1]), r)
r = ask('alice', ['/opt/opensun/bin/sudo', '-u', 'dave', 'id', '-un'], GOOD); check('sudo hands over to doas', r[0] == 0 and 'dave' in r[1], r)
r = ask('alice', [D, 'nosuchcommand'], GOOD); check('an unknown command', r[0] == 1 and 'command not found' in r[1], r)
p = subprocess.run([D, 'id', '-u'], input=GOOD + '\n', capture_output=True, text=True, user='alice', extra_groups=[14], start_new_session=True)
check('without a terminal it is refused', p.returncode == 1 and p.stdout == '', p)
conf = open('/etc/doas.conf').read()
try:
    os.chmod('/etc/doas.conf', 0o666)
    r = ask('alice', [D, 'id', '-u'], GOOD); check('a configuration others can write is refused', r[0] == 1 and 'writable' in r[1], r)
    os.chmod('/etc/doas.conf', 0o400)
    open('/etc/doas.conf', 'a').write('permit nopass dave as root cmd id\n')
    r = ask('dave', [D, 'id', '-u']); check('a rule without password', root(r) and r[2] == 0, r)
    r = ask('dave', [D, 'sh', '-c', 'id -u']); check('... for its one command only', r[0] == 1 and not root(r), r)
finally:
    os.chmod('/etc/doas.conf', 0o600); open('/etc/doas.conf', 'w').write(conf); os.chmod('/etc/doas.conf', 0o400)
print(f'doas: {bad} failed'); sys.exit(bad > 0)
