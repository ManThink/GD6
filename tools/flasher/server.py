#!/usr/bin/env python3
"""Zero-dependency reference backend for the ESP32 serial flasher tool.

Serves the flasher (index.html) and admin console (admin.html), and implements
the /api/firmware REST contract used by api.js. Firmware / filesystem images are
stored as plain files in a local store directory, each with a "<name>.type"
sidecar recording whether it is an app ("app") or filesystem ("fs") image.

Run:  python server.py [--host 127.0.0.1] [--port 8000] [--store DIR]
Then open http://127.0.0.1:8000/ in desktop Chrome / Edge / Opera.
"""
import argparse
import json
import os
import re
import time
from email.parser import BytesParser
from email.policy import default as email_policy
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import unquote, urlparse

import auth

HERE = os.path.dirname(os.path.abspath(__file__))

STATIC_TYPES = {
    '.html': 'text/html; charset=utf-8',
    '.js': 'application/javascript; charset=utf-8',
    '.mjs': 'application/javascript; charset=utf-8',
    '.css': 'text/css; charset=utf-8',
    '.json': 'application/json; charset=utf-8',
    '.svg': 'image/svg+xml',
    '.ico': 'image/x-icon',
    '.map': 'application/json',
}

# Image categories accepted by the management API and persisted in type sidecars.
VALID_TYPES = ('full', 'app', 'fs', 'bootloader', 'partition', 'otadata')

# Same heuristics (and order) as image-types.mjs guessImageType(): full and specific system-partition
# images are matched before the generic fs/app split, since e.g. "ota_data_initial"
# must classify as otadata, not get swept into app.
_FULL_HINT = re.compile(r'-full\.bin$', re.I)
_BOOTLOADER_HINT = re.compile(r'bootloader', re.I)
_PARTITION_HINT = re.compile(r'partition', re.I)
_OTADATA_HINT = re.compile(r'ota[-_ ]?data|otadata', re.I)
_FS_HINT = re.compile(
    r'spiffs|littlefs|little_fs|fatfs|filesystem|\bfs\b|\bdata\b|sp3|\.fs\.', re.I
)


def guess_type(name):
    name = name or ''
    if _FULL_HINT.search(name):
        return 'full'
    if _BOOTLOADER_HINT.search(name):
        return 'bootloader'
    if _PARTITION_HINT.search(name):
        return 'partition'
    if _OTADATA_HINT.search(name):
        return 'otadata'
    return 'fs' if _FS_HINT.search(name) else 'app'


def safe_name(name):
    """Reduce an untrusted name to a bare filename, or None if unsafe.

    Rejects empties, '.'/'..', the reserved '.type' suffix, and anything
    so a request can never escape the store directory.
    """
    name = unquote(name or '')
    if not name or name in ('.', '..'):
        return None
    if '/' in name or '\\' in name or '\x00' in name:
        return None
    if name.endswith('.type'):  # reserved for the per-image type sidecar
        return None
    return name


def parse_multipart(content_type, body):
    """Parse multipart/form-data bytes into ({field: value}, filename).

    Text fields decode to str; the 'file' field stays raw bytes. Uses the stdlib
    email parser because the cgi module was removed in Python 3.13.
    """
    header = ('Content-Type: %s\r\nMIME-Version: 1.0\r\n\r\n' % content_type).encode('utf-8')
    msg = BytesParser(policy=email_policy).parsebytes(header + body)
    fields = {}
    filename = None
    if not msg.is_multipart():
        return fields, filename
    for part in msg.iter_parts():
        pname = part.get_param('name', header='content-disposition')
        if pname is None:
            continue
        payload = part.get_payload(decode=True) or b''
        if pname == 'file':
            fields['file'] = payload
            filename = part.get_param('filename', header='content-disposition')
        else:
            fields[pname] = payload.decode('utf-8', 'replace').strip()
    return fields, filename


def list_images(store):
    """Return [{name, type, size, mtime}] for every image in the store dir."""
    items = []
    for fn in sorted(os.listdir(store)):
        if fn.endswith('.type'):
            continue  # metadata sidecar, not an image
        path = os.path.join(store, fn)
        if not os.path.isfile(path):
            continue
        st = os.stat(path)
        typ = None
        tpath = path + '.type'
        if os.path.isfile(tpath):
            with open(tpath, 'r', encoding='utf-8') as f:
                typ = f.read().strip()
        if typ not in VALID_TYPES:
            typ = guess_type(fn)
        items.append({
            'name': fn,
            'type': typ,
            'size': st.st_size,
            'mtime': int(st.st_mtime * 1000),  # ms — admin.js fmtDate() expects ms
        })
    return items


