"""vbundle.py - VestaHome's set onto the card (the user 2026-12-04): the app carries it in bundle\\VestaBundle\\ (made by
VestaHome's tools/make_bundle_payload.py when the app is built) and writes it to <card>\\VestaBundle\\ - into
VestaBundle.new first, every file of bundle.txt read back against its CRC-32, then in place of the old set (its
result.txt goes with it: the new set is installed anew) - and the installer as <card>\\UPDATE\\Updater.exe, the file the
stock shell's "Навигация" runs (it asks "Установить?" and arms the boot job). An Updater.exe not ours (no VestaHome
installer's version mark) is kept: VestaHome's own update screen offers the set then, or VestaHomeInstall by hand.
"""
import os
import shutil
import zlib

SUB = 'VestaBundle'
MARK = b'VHINSTVER:'
INSTALLER = 'VestaHomeInstall.exe'


class SetError(Exception):
    """kind: 'crc' (arg: the file), 'room' (arg: MB needed) - the app says it in its language."""
    def __init__(self, kind, arg=''):
        super().__init__(kind, arg)
        self.kind, self.arg = kind, arg


def here(base):
    """The set the app carries (base\\bundle\\VestaBundle with its bundle.txt); None - an app without it."""
    b = os.path.join(base, 'bundle', SUB)
    return b if os.path.isfile(os.path.join(b, 'bundle.txt')) else None


def read(text):
    """bundle.txt: (its version or None, [(crc, size, where)])."""
    version, files = None, []
    for line in text.splitlines():
        if line.startswith('version='):
            version = line[8:].strip() or None
        elif line.startswith('file='):
            crc, size, where = line[5:].split(' ', 2)
            files.append((int(crc, 16), int(size), where.strip()))
    return version, files


def read_file(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return read(f.read())


def on_card(drive):
    """The version of the set on the card; None - none there."""
    p = os.path.join(drive, SUB, 'bundle.txt')
    return read_file(p)[0] if os.path.isfile(p) else None


def folder_bytes(path):
    return sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(path) for f in fs)


def size(src):
    """What writing the set takes: its files and the starter (the installer once more)."""
    return folder_bytes(src) + os.path.getsize(os.path.join(src, INSTALLER))


def crc(path):
    c = 0
    with open(path, 'rb') as f:
        for piece in iter(lambda: f.read(1 << 20), b''):
            c = zlib.crc32(piece, c)
    return c & 0xFFFFFFFF


def ours(path):
    """No file there, or one of VestaHome's installers (its version mark): ours to replace."""
    if not os.path.isfile(path):
        return True
    with open(path, 'rb') as f:
        return MARK in f.read()


def copy_all(src, dst, tell, total):
    done = 0
    for root, _, names in os.walk(src):
        for name in sorted(names):
            s = os.path.join(root, name)
            d = os.path.join(dst, os.path.relpath(s, src))
            os.makedirs(os.path.dirname(d), exist_ok=True)
            shutil.copyfile(s, d)
            done += os.path.getsize(s)
            tell(done / total * 0.9, name)


def check(dst, src):
    """Every file of bundle.txt (and the installer's two) as it should be; SetError - the first that is not."""
    for want, n, where in read_file(os.path.join(dst, 'bundle.txt'))[1]:
        p = os.path.join(dst, *where.split('\\'))
        if not os.path.isfile(p) or os.path.getsize(p) != n or crc(p) != want:
            raise SetError('crc', where)
    for name in (INSTALLER, 'VestaHomeInstall.sig'):
        if crc(os.path.join(dst, name)) != crc(os.path.join(src, name)):
            raise SetError('crc', name)


def room(src, drive, free):
    """True: the new set fits beside the old one; False: only with the old one gone first; SetError: not even so."""
    need, have = size(src), free(drive)
    if need <= have:
        return True
    if need <= have + folder_bytes(os.path.join(drive, SUB)):
        return False
    raise SetError('room', need / 1e6)


def write(src, drive, tell, free=lambda path: shutil.disk_usage(path).free):
    """The set onto the card; 'ok', or 'foreign' - the card's UPDATE\\Updater.exe is not ours, kept. tell(part 0..1,
    text). SetError: nothing usable written (the old set kept whenever there was room for both)."""
    old, new = os.path.join(drive, SUB), os.path.join(drive, SUB + '.new')
    shutil.rmtree(new, ignore_errors=True)
    if not room(src, drive, free):
        shutil.rmtree(old, ignore_errors=True)
    try:
        copy_all(src, new, tell, size(src))
        check(new, src)
    except Exception:
        shutil.rmtree(new, ignore_errors=True)
        raise
    shutil.rmtree(old, ignore_errors=True)
    os.rename(new, old)
    starter = os.path.join(drive, 'UPDATE', 'Updater.exe')
    got = 'foreign'
    if ours(starter):
        os.makedirs(os.path.dirname(starter), exist_ok=True)
        shutil.copyfile(os.path.join(src, INSTALLER), starter)
        if crc(starter) != crc(os.path.join(src, INSTALLER)):
            raise SetError('crc', 'UPDATE\\Updater.exe')
        got = 'ok'
    tell(1.0, '')
    return got
