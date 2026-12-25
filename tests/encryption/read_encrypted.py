# SPDX-License-Identifier: GPL-3.0-or-later
"""A second reader of encrypted archives (ADR-0034), written from the document and not from the C++
code, with other cryptography: OpenSSL's Argon2id and ChaCha20-Poly1305 and Python's own BLAKE2b.

  read_encrypted.py decrypt <archive> <new-file>    the password is the first line of stdin; of
                                                    volumes: any one, all in the same folder
  read_encrypted.py check <seedarc> <work-dir>      packs, encrypts, decrypts here and compares

Needs the OpenSSL library 3.2 or later (Argon2id). `check` ends with code 77, which CTest shows as
skipped, when there is none.
"""
import ctypes
import ctypes.util
import glob
import hashlib
import os
import shutil
import ssl  # loads the libcrypto Python came with
import struct
import subprocess
import sys

BLOCK = 65536
POLY = 0x82F63B78
TABLE = []
for i in range(256):
    for _ in range(8):
        i = i >> 1 ^ (POLY if i & 1 else 0)
    TABLE.append(i)


def crc32c(data):
    c = 0xFFFFFFFF
    for b in data:
        c = TABLE[(c ^ b) & 255] ^ c >> 8
    return c ^ 0xFFFFFFFF


class Param(ctypes.Structure):  # OSSL_PARAM
    _fields_ = [("key", ctypes.c_char_p), ("type", ctypes.c_uint), ("data", ctypes.c_void_p),
                ("size", ctypes.c_size_t), ("ret", ctypes.c_size_t)]


def libcrypto():
    beside = os.path.dirname(getattr(sys.modules.get("_ssl"), "__file__", "") or "")
    names = glob.glob(os.path.join(beside, "libcrypto*")) if beside else []
    names += [n for n in (ctypes.util.find_library("crypto"), "libcrypto.so.3") if n]
    for name in names:
        try:
            lib = ctypes.CDLL(name)
            lib.EVP_KDF_fetch.restype = ctypes.c_void_p
            lib.EVP_KDF_fetch.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
            kdf = lib.EVP_KDF_fetch(None, b"ARGON2ID", None)
        except (OSError, AttributeError):
            continue
        if kdf:
            return lib, kdf
    return None


FOUND = libcrypto()


def argon2id(password, salt, kib, passes, lanes):
    lib, kdf = FOUND
    lib.EVP_KDF_CTX_new.restype = ctypes.c_void_p
    lib.EVP_KDF_CTX_new.argtypes = [ctypes.c_void_p]
    lib.EVP_KDF_CTX_free.argtypes = [ctypes.c_void_p]
    lib.EVP_KDF_derive.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t,
                                   ctypes.POINTER(Param)]
    keep, params = [], []
    for name, value in (("pass", password), ("salt", salt), ("memcost", kib), ("iter", passes),
                        ("lanes", lanes)):
        if isinstance(value, bytes):
            buffer, kind = ctypes.create_string_buffer(value, len(value)), 5  # octet string
        else:
            buffer, kind = ctypes.c_uint32(value), 2  # unsigned integer
        keep.append(buffer)
        params.append(Param(name.encode(), kind, ctypes.addressof(buffer), ctypes.sizeof(buffer),
                            ctypes.c_size_t(-1).value))
    params.append(Param(None, 0, None, 0, 0))
    out = ctypes.create_string_buffer(32)
    context = lib.EVP_KDF_CTX_new(kdf)
    done = lib.EVP_KDF_derive(context, out, 32, (Param * len(params))(*params))
    lib.EVP_KDF_CTX_free(context)
    if done != 1:
        raise RuntimeError("OpenSSL: Argon2id failed")
    return out.raw


