#!/usr/bin/env python3
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""Asks the disk service for what Disks and the file manager ask for, and looks
at the result with illumos's own programs."""
import os, subprocess, sys, time, traceback
from gi.repository import Gio, GLib

U = 'org.freedesktop.UDisks2'
MIB = 1 << 20
FAT, ZFS, ESP = ('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7', '6a898cc3-1dd2-11b2-99a6-080020736631',
                 'c12a7328-f81f-11d2-ba4b-00a0c93ec93b')
bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)


def ok(what, good, more=''):
    print(f"disks: {'ok' if good else 'FAIL'} {what}" + ('' if good and not more else f': {more}'), flush=True)
    return good


def call(path, iface, method, sig, *args, timeout=120000):
    v = bus.call_sync(U, path, iface if '.' in iface else f'{U}.{iface}', method, GLib.Variant(sig, args), None,
                      Gio.DBusCallFlags.NONE, timeout, None).unpack()
    return v[0] if v else None


def fails(what, wanted, f, *a, **k):
    try:
        r = f(*a, **k)
    except GLib.Error as e:
        return ok(what, wanted in e.message, e.message)
    return ok(what, False, f'it was allowed: {r}')


def sh(*cmd):
    p = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True)
    return (p.stdout + p.stderr).strip()


def objects():
    return call('/org/freedesktop/UDisks2', 'org.freedesktop.DBus.ObjectManager', 'GetManagedObjects', '()')


def text(v):
    return bytes(v).rstrip(b'\0').decode()


def dump(when):
    print(f'---- {when}')
    for p, i in sorted(objects().items()):
        print(p.removeprefix('/org/freedesktop/UDisks2/'), ' '.join(sorted(x.rsplit('.', 1)[1] for x in i)))
        for n, props in i.items():
            keep = {k: (text(v) if k in ('Device', 'PreferredDevice') else [text(m) for m in v] if k == 'MountPoints' else v)
                    for k, v in props.items() if v not in ('', [], '/', False, 0, 0.0, {})}
            print('   ', n.rsplit('.', 1)[1], keep)


def disk(size):
    for p, i in objects().items():
        b = i.get(f'{U}.Block')
        if b and b['Size'] == size and f'{U}.Partition' not in i:
            return p


def get(path, iface, prop, wanted=None, tries=30):
    for _ in range(tries):
        v = objects().get(path, {}).get(f'{U}.{iface}', {}).get(prop)
        if (v is not None) if wanted is None else v == wanted:
            break
        time.sleep(0.5)
    return v


def node(path):
    return text(get(path, 'Block', 'Device'))


def options(**k):
    return {n.replace('_', '-'): GLib.Variant('b' if isinstance(v, bool) else 's', v) for n, v in k.items()}


def fmt(path, kind, **k):
    call(path, 'Block', 'Format', '(sa{sv})', kind, options(**k))


def create(table, at, size, kind, name='', **k):
    return call(table, 'PartitionTable', 'CreatePartition', '(ttssa{sv})', at * MIB, size * MIB, kind, name, options(**k))


def mount(path):
    return call(path, 'Filesystem', 'Mount', '(a{sv})', {})


def umount(path):
    call(path, 'Filesystem', 'Unmount', '(a{sv})', {})


def use(what, path):
    """Mounts, writes, unmounts, mounts again, reads."""
    at = mount(path)
    ok(f'{what}: mounted', os.path.ismount(at), at)
    ok(f'{what}: shows where', [text(m) for m in get(path, 'Filesystem', 'MountPoints') or []] == [at])
    with open(f'{at}/hello.txt', 'w') as f:
        f.write('hello')
    st = os.stat(at)
    print('   ', sh('mount', '-v').count('\n'), oct(st.st_mode), st.st_uid)
    umount(path)
    ok(f'{what}: unmounted', not os.path.ismount(at))
    at = mount(path)
    ok(f'{what}: the file is still there', open(f'{at}/hello.txt').read() == 'hello')
    fails(f'{what}: no formatting while mounted', '', fmt, path, 'vfat')
    umount(path)


