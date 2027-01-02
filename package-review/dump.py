import json,sys,tarfile,re
d='builds/'
idx=json.load(open(d+'index.json')); idx=idx if isinstance(idx,list) else idx['packages']
own='dbus-daemon polkit gconf gnome-vfs libgnome-keyring libsoup2 gnome-panel2 gnome-session2 gnome-settings-daemon2 gnome-control-center2 gnome-screensaver2 gnome-power-manager2 gnome-keyring polkit-gnome lightdm lightdm-gtk-greeter cups-pk-helper gutenprint opensun-desktop'.split()
SEC=re.compile(r'(dbus-1/(system\.d|system-services|system\.conf|session\.conf)|polkit-1/|etc/(lightdm|xdg/autostart|gnome-vfs|gvfs|pam|security)|lib/svc/|/bin/[^/]+$|libexec/|lib/[^/]*/[^/]*(helper|mechanism|dispatch)[^/]*$)')
print(json.dumps(idx[0])[:600])
for p in idx:
    info=json.load(open(d+p['info']))
    if not (info.get('review') or p['name'] in own): continue
    print('=== ',p['name'],p.get('version'),'|',info.get('review'),'| keys',list(info))
    print('    meta',json.dumps({k:v for k,v in info.items() if k not in('files','runtime','log')})[:1500])
    f=[v for v in p.values() if isinstance(v,str) and v.endswith('.tgz')]
    with tarfile.open(d+f[0]) as t:
        for m in t:
            sp = m.mode & 0o7022 if not (m.issym() or m.isdir()) else (m.mode&0o7002 if m.isdir() else 0)
            s=SEC.search(m.name)
            if sp or s: print('   ',oct(m.mode),m.uname,m.size,m.name,'->'+m.linkname if m.linkname else '', '<<<MODE' if sp else '')
            if s and m.isfile() and m.size<9000:
                b=t.extractfile(m).read()
                if b'\0' not in b and not m.name.endswith(('.mo','.gmo')):
                    txt=b.decode(errors='replace')
                    txt='\n'.join(l for l in txt.splitlines() if 'xml:lang' not in l and not re.match(r'(Name|Comment|GenericName)\[',l))
                    print('      | '+txt.replace('\n','\n      | '))
    # Who may do what, for the files too long to print.
    with tarfile.open(d+f[0]) as t:
        for m in t:
            if m.name.endswith('.policy'):
                x=t.extractfile(m).read().decode()
                for a in re.finditer(r'<action id="([^"]+)">(.*?)</action>',x,re.S):
                    print('    ACTION',a[1],dict(re.findall(r'<(allow_\w+)>([^<]+)<',a[2])),re.findall(r'exec.path">([^<]+)',a[2]))
