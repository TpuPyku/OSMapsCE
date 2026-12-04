"""VestaHome's set onto the card (vbundle.py): written whole and checked, the stock shell's starter beside it.

    python -m unittest discover -s offline/test
"""
import os
import shutil
import sys
import tempfile
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import vbundle   # noqa: E402

INST = b'MZ installer VHINSTVER:1.3.261204.9\0rest'


def put(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def make_set(base, files, version='261204-00ab', bad=None):
    """base\\bundle\\VestaBundle with files {where: bytes}; bad: a where whose line gets a wrong CRC."""
    b = os.path.join(base, 'bundle', 'VestaBundle')
    lines = ['# set', 'version=' + version, 'part=p']
    for where, data in files.items():
        crc = zlib.crc32(data) ^ (1 if where == bad else 0)
        lines.append('file=%08x %d %s' % (crc, len(data), where))
        put(os.path.join(b, *where.split('\\')), data)
    lines.append('app=A | \\SDMMC\\OSMapsCE\\A.exe')
    put(os.path.join(b, 'bundle.txt'), ('\r\n'.join(lines) + '\r\n').encode())
    put(os.path.join(b, 'VestaHomeInstall.exe'), INST)
    put(os.path.join(b, 'VestaHomeInstall.sig'), b'sig')
    return b


FILES = {'SDMMC\\OSMapsCE\\A.exe': b'app', 'ResidentFlash\\VHContent\\VHWidgets\\w.ini': b'[w]'}


class Read(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.d)

    def test_the_set_beside_the_app(self):
        b = make_set(self.d, FILES)
        self.assertEqual(vbundle.here(self.d), b)
        self.assertIsNone(vbundle.here(os.path.join(self.d, 'none')))

    def test_its_version_and_files(self):
        text = 'version=261204-00ab\r\npart=p\r\nfile=0000000a 3 SDMMC\\OSMapsCE\\A.exe\r\napp=A | \\x.exe\r\n'
        self.assertEqual(vbundle.read(text), ('261204-00ab', [(10, 3, 'SDMMC\\OSMapsCE\\A.exe')]))
        self.assertEqual(vbundle.read('part=p\n'), (None, []))
        self.assertEqual(vbundle.read('file=0000000a 3 SDMMC\\OSMapsCE\\Voice\\a b c.wav\n')[1],
                         [(10, 3, 'SDMMC\\OSMapsCE\\Voice\\a b c.wav')])

    def test_the_cards_set(self):
        self.assertIsNone(vbundle.on_card(self.d))
        make_set(self.d, FILES)
        put(os.path.join(self.d, 'VestaBundle', 'bundle.txt'), b'version=261201-0001\r\n')
        self.assertEqual(vbundle.on_card(self.d), '261201-0001')


class Write(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.card = os.path.join(self.d, 'card')
        os.makedirs(self.card)
        self.said = []

    def tearDown(self):
        shutil.rmtree(self.d)

    def write(self, src):
        return vbundle.write(src, self.card, lambda part, text: self.said.append((part, text)))

    def test_written_whole_with_the_starter(self):
        src = make_set(self.d, FILES)
        self.assertEqual(self.write(src), 'ok')
        b = os.path.join(self.card, 'VestaBundle')
        self.assertEqual(open(os.path.join(b, 'SDMMC', 'OSMapsCE', 'A.exe'), 'rb').read(), b'app')
        self.assertEqual(open(os.path.join(b, 'VestaHomeInstall.sig'), 'rb').read(), b'sig')
        self.assertEqual(open(os.path.join(self.card, 'UPDATE', 'Updater.exe'), 'rb').read(), INST)
        self.assertEqual(vbundle.on_card(self.card), '261204-00ab')
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle.new')))
        self.assertEqual(self.said[-1][0], 1.0)
        self.assertTrue(all(0 <= p <= 1 for p, _ in self.said))

    def test_the_old_set_replaced_its_outcome_gone(self):
        put(os.path.join(self.card, 'VestaBundle', 'result.txt'), b'version=261201-0001\r\n')
        put(os.path.join(self.card, 'VestaBundle', 'SDMMC', 'OSMapsCE', 'old.exe'), b'old')
        self.write(make_set(self.d, FILES))
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle', 'result.txt')))
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle', 'SDMMC', 'OSMapsCE', 'old.exe')))

    def test_a_file_unlike_its_line_nothing_changed(self):
        put(os.path.join(self.card, 'VestaBundle', 'bundle.txt'), b'version=261201-0001\r\n')
        with self.assertRaises(vbundle.SetError):
            self.write(make_set(self.d, FILES, bad='SDMMC\\OSMapsCE\\A.exe'))
        self.assertEqual(vbundle.on_card(self.card), '261201-0001')
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle.new')))
        self.assertFalse(os.path.exists(os.path.join(self.card, 'UPDATE')))

    def test_our_older_starter_replaced(self):
        put(os.path.join(self.card, 'UPDATE', 'Updater.exe'), b'MZ old VHINSTVER:1.0.1\0')
        self.assertEqual(self.write(make_set(self.d, FILES)), 'ok')
        self.assertEqual(open(os.path.join(self.card, 'UPDATE', 'Updater.exe'), 'rb').read(), INST)

    def test_a_foreign_starter_kept(self):
        put(os.path.join(self.card, 'UPDATE', 'Updater.exe'), b'MZ MortScript')
        self.assertEqual(self.write(make_set(self.d, FILES)), 'foreign')
        self.assertEqual(open(os.path.join(self.card, 'UPDATE', 'Updater.exe'), 'rb').read(), b'MZ MortScript')
        self.assertEqual(vbundle.on_card(self.card), '261204-00ab')

    def test_no_room_nothing_written(self):
        src = make_set(self.d, FILES)
        with self.assertRaises(vbundle.SetError):
            vbundle.write(src, self.card, lambda p, t: None, free=lambda path: 10)
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle')))
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle.new')))

    def test_the_old_sets_room_counts(self):
        src = make_set(self.d, FILES)
        put(os.path.join(self.card, 'VestaBundle', 'big.bin'), b'x' * 100)
        need = vbundle.size(src)   # (room for it only with the old set's gone first)
        self.assertEqual(vbundle.write(src, self.card, lambda p, t: None, free=lambda path: need - 100), 'ok')
        self.assertFalse(os.path.exists(os.path.join(self.card, 'VestaBundle', 'big.bin')))
        with self.assertRaises(vbundle.SetError):   # one byte short even so
            vbundle.write(src, self.card, lambda p, t: None, free=lambda path: need - vbundle.size(
                os.path.join(self.card, 'VestaBundle')) - 1)

    def test_just_the_room_for_both_the_old_kept_on_a_failure(self):
        put(os.path.join(self.card, 'VestaBundle', 'bundle.txt'), b'version=261201-0001\r\n')
        src = make_set(self.d, FILES, bad='SDMMC\\OSMapsCE\\A.exe')
        with self.assertRaises(vbundle.SetError):
            vbundle.write(src, self.card, lambda p, t: None, free=lambda path: vbundle.size(src))
        self.assertEqual(vbundle.on_card(self.card), '261201-0001')

    def test_the_installer_unlike_the_apps(self):
        src = make_set(self.d, FILES)
        dst = os.path.join(self.d, 'copy')
        shutil.copytree(src, dst)
        vbundle.check(dst, src)
        put(os.path.join(dst, 'VestaHomeInstall.sig'), b'other')
        with self.assertRaises(vbundle.SetError):
            vbundle.check(dst, src)
        put(os.path.join(dst, 'SDMMC', 'OSMapsCE', 'A.exe'), b'ap')
        with self.assertRaises(vbundle.SetError):   # (the size first)
            vbundle.check(dst, src)

    def test_the_size(self):
        src = make_set(self.d, FILES)
        self.assertEqual(vbundle.size(src), sum(os.path.getsize(os.path.join(r, f))
                                                for r, _, fs in os.walk(src) for f in fs) + len(INST))


if __name__ == '__main__':
    unittest.main()