def gpt(d):
    fmt(d, 'gpt')
    ok('gpt: the new table shows', get(d, 'PartitionTable', 'Type', 'gpt') == 'gpt')
    print(sh('prtvtoc', node(d)))
    a = create(d, 1, 100, FAT, 'first')
    ok('gpt: partition 1', get(a, 'Partition', 'Size') == 100 * MIB and get(a, 'Partition', 'Name') == 'first', a)
    ok('gpt: its device is there', os.path.exists(node(a)), node(a))
    fmt(a, 'vfat', label='TESTFAT')
    ok('gpt: FAT with a name', get(a, 'Block', 'IdLabel', 'TESTFAT') == 'TESTFAT' and get(a, 'Block', 'IdType') == 'vfat')
    ok('gpt: illumos sees FAT', sh('fstyp', node(a).replace('/dsk/', '/rdsk/')) == 'pcfs', sh('fstyp', node(a).replace('/dsk/', '/rdsk/')))
    use('fat', a)
    b = create(d, 101, 200, FAT, 'second')
    fmt(b, 'ufs', label='stuff')
    ok('gpt: UFS', get(b, 'Block', 'IdType', 'ufs') == 'ufs', get(b, 'Block', 'IdType'))
    use('ufs', b)
    print('    check:', call(b, 'Filesystem', 'Check', '(a{sv})', {}))
    call(a, 'Partition', 'SetType', '(sa{sv})', ESP, {})
    call(a, 'Partition', 'SetName', '(sa{sv})', 'boot files', {})
    ok('gpt: type changed', get(a, 'Partition', 'Type', ESP) == ESP)
    ok('gpt: name changed', get(a, 'Partition', 'Name', 'boot files') == 'boot files')
    c = create(d, 301, 150, ZFS, '')
    fmt(c, 'zfs', label='loner')
    print(sh('zpool', 'status', 'loner'))
    ok('gpt: a pool in a partition', 'ONLINE' in sh('zpool', 'status', 'loner'))
    fails('gpt: no deleting a partition that a pool uses', '', call, c, 'Partition', 'Delete', '(a{sv})', {})
    print(sh('zpool', 'destroy', 'loner'))
    time.sleep(4)
    print(sh('prtvtoc', node(d)))
    for p in (a, b, c):
        call(p, 'Partition', 'Delete', '(a{sv})', {})
        for _ in range(20):
            if p not in objects():
                break
            time.sleep(0.5)
        ok(f'gpt: deleted {p[-3:]}', p not in objects())
    print(sh('prtvtoc', node(d)))


def mbr(d):
    fmt(d, 'dos')
    ok('mbr: the new table shows', get(d, 'PartitionTable', 'Type', 'dos') == 'dos')
    a = create(d, 1, 200, '0x0c')
    ok('mbr: partition 1', get(a, 'Partition', 'Size') == 200 * MIB, node(a))
    fmt(a, 'vfat', label='MUSIC')
    ok('mbr: FAT with a name', get(a, 'Block', 'IdLabel', 'MUSIC') == 'MUSIC')
    print(sh('fdisk', '-W', '-', node(d).replace('/dsk/', '/rdsk/')))
    use('mbr fat', a)
    ok('mbr: FAT has a number of its own', get(a, 'Block', 'IdUUID') not in (None, '', '0000-0000'), get(a, 'Block', 'IdUUID'))
    fmt(d, 'empty')
    ok('mbr: erased', get(d, 'PartitionTable', 'Type', tries=2) is None)
    fmt(d, 'vfat', label='WHOLE')
    ok('no table: FAT on the whole disk', get(d, 'Block', 'IdLabel', 'WHOLE') == 'WHOLE')
    use('whole disk fat', d)


