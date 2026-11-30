"""Inkflow OTA 草稿接收与本机审核发布 / Draft intake and local approval."""
import argparse
import fcntl
import hashlib
import hmac
import json
import os
import re
import tempfile
from pathlib import Path

from werkzeug.exceptions import HTTPException
from werkzeug.wrappers import Request, Response

STATE = Path('/var/lib/inkflow-submissions')
PUBLIC = Path('/opt/anx-reader-cloud/caddy_config/inkflow-ota/public')
PARTS = {'app': 0x500000, 'bootloader': 0x6000, 'partition-table': 4096, 'ota-data-initial': 8192}
API = '/api/v2/integrations/firmware/submissions'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def version_key(version):
    match = re.fullmatch(r'(\d{1,5})\.(\d{1,5})\.(\d{1,5})(?:-rc(\d{1,5}))?', version, re.ASCII)
    require(match, 'invalid version')
    parts = tuple(int(x) if x is not None else 65536 for x in match.groups())
    require(all(int(x) <= 65535 for x in match.groups() if x), 'version out of range')
    return parts


def validate(meta, parts):
    version = meta['version']
    version_key(version)
    require(meta['tag'] == 'v' + version and meta['repository'] == 'AceInAndroid/mogo-e4p' and meta['device'] == 'mogo-e4p', 'invalid release identity')
    require(meta['channel'] == ('beta' if '-rc' in version else 'stable'), 'invalid channel')
    require(re.fullmatch('[0-9a-f]{40}', meta['commit']) and re.fullmatch('[0-9]{1,24}', meta['runId']), 'invalid source')
    notes = meta['releaseNotes']
    require(isinstance(notes, str) and 0 < len(notes.encode()) <= 383 and '\0' not in notes, 'invalid notes')
    for name, limit in PARTS.items():
        data = parts[name]
        require(0 < len(data) <= limit and hashlib.sha256(data).hexdigest() == meta['sha256'][name], 'invalid ' + name)
    app = parts['app']
    require(len(app) >= 288 and app[0] == 0xe9 and app[12:14] == b'\x20\0' and app[32:36] == bytes.fromhex('3254cdab'), 'invalid S31 image')
    require(app[48:80].split(b'\0')[0] == version.encode() and app[80:112].split(b'\0')[0] == b'Read_Pico', 'invalid app descriptor')
    require(len(parts['ota-data-initial']) == 8192, 'invalid OTA data')


@Request.application
def application(req):
    def reply(status, **data):
        return Response(json.dumps(data), status=status, mimetype='application/json')
    if req.path != API or req.method != 'POST':
        return reply(404, error='not found')
    expected = (Path(os.environ['CREDENTIALS_DIRECTORY']) / 'token').read_bytes().strip()
    if not expected or not hmac.compare_digest(req.headers.get('Authorization', '').encode(), b'Bearer ' + expected):
        return reply(401, error='unauthorized')
    if not req.content_length or req.content_length > 6 * 1024 ** 2:
        return reply(413, error='invalid request size')
    try:
        files = req.files
        require(set(files) == set(PARTS) | {'metadata'} and all(len(files.getlist(k)) == 1 for k in files), 'invalid parts')
        raw = files['metadata'].read(8193)
        require(len(raw) <= 8192, 'oversize metadata')
        meta = json.loads(raw)
        parts = {k: files[k].read(limit + 1) for k, limit in PARTS.items()}
        validate(meta, parts)
    except (ValueError, KeyError, TypeError, HTTPException):
        return reply(400, error='invalid submission')
    canonical = json.dumps(meta, sort_keys=True, ensure_ascii=False).encode()
    identity = hashlib.sha256(canonical).hexdigest()
    dest = STATE / identity
    with (STATE / '.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if dest.is_dir():
            return reply(200, draft=identity)
        if sum(1 for p in STATE.iterdir() if p.is_dir()) >= 100:
            return reply(507, error='draft storage full')
        with tempfile.TemporaryDirectory(dir=STATE) as tmp:
            folder = Path(tmp) / 'draft'
            folder.mkdir()
            (folder / 'metadata.json').write_bytes(canonical)
            for k, data in parts.items():
                (folder / k).write_bytes(data)
            folder.rename(dest)
    return reply(201, draft=identity)


def approve(identity, public):
    require(re.fullmatch('[0-9a-f]{64}', identity), 'invalid draft id')
    folder = STATE / identity
    raw = (folder / 'metadata.json').read_bytes()
    require(hashlib.sha256(raw).hexdigest() == identity, 'metadata changed')
    meta = json.loads(raw)
    parts = {k: (folder / k).read_bytes() for k in PARTS}
    validate(meta, parts)
    require(meta['channel'] == 'stable', 'production feed requires stable channel')
    feed = public / 'api/v2/ota/devices/mogo-e4p/update.json'
    with (public.parent / '.publish.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        old = json.loads(feed.read_bytes())
        require(version_key(meta['version']) > version_key(old['version']), 'version must increase')
        digest = meta['sha256']['app']
        filename = digest + '.bin'
        image = public / 'files/firmware/ota' / filename
        manifest = dict(schema=1, version=meta['version'], project='Read_Pico', board='METALIO-EINK4P', layout='mogo-e4p-dual-5m-v1', minimum_base_version=old['minimum_base_version'], url='https://inkflow.zhangbing.tech/files/firmware/ota/' + filename, sha256=digest, notes=meta['releaseNotes'], size=len(parts['app']))
        for path, data in [(image, parts['app']), (feed, json.dumps(manifest, ensure_ascii=False).encode())]:
            with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
                out.write(data)
                os.fchmod(out.fileno(), 0o644)
            os.replace(out.name, path)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('draft')
    args = parser.parse_args()
    approve(args.draft, PUBLIC)
