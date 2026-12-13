#!/usr/bin/env python3
"""Makes test .vpk files, runs test_install on them and checks the results.

Usage: check_install.py <test_install binary> <head.bin template> <scratch dir>
"""
import hashlib
import os
import struct
import subprocess
import sys
import zipfile

binary, template_path, work = sys.argv[1:4]
template = open(template_path, "rb").read()


def make_sfo(entries):
    """Builds a minimal param.sfo with string values."""
    keys = b""
    vals = b""
    table = b""
    for key, value in entries:
        data = value.encode() + b"\0"
        total = (len(data) + 3) & ~3
        table += struct.pack("<HBBIII", len(keys), 4, 2, len(data), total, len(vals))
        keys += key.encode() + b"\0"
        vals += data.ljust(total, b"\0")
    keys = keys.ljust((len(keys) + 3) & ~3, b"\0")
    key_ofs = 20 + len(table)
    val_ofs = key_ofs + len(keys)
    return struct.pack("<4sIIII", b"\0PSF", 0x101, key_ofs, val_ofs, len(entries)) + table + keys + vals


def fpkg_hmac(data):
    """Python copy of VitaShell's fpkg_hmac, to check the C version."""
    sha = hashlib.sha1(data).digest()
    buf = bytearray(64)
    buf[0:8] = sha[4:12]
    buf[8:16] = sha[4:12]
    buf[16:20] = sha[12:16]
    buf[20] = sha[16]
    buf[21:24] = sha[1:4]
    buf[24:32] = buf[16:24]
    return hashlib.sha1(bytes(buf)).digest()[:16]


def expected_head(title_id, content_id=""):
    head = bytearray(template)
    cid = content_id or f"EP9000-{title_id}_00-0000000000000000"
    head[0x30:0x30 + 48] = cid.encode().ljust(48, b"\0")[:48]
    be = lambda o: struct.unpack(">I", head[o:o + 4])[0]
    n = be(0xD0)
    head[n:n + 16] = fpkg_hmac(bytes(head[:n]))
    off, n, out = be(0x08), be(0x10), be(0xD4)
    head[out:out + 16] = fpkg_hmac(bytes(head[off:off + n - 64]))
    n = be(0xE8)
    head[n:n + 16] = fpkg_hmac(bytes(head[:n]))
    return bytes(head)


def run(vpk, dest):
    r = subprocess.run([binary, vpk, dest], capture_output=True, text=True)
    return r.returncode, r.stdout.strip()


failures = 0


def check(name, ok, detail=""):
    global failures
    print(("PASS " if ok else "FAIL ") + name + (f" ({detail})" if detail and not ok else ""))
    if not ok:
        failures += 1


# 1. A normal app, with stored and compressed files and folders.
good = os.path.join(work, "good.vpk")
big = os.urandom(1000) * 300     # compresses well, bigger than one buffer
with zipfile.ZipFile(good, "w") as z:
    z.writestr("eboot.bin", b"SCE\0fake eboot", compress_type=zipfile.ZIP_STORED)
    z.writestr("sce_sys/param.sfo", make_sfo([("TITLE", "LSPDFR Vita"), ("TITLE_ID", "LSPD00001")]))
    z.writestr("data/", b"")
    z.writestr("data/maps/city.bin", big, compress_type=zipfile.ZIP_DEFLATED)
dest = os.path.join(work, "out_good")
code, out = run(good, dest)
check("installs a normal .vpk", code == 0 and out == "OK LSPD00001 LSPDFR Vita", out)
check("unzips a compressed file", open(os.path.join(dest, "data/maps/city.bin"), "rb").read() == big)
check("unzips a stored file", open(os.path.join(dest, "eboot.bin"), "rb").read() == b"SCE\0fake eboot")
head = open(os.path.join(dest, "sce_sys/package/head.bin"), "rb").read()
check("head.bin matches VitaShell's method", head == expected_head("LSPD00001"))

# 2. With a CONTENT_ID.
cid_vpk = os.path.join(work, "cid.vpk")
with zipfile.ZipFile(cid_vpk, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("sce_sys/param.sfo", make_sfo([("CONTENT_ID", "UP0001-ABCD12345_00-0000000000000000"),
                                              ("TITLE", "Thing"), ("TITLE_ID", "ABCD12345")]))
dest = os.path.join(work, "out_cid")
code, out = run(cid_vpk, dest)
head = open(os.path.join(dest, "sce_sys/package/head.bin"), "rb").read()
check("uses CONTENT_ID when there is one",
      code == 0 and head == expected_head("ABCD12345", "UP0001-ABCD12345_00-0000000000000000"), out)

# 3. Things that must be refused.
def refused(name, files, want_code):
    path = os.path.join(work, name + ".vpk")
    with zipfile.ZipFile(path, "w") as z:
        for n, data in files:
            z.writestr(n, data)
    code, out = run(path, os.path.join(work, "out_" + name))
    check("refuses " + name, code == 1 and out.startswith(f"FAIL {want_code} "), out)
    escaped = os.path.join(work, "escaped.txt")
    check("nothing written outside for " + name, not os.path.exists(escaped))

sfo = make_sfo([("TITLE", "x"), ("TITLE_ID", "LSPD00001")])
refused("path_escape", [("sce_sys/param.sfo", sfo), ("../escaped.txt", b"no")], -3)
refused("absolute_path", [("/tmp/escaped.txt", b"no")], -3)
refused("no_sfo", [("eboot.bin", b"x")], -6)
refused("bad_title_id", [("sce_sys/param.sfo", make_sfo([("TITLE_ID", "lspd1")]))], -7)
refused("vitadrop_itself", [("sce_sys/param.sfo", make_sfo([("TITLE_ID", "VDRP00001")]))], -8)

notzip = os.path.join(work, "notzip.vpk")
open(notzip, "wb").write(b"this is not a zip file at all" * 10)
code, out = run(notzip, os.path.join(work, "out_notzip"))
check("refuses a file that isn't a zip", code == 1 and out.startswith("FAIL -2 "), out)

# 4. A damaged file (CRC mismatch).
bad = bytearray(open(good, "rb").read())
idx = bad.find(b"fake eboot")
bad[idx] ^= 0xFF
damaged = os.path.join(work, "damaged.vpk")
open(damaged, "wb").write(bytes(bad))
code, out = run(damaged, os.path.join(work, "out_damaged"))
check("notices a damaged file", code == 1 and out.startswith("FAIL -5 "), out)
check("cleans up after a failed install", not os.path.exists(os.path.join(work, "out_damaged")))

# 5. Optional: a real .vpk passed in the REAL_VPK environment variable.
real = os.environ.get("REAL_VPK")
if real:
    dest = os.path.join(work, "out_real")
    code, out = run(real, dest)
    with zipfile.ZipFile(real) as z:
        same = all(z.read(i) == open(os.path.join(dest, i.filename), "rb").read()
                   for i in z.infolist() if not i.is_dir())
    check("installs the real .vpk " + os.path.basename(real), code == 0 and same, out)
    print("   ", out)

print("All tests passed" if failures == 0 else f"{failures} test(s) failed")
sys.exit(1 if failures else 0)