def unseal(key, nonce, sealed):
    lib, _ = FOUND
    for name in ("EVP_chacha20_poly1305", "EVP_CIPHER_CTX_new"):
        getattr(lib, name).restype = ctypes.c_void_p
    lib.EVP_CIPHER_CTX_free.argtypes = [ctypes.c_void_p]
    lib.EVP_DecryptInit_ex.argtypes = [ctypes.c_void_p] * 3 + [ctypes.c_char_p] * 2
    lib.EVP_DecryptUpdate.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                      ctypes.c_char_p, ctypes.c_int]
    lib.EVP_CIPHER_CTX_ctrl.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                                        ctypes.c_char_p]
    lib.EVP_DecryptFinal_ex.argtypes = [ctypes.c_void_p] * 3
    data, tag = sealed[:-16], sealed[-16:]
    out, n = ctypes.create_string_buffer(len(data) + 16), ctypes.c_int()
    c = lib.EVP_CIPHER_CTX_new()
    good = (lib.EVP_DecryptInit_ex(c, lib.EVP_chacha20_poly1305(), None, key, nonce) == 1
            and lib.EVP_DecryptUpdate(c, out, ctypes.byref(n), data, len(data)) == 1
            and lib.EVP_CIPHER_CTX_ctrl(c, 0x11, 16, tag) == 1  # EVP_CTRL_AEAD_SET_TAG
            and lib.EVP_DecryptFinal_ex(c, out, ctypes.byref(n)) == 1)
    lib.EVP_CIPHER_CTX_free(c)
    require(good, "a block does not check")
    return out.raw[:len(data)]


def require(condition, what):
    if not condition:
        raise ValueError(what)


def blake(key, *parts):
    return hashlib.blake2b(b"".join(parts), key=key, digest_size=32).digest()


