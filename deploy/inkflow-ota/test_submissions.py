"""草稿接收与本机审核的离线契约回归。/ Offline intake and approval contract tests.

运行：python3 -m unittest discover -s deploy/inkflow-ota -p 'test_*.py'
Run with the deployment's Werkzeug dependency; all files stay in a temporary directory.
"""
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from werkzeug.test import Client
from werkzeug.wrappers import Response

SPEC = importlib.util.spec_from_file_location('inkflow_submissions', Path(__file__).with_name('submissions.py'))
SERVICE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SERVICE)


class SubmissionTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='inkflow-ota-test-')
        self.addCleanup(self.temporary.cleanup)
        root = Path(self.temporary.name)
        self.state = root / 'state'
        self.state.mkdir()
        self.public = root / 'public'
        self.feed = self.public / 'api/v2/ota/devices/mogo-e4p/update.json'
        self.feed.parent.mkdir(parents=True)
        (self.public / 'files/firmware/ota').mkdir(parents=True)
        self.previous = dict(version='1.2.3', minimum_base_version='1.0.0')
        self.feed.write_text(json.dumps(self.previous))
        credentials = root / 'credentials'
        credentials.mkdir()
        # 测试专用令牌，不读取部署凭据。/ Fixture token; never read deployment credentials.
        (credentials / 'token').write_text('offline-fixture-token')
        self.patch(patch.dict(os.environ, CREDENTIALS_DIRECTORY=str(credentials)))
        self.patch(patch.object(SERVICE, 'STATE', self.state))
        self.client = Client(SERVICE.application, Response)
        self.headers = {'Authorization': 'Bearer offline-fixture-token'}
        self.parts, self.meta = self.fixture('1.2.4')

    def patch(self, context):
        context.start()
        self.addCleanup(context.stop)

    @staticmethod
    def fixture(version):
        app = bytearray(288)
        app[0] = 0xe9
        app[12:14] = b'\x20\0'
        app[32:36] = bytes.fromhex('3254cdab')
        app[48:48 + len(version)] = version.encode()
        app[80:89] = b'Read_Pico'
        parts = {'app': bytes(app), 'bootloader': b'boot-fixture',
                 'partition-table': b'partition-fixture', 'ota-data-initial': bytes(8192)}
        meta = dict(version=version, tag='v' + version, repository='AceInAndroid/mogo-e4p',
                    device='mogo-e4p', channel='beta' if '-rc' in version else 'stable',
                    commit='a' * 40, runId='123', releaseNotes='离线契约测试',
                    sha256={name: hashlib.sha256(data).hexdigest() for name, data in parts.items()})
        return parts, meta

    def submit(self, headers=None, omit=None):
        files = {name: (io.BytesIO(data), name + '.bin') for name, data in self.parts.items()}
        files['metadata'] = (io.BytesIO(json.dumps(self.meta).encode()), 'metadata.json')
        if omit:
            del files[omit]
        return self.client.post(SERVICE.API, data=files,
                                headers=self.headers if headers is None else headers)

    def test_intake_is_authenticated_idempotent_and_does_not_publish(self):
        self.assertEqual(self.submit(headers={}).status_code, 401)
        first = self.submit()
        self.assertEqual(first.status_code, 201)
        self.assertEqual(self.submit().json, first.json)
        self.assertEqual(self.submit().status_code, 200)
        self.assertEqual(json.loads(self.feed.read_text()), self.previous)
        self.assertEqual(list((self.public / 'files/firmware/ota').iterdir()), [])
        draft = self.state / first.json['draft']
        self.assertEqual(json.loads((draft / 'metadata.json').read_text()), self.meta)
        for name, data in self.parts.items():
            self.assertEqual((draft / name).read_bytes(), data)

    def test_invalid_method_and_path(self):
        self.assertEqual(self.client.get(SERVICE.API).status_code, 404)
        self.assertEqual(self.client.post('/other', headers=self.headers).status_code, 404)

    def test_invalid_size_and_missing_part(self):
        self.assertEqual(self.client.post(SERVICE.API, headers=self.headers).status_code, 413)
        self.assertEqual(self.client.post(SERVICE.API, data=b'x' * (6 * 1024 ** 2 + 1),
                                          headers=self.headers).status_code, 413)
        self.assertEqual(self.submit(omit='bootloader').status_code, 400)

    def test_invalid_identity_hash_and_notes(self):
        for field, value in [('repository', 'other/project'), ('device', 'other'),
                             ('channel', 'beta'), ('tag', 'v1.2.5'), ('releaseNotes', '长' * 128)]:
            original = self.meta[field]
            self.meta[field] = value
            self.assertEqual(self.submit().status_code, 400, field)
            self.meta[field] = original
        self.parts['app'] += b'corrupt'
        self.assertEqual(self.submit().status_code, 400)

    def test_approval_installs_content_addressed_image_and_preserves_base(self):
        draft = self.submit().json['draft']
        SERVICE.approve(draft, self.public)
        feed = json.loads(self.feed.read_text())
        filename = self.meta['sha256']['app'] + '.bin'
        self.assertEqual(feed['url'], 'https://inkflow.zhangbing.tech/files/firmware/ota/' + filename)
        self.assertEqual(feed['version'], '1.2.4')
        self.assertEqual(feed['minimum_base_version'], self.previous['minimum_base_version'])
        self.assertEqual(feed['size'], len(self.parts['app']))
        self.assertEqual((self.public / 'files/firmware/ota' / filename).read_bytes(), self.parts['app'])
        with self.assertRaisesRegex(ValueError, 'version must increase'):
            SERVICE.approve(draft, self.public)

    def test_approval_rejects_beta_tampering_and_path_escape(self):
        with self.assertRaisesRegex(ValueError, 'invalid draft id'):
            SERVICE.approve('../escape', self.public)
        self.parts, self.meta = self.fixture('1.2.4-rc1')
        draft = self.submit().json['draft']
        with self.assertRaisesRegex(ValueError, 'stable channel'):
            SERVICE.approve(draft, self.public)
        self.parts, self.meta = self.fixture('1.2.4')
        draft = self.submit().json['draft']
        folder = self.state / draft
        (folder / 'app').write_bytes(b'corrupt')
        with self.assertRaisesRegex(ValueError, 'invalid app'):
            SERVICE.approve(draft, self.public)
        (folder / 'metadata.json').write_text('{}')
        with self.assertRaisesRegex(ValueError, 'metadata changed'):
            SERVICE.approve(draft, self.public)
        self.assertEqual(json.loads(self.feed.read_text()), self.previous)

    def test_version_order_and_bounds(self):
        self.assertLess(SERVICE.version_key('1.2.4-rc1'), SERVICE.version_key('1.2.4'))
        for version in ('1.2', '1.2.4-rc', '65536.0.0', '1.2.4/other', '１.2.4'):
            with self.assertRaises(ValueError):
                SERVICE.version_key(version)


if __name__ == '__main__':
    unittest.main()