def pool(x, y, z):
    m = call('/org/freedesktop/UDisks2/Manager', 'Manager', 'MDRaidCreate', '(aossta{sv})', [x, y], 'raid1', 'tank', 0, {})
    ok('pool: made', get(m, 'MDRaid', 'Name', 'tank') == 'tank' and get(m, 'MDRaid', 'Level') == 'raid1', m)
    print(sh('zpool', 'status', 'tank'))
    b = next((p for p, i in objects().items() if i.get(f'{U}.Block', {}).get('MDRaid') == m), None)
    ok('pool: has a volume', b is not None, b)
    at = [text(v) for v in get(b, 'Filesystem', 'MountPoints') or []] or [mount(b)]
    open(f'{at[0]}/hello.txt', 'w').write('hello')
    fails('pool: its disks can not be formatted', '', fmt, x, 'gpt')
    fails('pool: nor given to another', '', call, '/org/freedesktop/UDisks2/Manager', 'Manager', 'MDRaidCreate',
          '(aossta{sv})', [y, z], 'raid1', 'other', 0, {})
    call(m, 'MDRaid', 'AddDevice', '(oa{sv})', z, {'expand': GLib.Variant('b', True)})
    print(sh('zpool', 'status', 'tank'))
    ok('pool: a third disk', get(m, 'MDRaid', 'NumDevices', 3) == 3, get(m, 'MDRaid', 'NumDevices'))
    time.sleep(5)
    call(m, 'MDRaid', 'RequestSyncAction', '(sa{sv})', 'check', {})
    ok('pool: checked', 'scrub' in sh('zpool', 'status', 'tank'))
    time.sleep(5)
    call(m, 'MDRaid', 'RemoveDevice', '(oa{sv})', z, options(wipe=True))
    ok('pool: the third disk left', get(m, 'MDRaid', 'NumDevices', 2) == 2, sh('zpool', 'status', 'tank'))
    call(m, 'MDRaid', 'Stop', '(a{sv})', {})
    ok('pool: stopped', 'no such pool' in sh('zpool', 'status', 'tank'))
    ok('pool: still known', get(m, 'MDRaid', 'Name') == 'tank')
    call(m, 'MDRaid', 'Start', '(a{sv})', {})
    ok('pool: started', 'ONLINE' in sh('zpool', 'status', 'tank'))
    ok('pool: the file is still there', os.path.exists('/tank/hello.txt'))
    call(m, 'MDRaid', 'Delete', '(a{sv})', {})
    ok('pool: deleted', 'no such pool' in sh('zpool', 'status', 'tank'))
    ok('pool: its disks are free', get(x, 'Block', 'MDRaidMember', '/') == '/')


def alice(d):
    me = f'gdbus call --system -d {U} -o {d} -m {U}.Block.Format'
    r = sh('su', 'alice', '-c', f"PATH=/opt/opensun/bin:/opt/local/bin:$PATH {me} gpt {{}}")
    ok('alice may not format', 'NotAuthorized' in r or 'authoriz' in r.lower(), r[:300])


def system():
    """The disk that this machine runs from"""
    used = sh('zpool', 'list', '-v', 'rpool')
    print(used)
    for p, i in objects().items():
        b = i.get(f'{U}.Block', {})
        n = text(b.get('Device', b'')).rsplit('/', 1)[-1]
        if n and n[:n.find('d') + 2] in used:
            fails(f'the system: {n} can not be formatted', '', fmt, p, 'gpt')
            fails(f'the system: {n} can not be erased', '', fmt, p, 'empty')


def main():
    dump('at the start')
    d = [disk((512 + n) * MIB) for n in range(4)]
    if not ok('the four disks are there', all(d), d):
        return
    for f, a in ((gpt, d[:1]), (mbr, d[1:2]), (pool, d[1:4]), (alice, d[:1]), (system, ())):
        try:
            f(*a)
        except Exception as e:
            ok(f.__name__, False, e.message if isinstance(e, GLib.Error) else traceback.format_exc())
            dump(f'after {f.__name__} failed')
            print(sh('zpool', 'status'), sh('tail', '-5', '/var/adm/messages'))
    dump('at the end')


main()