def padded(length):
    if length <= BLOCK:
        return BLOCK
    e = length.bit_length() - 1
    step = 1 << e - e.bit_length()
    return -(-length // step) * step


def table(data, at, number, copies):
    """The content of a table of the recovery data (ADR-0033), and where it ends."""
    head = data[at:at + 28]
    tag, own, which, count, length, crc = struct.unpack("<8sQHHII", head)
    require((tag, own, which, crc) == (b"SARCRCV2", at, number, crc32c(head[:24]))
            and copies in (0, count) and count >= 2, "recovery table")
    content, at = [], at + 28
    for left in range(length, 0, -4096):
        piece = data[at:at + min(left, 4096)]
        at += len(piece) + 4
        require(struct.unpack("<I", data[at - 4:at])[0] == crc32c(piece), "recovery table piece")
        content.append(piece)
    return b"".join(content), at, count


def check_recovery(data, start, end, mark):
    """What lies in [end, mark) describes [start, end) and repeats the end mark behind it."""
    content, at, copies = table(data, end, 0, 0)
    first, length, block, rows, k, m = struct.unpack("<QQIIHH", content[:28])
    require((first, length) == (start, end - start) and content[28:72] == data[mark:mark + 44],
            "recovery data: what it protects")
    blocks = -(-length // block)
    require(rows * (k - 1) < blocks <= rows * k and len(content) == 72 + 16 * (blocks + m * rows),
            "recovery data: its measures")
    hashes = [content[72 + 16 * i:88 + 16 * i] for i in range(blocks + m * rows)]
    pieces = [data[start + i * block:min(start + i * block + block, end)].ljust(block, b"\0")
              for i in range(blocks)]
    parity = 0
    for number in range(1, copies):
        there = m * rows * number // (copies - 1)
        while parity < there:
            pieces.append(data[at:at + block])
            at += block
            parity += 1
        again, at, _ = table(data, at, number, copies)
        require(again == content, "recovery data: its copies")
    require(at == mark, "recovery data: its length")
    require(all(hashlib.sha256(p).digest()[:16] == h for p, h in zip(pieces, hashes)),
            "recovery data: a block")


def join(path):
    """The archive in the volumes (ADR-0031) next to this one, or the file itself."""
    with open(path, "rb") as f:
        data = f.read()
    if struct.unpack("<I", data[12:16])[0] != 3:
        return data
    before = path[:path.rindex(".part")]
    names = sorted(glob.glob(glob.escape(before) + ".part*.sarc"))
    out, sets, ends = b"", set(), []
    for i, name in enumerate(names):
        with open(name, "rb") as f:
            data = f.read()
        require(data[:28] == b"SEEDARC1" + struct.pack("<II", 2, 3) + bytes(12)
                and struct.unpack("<I", data[28:32])[0] == crc32c(data[:28])
                and struct.unpack("<I", data[140:144])[0] == crc32c(data[32:140]), "volume head")
        own, number, flags, start, length, size, digest, zero = struct.unpack("<32sIIQQQ32s12s",
                                                                              data[32:140])
        piece = data[144:]
        require((number, start, length, zero) == (i + 1, len(out), len(piece), bytes(12))
                and flags < 2 and (len(data) == size or flags == 1 and len(data) < size)
                and hashlib.sha256(piece).digest() == digest, "volume")
        out += piece
        sets.add((own, size))
        if flags:
            ends.append(len(out))
    require(len(sets) == 1 and ends[-1] == len(out), "volumes of one archive")
    own, size = sets.pop()
    require(hashlib.sha256(b"SARCVS02" + struct.pack("<Q", size) + out[32:192]).digest() == own,
            "volume set")
    return out


def decrypt(data, password):
    header, parameters = data[:32], data[32:128]
    require(header[:28] == b"SEEDARC1" + struct.pack("<II", 2, 5) + bytes(12)
            and struct.unpack("<I", header[28:])[0] == crc32c(header[:28]), "header")
    tag, derivation, cipher, block, kib, passes, lanes, zero = struct.unpack("<8sHHIIIII",
                                                                             parameters[:32])
    require((tag, derivation, cipher, block, lanes, zero) == (b"SARCENC2", 1, 1, BLOCK, 1, 0)
            and parameters[80:92] == bytes(12)
            and struct.unpack("<I", parameters[92:])[0] == crc32c(parameters[:92]), "parameters")
    require(8 << 10 <= kib <= 1 << 20 and 1 <= passes <= 10, "cost")
    segments, end = [], len(data)
    while end != 128:
        at = end - 44
        own, start, sealed, flags, zero, crc, magic = struct.unpack("<QQQIII8s", data[at:end])
        require((own, flags & ~2, zero, crc, magic) ==
                (at, 1, 0, crc32c(data[at:at + 32]), b"SARCENDE"), "end mark")
        recovery = flags == 3
        require(128 <= start < at and sealed > 8, "place")
        blocks = -(-sealed // BLOCK)
        copied = start + 64 + sealed + 16 * blocks + 160
        require(copied < at if recovery else copied == at, "lengths")
        head = data[start:start + 64]
        require(data[copied - 160:copied] == parameters + head, "copy")
        require((head[20] != 0) == recovery, "recovery data announced")
        if recovery:
            check_recovery(data, 0 if start == 128 else start, copied, at)
        segments.append((start, sealed, blocks, head))
        end = start
    segments.reverse()
    master = argon2id(password, parameters[32:48], kib, passes, lanes)
    require(blake(master, b"SARCCHK2", header, parameters[:48]) == parameters[48:80], "password")
    plain, before = [], bytes(24)
    for i, (start, sealed, blocks, head) in enumerate(segments):
        tag, own, number, kind, padding, value, volume, random, zero, crc = struct.unpack(
            "<8sQIBBHQ24sII", head)
        require((tag, own, number, zero, crc) ==
                (b"SARCSEG2", start, i, 0, crc32c(head[:60])) and padding < 2, "head")
        require((kind, value, volume) == (0, 0, 0) or 1 <= value <= 100 and
                (kind == 1 and volume == 0 or kind == 2 and volume != 0), "recovery setting")
        key = blake(master, b"SARCKEY2", head[:60], before)
        before = random
        out = []
        for b in range(blocks):
            at = start + 64 + b * (BLOCK + 16)
            size = min(BLOCK, sealed - b * BLOCK) + 16
            out.append(unseal(key, struct.pack("<QI", b, b + 1 == blocks), data[at:at + size]))
        text = b"".join(out)
        zeros = struct.unpack("<Q", text[-8:])[0]
        length = sealed - 8 - zeros
        require(length > 0 and sealed == (padded(length + 8) if padding else length + 8)
                and not any(text[length:-8]), "padding")
        plain.append(text[:length])
    return b"".join(plain)


def check(program, work):
    if FOUND is None:
        print("skipped: no OpenSSL library with Argon2id (3.2 or later)")
        return 77
    shutil.rmtree(work, ignore_errors=True)
    for folder in ("one", "two"):
        os.makedirs(os.path.join(work, folder))
    with open(os.path.join(work, "one", "text.txt"), "wb") as f:
        f.write(b"".join(b"line %d of a file\n" % i for i in range(20000)))
    with open(os.path.join(work, "one", "random.bin"), "wb") as f:
        f.write(hashlib.shake_256(b"seedarc").digest(300000))
    with open(os.path.join(work, "two", "small.txt"), "wb") as f:
        f.write(b"small")
    password = "P\u00e4ssword \u5bc6\u7801".encode()

    def seedarc(*arguments):
        r = subprocess.run([program, *arguments], input=password + b"\n", capture_output=True)
        if r.returncode != 0:
            raise RuntimeError("%s: %s" % (arguments[0], r.stderr.decode(errors="replace")))

    def path(name):
        return os.path.join(work, name)

    seedarc("compress", path("one"), "-o", path("a.sarc"), "--format", "sarc2", "--tier", "faster")
    seedarc("append", path("a.sarc"), path("two"), "-o", path("b.sarc"))
    for name in ("a", "b"):
        for pad in ("off", "on"):
            locked = path(name + "-" + pad + ".sarc")
            seedarc("encrypt", path(name + ".sarc"), "-o", locked, "--pad", pad, "--password-stdin")
            with open(locked, "rb") as f, open(path(name + ".sarc"), "rb") as g:
                data = f.read()
                require(decrypt(data, password) == g.read(), "not the same archive")
            try:
                decrypt(data, b"wrong")
                raise RuntimeError("a wrong password was taken")
            except ValueError:
                pass
            print("same: %s, padding %s, %d bytes" % (name, pad, len(data)))
    # The same archive written encrypted at once.
    for pad in ("off", "on"):
        locked = path("direct-" + pad + ".sarc")
        seedarc("compress", path("one"), "-o", locked, "--format", "sarc2", "--tier", "faster",
                "--encrypt", "--pad", pad, "--password-stdin")
        with open(locked, "rb") as f, open(path("a.sarc"), "rb") as g:
            require(decrypt(f.read(), password) == g.read(), "not the same archive")
        print("same: compress --encrypt, padding %s" % pad)
    # And after the commands that write from one, or append to it.
    shutil.copyfile(path("a-off.sarc"), path("grown.sarc"))
    seedarc("append", path("grown.sarc"), path("two"), "--in-place", "--pad", "on",
            "--password-stdin")
    seedarc("append", path("a-on.sarc"), path("two"), "-o", path("new.sarc"), "--password-stdin")
    seedarc("consolidate", path("b.sarc"), "-o", path("c.sarc"))
    seedarc("consolidate", path("b-on.sarc"), "-o", path("whole.sarc"), "--password-stdin")
    for name, same in (("grown", "b"), ("new", "b"), ("whole", "c")):
        with open(path(name + ".sarc"), "rb") as f, open(path(same + ".sarc"), "rb") as g:
            require(decrypt(f.read(), password) == g.read(), "not the same archive")
        print("same: " + name)
    # Recovery data and volumes lie around it: what is sealed has neither. (Front tables are
    # the default in volumes, however small the addition.)
    seedarc("compress", path("one"), "-o", path("r.sarc"), "--format", "sarc2", "--tier", "faster",
            "--encrypt", "--recovery", "10%", "--password-stdin")
    seedarc("append", path("r.sarc"), path("two"), "--in-place", "--password-stdin")
    seedarc("compress", path("one"), "-o", path("v.sarc"), "--format", "sarc2", "--tier", "faster",
            "--encrypt", "--recovery", "2v", "--volume-size", "64K", "--password-stdin")
    seedarc("append", path("v.part001.sarc"), path("two"), "--in-place", "--front-tables", "off",
            "--password-stdin")
    seedarc("slice", path("b-on.sarc"), "-o", path("s.sarc"), "--volume-size", "64K")
    for name in ("r.sarc", "v.part001.sarc", "s.part002.sarc"):
        with open(path("b.sarc"), "rb") as g:
            require(decrypt(join(path(name)), password) == g.read(), "not the same archive")
        print("same: " + name)
    shutil.rmtree(work, ignore_errors=True)
    return 0


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "check":
        return check(sys.argv[2], sys.argv[3])
    if len(sys.argv) == 4 and sys.argv[1] == "decrypt":
        password = sys.stdin.buffer.readline().rstrip(b"\r\n")
        plain = decrypt(join(sys.argv[2]), password)
        with open(sys.argv[3], "xb") as f:
            f.write(plain)
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
