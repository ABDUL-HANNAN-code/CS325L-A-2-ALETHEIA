#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Boot the live ISO in QEMU with a 64 MB evidence disk and drive it over the
# serial console: protection at boot, dd, acquisition, verification, power-off.
# At the end the disk's SHA-256 must be unchanged.
#
# usage: test-live.sh ISO [bios|uefi] [OUTDIR]      (OUTDIR gets screen.png)
# needs: qemu-system-x86 ovmf python3 python3-pil
[ -f "${1:-}" ] || { sed -n "3,9s/^# \{0,1\}//p" "$0" >&2; exit 2; }
ISO=$(realpath "$1"); MODE=${2:-bios}; OUT=${3:-$(mktemp -d)}; mkdir -p "$OUT"; cd "$OUT"
 truncate -s 64M ev.img; dd if=/dev/urandom of=ev.img bs=1M count=8 conv=notrunc status=none; sha256sum ev.img | cut -d' ' -f1 > before
python3 - "$ISO" "$MODE" <<'PY'
import subprocess,sys,socket,time,json,os,hashlib,re
iso,mode=sys.argv[1:]
fw=['-bios','/usr/share/ovmf/OVMF.fd'] if mode=='uefi' else []
for f in('ser','qmp'):
    if os.path.exists(f): os.remove(f)
p=subprocess.Popen(['qemu-system-x86_64','-enable-kvm','-cpu','host','-m','1400','-smp','2','-display','none','-vga','std','-nic','none','-no-reboot',*fw,
  '-cdrom',iso,'-boot','d','-device','virtio-scsi-pci','-drive','if=none,id=a,format=raw,file=ev.img','-device','scsi-hd,drive=a,serial=ALETHEIA-LIVE-1',
  '-serial','unix:ser,server=on,wait=off','-qmp','unix:qmp,server=on,wait=off'])
[time.sleep(.2) for _ in range(75) if not (os.path.exists('ser') and os.path.exists('qmp'))]; time.sleep(.3); s=socket.socket(socket.AF_UNIX); s.connect('ser'); s.settimeout(.5); log=b''
q=socket.socket(socket.AF_UNIX); q.connect('qmp'); qf=q.makefile('rw'); qf.readline()
def qmp(c,**a): qf.write(json.dumps({'execute':c,'arguments':a})+'\n'); qf.flush(); return [l for l in iter(qf.readline,'') if '"return"' in l or '"error"' in l][:1] if 0 else qf.readline()
qmp('qmp_capabilities')
def until(pat,t):
    global log; end=time.time()+t; start=len(log)
    while time.time()<end:
        try: log+=s.recv(65536)
        except socket.timeout: pass
        if re.search(pat,log[start:]): return True
    return False
def run(c,t=25):
    start=len(log); s.sendall((c+'; echo "<<$?>>"\n').encode()); ok=until(rb'<<\d+>>',t); out=log[start:].decode(errors='replace')
    print('$',c); print('\n'.join(l for l in out.replace('\r','').split('\n')[1:] if l.strip())[:1500]); return ok
t0=time.time(); ok=until(rb'root@aletheia[^\n]*# ?',75); print('login prompt:',ok,'%.0fs'%(time.time()-t0))
if ok:
    run('bind "set enable-bracketed-paste off"; until pgrep custodyd >/dev/null && pgrep -f aletheia-verify >/dev/null; do sleep 0.5; done; sleep 1')
    run('stty cols 200; cat /etc/debian_version; uname -r; grep . /sys/block/s*/aletheia_protected; mount | grep -c " / type overlay"')
    run('systemctl is-active aletheia-desktop; ps -eo args | grep -E "^[^ ]*(custodyd|aletheia)" | cut -c1-90; systemctl --failed --no-legend')
    run('dd if=/dev/zero of=/dev/sda bs=4k count=1')
    run('cd /root && aletheia acquire cases/CASE-LIVE /dev/sda --id EV-LIVE && cmp cases/CASE-LIVE/evidence/EV-LIVE.raw /dev/sda && echo IDENTICAL')
    run('sleep 2; aletheia status cases/CASE-LIVE | tail -12; aletheia custody-check cases/CASE-LIVE')
    time.sleep(2); print(qmp('screendump',filename=os.getcwd()+'/screen.ppm').strip()); time.sleep(1.5)
    run('free -m | sed -n 2p; df -h / | tail -1')
    s.sendall(b'systemctl poweroff\n')
    t=time.time(); ok=until(rb'Power down|Powering off|Reached target [^\n]*[Pp]ower',30)
    try: p.wait(5); print('powered off, rc',p.returncode,'%.0fs'%(time.time()-t))
    except Exception: print('no poweroff; seen:',ok,log[-700:].decode(errors='replace')); p.kill()
else: qmp('screendump',filename=os.getcwd()+'/screen.ppm'); time.sleep(1); p.kill()
open('serial.log','wb').write(log)
a=hashlib.sha256(open('ev.img','rb').read()).hexdigest(); print('evidence disk unchanged:',a==open('before').read().strip())
PY
[ -f screen.ppm ] && python3 -c "from PIL import Image; Image.open('screen.ppm').save('screen.png')"
