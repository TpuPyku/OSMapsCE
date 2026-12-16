"""The maps' bucket in Yandex Object Storage (s3store.py): its uploads as a made-up S3 client sees them.

    python -m unittest discover -s offline/test
"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import s3store   # noqa: E402


class FakeS3:
    """upload_file's calls; the errors raised in turn (then none)."""
    def __init__(self, errors=()):
        self.errors, self.calls = list(errors), []

    def upload_file(self, file, bucket, key, ExtraArgs=None):
        self.calls.append((file, bucket, key, ExtraArgs))
        if self.errors:
            raise self.errors.pop(0)


class S3Store(unittest.TestCase):
    def store(self, fake):
        slept = []
        return s3store.Store('osmapsce-maps', fake, sleep=slept.append), slept

    def test_upload(self):
        """A file up as maps/<its name> (the folder's path before it dropped, as the own server's); zips and the
        catalog with their types (a browser and the app see what they get)."""
        fake = FakeS3()
        s, _ = self.store(fake)
        s.upload('app:/maps/tiny.zip', 'C:/dist/tiny.full.zip')
        s.upload('catalog.json', 'C:/dist/catalog.json')
        self.assertEqual(fake.calls, [
            ('C:/dist/tiny.full.zip', 'osmapsce-maps', 'maps/tiny.zip', {'ContentType': 'application/zip'}),
            ('C:/dist/catalog.json', 'osmapsce-maps', 'maps/catalog.json',
             {'ContentType': 'application/json', 'CacheControl': 'no-cache'})])

    def test_upload_again(self):
        """A failed upload asked again after the waits (as the own server's); still failing - an error."""
        fake = FakeS3([OSError('reset'), OSError('reset')])
        s, slept = self.store(fake)
        s.upload('app:/maps/a.zip', 'a.zip')
        self.assertEqual((len(fake.calls), slept), (3, list(s3store.WAITS)))
        fake = FakeS3([OSError('a'), OSError('b'), OSError('c')])
        s, _ = self.store(fake)
        with self.assertRaises(s3store.StoreError):
            s.upload('app:/maps/a.zip', 'a.zip')

    def test_publish(self):
        """Its files' folder on the web, HTTPS (TLS 1.2, GlobalSign's root - OSMapsCE has it): the catalog's "files"."""
        s, _ = self.store(FakeS3())
        self.assertEqual(s.KEY, 'files')
        self.assertEqual(s.publish('app:/maps'), 'https://storage.yandexcloud.net/osmapsce-maps/maps/')

    def test_from_env(self):
        """The store of the workflow's secrets (its client made by make); None without any of the three."""
        env = {'YC_S3_KEY_ID': 'id', 'YC_S3_SECRET': 'sec', 'YC_S3_BUCKET': 'b'}
        made = []
        s = s3store.from_env(env, make=lambda k, sec: made.append((k, sec)) or FakeS3())
        self.assertEqual((s.bucket, made), ('b', [('id', 'sec')]))
        for k in env:
            self.assertIsNone(s3store.from_env(dict(env, **{k: ''}), make=lambda k, sec: FakeS3()))


if __name__ == '__main__':
    unittest.main()
