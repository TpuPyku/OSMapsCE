"""The maps' bucket in Yandex Object Storage (the user 2026-12-16: the maps reachable with the mobile internet's
white lists - storage.yandexcloud.net passed on 34 of 35 modems, Habr's measure; Yandex Disk and the own server did
not): the regions whole, the overview and the catalog put there by its S3 API, read by anyone over HTTPS (the
bucket's objects public, its listing not).

    Store(bucket, client).upload('app:/maps/a.zip', 'a.zip')   as maps/a.zip
    Store(...).publish('app:/maps')                              -> 'https://storage.yandexcloud.net/<bucket>/maps/'

The workflow's secrets: YC_S3_KEY_ID, YC_S3_SECRET (a static key of a service account with storage.editor),
YC_S3_BUCKET. The client: boto3's, at Yandex's endpoint (pip install boto3 - the workflow's).
"""
import time

ENDPOINT = 'https://storage.yandexcloud.net'
REGION = 'ru-central1'
FOLDER = 'maps/'
WAITS = (30, 60)   # the upload asked again after these seconds (as the own server's)
TYPES = {'.zip': {'ContentType': 'application/zip'},
         '.json': {'ContentType': 'application/json', 'CacheControl': 'no-cache'}}   # (the catalog: always fresh)


class StoreError(Exception):
    pass


class Store:
    KEY = 'files'   # (the catalog's - as the own server's: the apps take the zips from "files" + name)

    def __init__(self, bucket, client, sleep=time.sleep):
        self.bucket, self.client, self.sleep = bucket, client, sleep

    def upload(self, path, file):
        """The file in as maps/<path's name> (S3 puts it whole or not at all: a download meanwhile gets the old one);
        a failure asked again after WAITS."""
        name = path.split('/')[-1]
        extra = TYPES.get(name[name.rfind('.'):], {})
        for wait in WAITS + (None,):
            try:
                self.client.upload_file(file, self.bucket, FOLDER + name, ExtraArgs=extra)
                return
            except Exception as e:   # (boto3's errors are many kinds: any of them - again)
                if wait is None:
                    raise StoreError('s3 %s: %s' % (name, e))
                self.sleep(wait)

    def publish(self, path):
        """The files' folder on the web (path: the disk's, not used)."""
        return '%s/%s/%s' % (ENDPOINT, self.bucket, FOLDER)


def boto_client(key_id, secret):
    import boto3   # (only where it uploads: the tests and the app need none)
    return boto3.client('s3', endpoint_url=ENDPOINT, region_name=REGION, aws_access_key_id=key_id,
                        aws_secret_access_key=secret)


def from_env(env, make=None):
    """The store of the workflow's secrets (its client: make's, else boto3's); None without them."""
    key_id, secret, bucket = env.get('YC_S3_KEY_ID'), env.get('YC_S3_SECRET'), env.get('YC_S3_BUCKET')
    if not key_id or not secret or not bucket:
        return None
    return Store(bucket, (make or boto_client)(key_id, secret))
