#!/usr/bin/env python3
"""The system's image onto the watch's userdata, from TWRP: put-system.py IMAGE
In pieces, each compressed, written, read back and compared; pieces already right are left alone, so it can be run again."""
import gzip, hashlib, subprocess, sys, tempfile, time
T = tempfile.mkdtemp()
C = 64 << 20; START, SIZE, DEV = 6782976, 23719903, '/dev/block/mmcblk0p31'
def sh(c, t=60):
    r = subprocess.run(['adb', 'shell', c], capture_output=True, text=True, timeout=t); return r.stdout.strip()
def again(f, *a, **k):
    for i in range(8):
        try: return f(*a, **k)
        except (subprocess.TimeoutExpired, subprocess.CalledProcessError) as e:
            print('  again:', type(e).__name__, flush=True)
            try: subprocess.run(['adb', 'reconnect'], timeout=10, capture_output=True)
            except subprocess.TimeoutExpired: subprocess.run(['adb', 'kill-server'], timeout=10)
            time.sleep(5)
    sys.exit('the watch does not answer')
# TWRP's own dd counts to 2 GB only: Android's, from the untouched system partition
again(sh, "mount | grep -q mmcblk0p29 || mount -t ext4 -o ro /dev/block/mmcblk0p29 /system")
where = again(sh, 'cat /sys/class/block/mmcblk0p31/start /sys/class/block/mmcblk0p31/size; grep -c mmcblk0p31 /proc/mounts; readlink -f $(ls -d /dev/block/platform/*/by-name)/userdata; id -u').split()
assert where == [str(START), str(SIZE), '0', DEV, '0'], f'not as expected, nothing written: {where}'
f = open(sys.argv[1], 'rb'); f.seek(0, 2); total = f.tell(); assert total < SIZE * 512; n = (total + C - 1) // C; t = time.time(); sent = 0
def have(i, size): return sh(f'/system/bin/toybox dd if={DEV} bs=1048576 skip={i * 64} count={(size + 1048575) >> 20} 2>/dev/null | md5sum', 90).split(' ')[0]
def put(i, z):
    # (TWRP's USB stops for good at anything much over a megabyte in one go)
    M = 1000000; k = (len(z) + M - 1) // M
    for a in range(k):
        name = f'{T}/p{a:03}'; open(name, 'wb').write(z[a*M:a*M+M])
        for tries in range(6):
            try: subprocess.run(['adb', 'push', name, f'/tmp/p{a:03}'], check=True, capture_output=True, timeout=8); break
            except (subprocess.TimeoutExpired, subprocess.CalledProcessError):
                print('  part again', i, a, flush=True)
                try: subprocess.run(['adb', 'reconnect'], timeout=8, capture_output=True)
                except subprocess.TimeoutExpired: subprocess.run(['adb', 'kill-server'], timeout=10)
                time.sleep(4)
    sh(f'cat /tmp/p[0-9]* > /tmp/piece.gz; rm /tmp/p[0-9]*', 60)
    sh(f'gzip -dc /tmp/piece.gz | /system/bin/toybox dd of={DEV} bs=1048576 seek={i * 64} 2>&1; sync; echo 3 > /proc/sys/vm/drop_caches; rm /tmp/piece.gz', 150)
for i in range(n):
    f.seek(i * C); d = f.read(C); d += bytes(-len(d) % 1048576); want = hashlib.md5(d).hexdigest()
    if again(have, i, len(d)) == want: continue
    z = gzip.compress(d, 1)
    for tries in range(4):
        again(put, i, z); sent += len(z)
        if again(have, i, len(d)) == want: break
    else: sys.exit(f'piece {i} does not read back as written')
    print(f'{i + 1}/{n}  {sent >> 20} MB sent, {time.time() - t:.0f} s', flush=True)
print('all', n, 'pieces are on the watch and read back right')