class Handler(BaseHTTPRequestHandler):
    server_version = 'esp-flasher-ref/1.0'

    @property
    def store(self):
        return self.server.store

    @property
    def users_path(self):
        return self.server.users_path

    def _now_ms(self):
        return int(time.time() * 1000)

    def _bearer_token(self):
        h = self.headers.get('Authorization', '')
        return h[7:].strip() if h.startswith('Bearer ') else None

    def _require_auth(self):
        """Return session dict, or send 401 and return None."""
        sess = auth.lookup_session(self._bearer_token())
        if sess is None:
            self._send_json({'error': 'unauthorized'}, 401)
            return None
        return sess

    def _require_admin(self):
        """Return session dict for an admin, or send 401/403 and return None."""
        sess = self._require_auth()
        if sess is None:
            return None
        if sess['role'] != 'admin':
            self._send_json({'error': 'forbidden'}, 403)
            return None
        return sess

    def _read_json(self):
        """Parse a JSON object body, or send 400 and return None."""
        try:
            length = int(self.headers.get('Content-Length') or 0)
        except (TypeError, ValueError):
            self._send_json({'error': 'bad content-length'}, 400)
            return None
        body = self.rfile.read(length) if length > 0 else b''
        try:
            obj = json.loads(body or b'{}')
        except ValueError:
            self._send_json({'error': 'bad json'}, 400)
            return None
        if not isinstance(obj, dict):
            self._send_json({'error': 'bad json'}, 400)
            return None
        return obj

    def _login(self):
        body = self._read_json()
        if body is None:
            return
        username = (body.get('username') or '').strip()
        password = body.get('password') or ''
        result = auth.authenticate(self.users_path, username, password)
        if result is None:
            self._send_json({'error': 'invalid credentials'}, 401)
            return
        user, role = result
        token = auth.create_session(user, role)
        self._send_json({'token': token, 'user': user, 'role': role,
                         'expires_in': auth.SESSION_TTL})

    # ---- response helpers ----
    def _cors(self):
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Access-Control-Allow-Methods', 'GET, POST, PUT, DELETE, OPTIONS')
        self.send_header('Access-Control-Allow-Headers', 'Content-Type, Authorization')

    def _send_json(self, obj, status=200):
        data = json.dumps(obj).encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', 'application/json; charset=utf-8')
        self.send_header('Content-Length', str(len(data)))
        self._cors()
        self.end_headers()
        self.wfile.write(data)

    def _send_bytes(self, data, ctype, status=200):
        self.send_response(status)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(data)))
        self._cors()
        self.end_headers()
        self.wfile.write(data)

    # ---- verbs ----
    def do_OPTIONS(self):
        self.send_response(204)
        self._cors()
        self.end_headers()

    def do_GET(self):
        path = urlparse(self.path).path
        if path == '/api/me':
            sess = self._require_auth()
            if sess is None:
                return
            self._send_json({'user': sess['user'], 'role': sess['role']})
            return
        if path == '/api/users':
            if self._require_admin() is None:
                return
            self._send_json(auth.list_users(self.users_path))
            return
        if path == '/api/firmware':
            if self._require_auth() is None:
                return
            self._send_json(list_images(self.store))
            return
        if path.startswith('/api/firmware/'):
            if self._require_auth() is None:
                return
            self._download(path[len('/api/firmware/'):])
            return
        self._serve_static(path)

    def do_POST(self):
        path = urlparse(self.path).path
        if path == '/api/login':
            self._login()
            return
        if path == '/api/logout':
            auth.drop_session(self._bearer_token())
            self.send_response(204)
            self._cors()
            self.end_headers()
            return
        if path == '/api/users':
            if self._require_admin() is None:
                return
            self._create_user()
            return
        if path == '/api/firmware':
            if self._require_admin() is None:
                return
            self._upload_firmware()
            return
        self._send_json({'error': 'not found'}, 404)

    def _upload_firmware(self):
        try:
            length = int(self.headers.get('Content-Length') or 0)
        except (TypeError, ValueError):
            self._send_json({'error': 'bad content-length'}, 400)
            return
        body = self.rfile.read(length) if length > 0 else b''
        fields, filename = parse_multipart(self.headers.get('Content-Type', ''), body)
        name = safe_name(fields.get('name') or filename)
        if name is None or 'file' not in fields:
            self._send_json({'error': 'missing file or name'}, 400)
            return
        typ = fields.get('type')
        if typ not in VALID_TYPES:
            typ = guess_type(name)
        with open(os.path.join(self.store, name), 'wb') as f:
            f.write(fields['file'])
        with open(os.path.join(self.store, name + '.type'), 'w', encoding='utf-8') as f:
            f.write(typ)
        self._send_json({'ok': True, 'name': name, 'type': typ})

    def do_PUT(self):
        path = urlparse(self.path).path
        if path.startswith('/api/users/'):
            if self._require_admin() is None:
                return
            self._update_user(unquote(path[len('/api/users/'):]))
            return
        self._send_json({'error': 'not found'}, 404)

    @staticmethod
    def _valid_username(name):
        return bool(name) and not any(c in name for c in '/\\\x00')

    def _create_user(self):
        body = self._read_json()
        if body is None:
            return
        username = (body.get('username') or '').strip()
        password = body.get('password') or ''
        role = body.get('role') or 'operator'
        if not username or not password:
            self._send_json({'error': 'missing username or password'}, 400)
            return
        if not self._valid_username(username):
            self._send_json({'error': 'invalid username'}, 400)
            return
        if role not in auth.ROLES:
            self._send_json({'error': 'invalid role'}, 400)
            return
        try:
            auth.create_user(self.users_path, username, password, role, self._now_ms())
        except KeyError:
            self._send_json({'error': 'user exists'}, 409)
            return
        self._send_json({'ok': True, 'username': username, 'role': role})

    def _update_user(self, username):
        if not self._valid_username(username):
            self._send_json({'error': 'invalid username'}, 400)
            return
        body = self._read_json()
        if body is None:
            return
        role = body.get('role')
        if role is not None and role not in auth.ROLES:
            self._send_json({'error': 'invalid role'}, 400)
            return
        try:
            auth.update_user(self.users_path, username,
                             password=body.get('password') or None, role=role)
        except KeyError:
            self._send_json({'error': 'not found'}, 404)
            return
        except ValueError as e:
            if 'last admin' in str(e):
                self._send_json({'error': 'cannot demote last admin'}, 409)
            else:
                self._send_json({'error': 'invalid role'}, 400)
            return
        self._send_json({'ok': True})

    def _delete_user(self, username):
        if not self._valid_username(username):
            self._send_json({'error': 'invalid username'}, 400)
            return
        try:
            auth.delete_user(self.users_path, username)
        except KeyError:
            self._send_json({'error': 'not found'}, 404)
            return
        except ValueError:
            self._send_json({'error': 'cannot delete last admin'}, 409)
            return
        self._send_json({'ok': True})

    def do_DELETE(self):
        path = urlparse(self.path).path
        if path.startswith('/api/users/'):
            if self._require_admin() is None:
                return
            self._delete_user(unquote(path[len('/api/users/'):]))
            return
        if not path.startswith('/api/firmware/'):
            self._send_json({'error': 'not found'}, 404)
            return
        if self._require_admin() is None:
            return
        name = safe_name(path[len('/api/firmware/'):])
        if name is None:
            self._send_json({'error': 'bad name'}, 400)
            return
        image_path = os.path.join(self.store, name)
        existed = os.path.isfile(image_path)
        for p in (image_path, image_path + '.type'):
            if os.path.isfile(p):
                os.remove(p)
        self._send_json({'ok': True} if existed else {'error': 'not found'},
                        200 if existed else 404)

    # ---- internals ----
    def _download(self, raw):
        name = safe_name(raw)
        if name is None:
            self._send_json({'error': 'bad name'}, 400)
            return
        path = os.path.join(self.store, name)
        if not os.path.isfile(path):
            self._send_json({'error': 'not found'}, 404)
            return
        with open(path, 'rb') as f:
            self._send_bytes(f.read(), 'application/octet-stream')

    def _serve_static(self, path):
        rel = unquote(path).lstrip('/')
        if rel == '':
            rel = 'index.html'
        full = os.path.normpath(os.path.join(HERE, rel))
        if full != HERE and not full.startswith(HERE + os.sep):
            self._send_json({'error': 'forbidden'}, 403)
            return
        # Only known static asset extensions are publicly served. This blocks
        # backend source (.py), the per-image .type sidecars, and any .bin.
        ext = os.path.splitext(full)[1].lower()
        # Never serve the user DB (password hashes) or anything in the firmware
        # store (use the auth-gated /api/firmware/<name> accessor instead),
        # regardless of how --users / --store were configured.
        real = os.path.realpath(full)
        users_real = os.path.realpath(self.users_path)
        store_real = os.path.realpath(self.store)
        blocked = (
            ext not in STATIC_TYPES
            or os.path.basename(full) == os.path.basename(self.users_path)
            or real == users_real
            or real == store_real
            or real.startswith(store_real + os.sep)
        )
        if blocked:
            self._send_json({'error': 'forbidden'}, 403)
            return
        if not os.path.isfile(full):
            self._send_json({'error': 'not found'}, 404)
            return
        ctype = STATIC_TYPES.get(ext, 'application/octet-stream')
        with open(full, 'rb') as f:
            self._send_bytes(f.read(), ctype)


def main():
    ap = argparse.ArgumentParser(description='ESP32 flasher reference backend')
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=8000)
    ap.add_argument('--store', default=os.path.join(HERE, 'firmware_store'))
    ap.add_argument('--users', default=os.path.join(HERE, 'users.json'))
    args = ap.parse_args()
    os.makedirs(args.store, exist_ok=True)
    seeded = auth.bootstrap_admin(args.users)
    httpd = ThreadingHTTPServer((args.host, args.port), Handler)
    httpd.store = args.store
    httpd.users_path = args.users
    print('ESP32 flasher tool on http://%s:%d/  (store: %s)' % (args.host, args.port, args.store))
    if seeded:
        print('  ! 首次运行：已创建默认管理员账号  admin / admin')
        print('  ! 请尽快登录后在「用户管理」中修改该密码。')
    print('Open in desktop Chrome / Edge / Opera. Ctrl+C to stop.')
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print('\nstopped.')
    finally:
        httpd.server_close()


if __name__ == '__main__':
    main()
