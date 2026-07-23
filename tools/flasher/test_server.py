import http.client
import json
import os
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer

import server


def build_multipart(name, typ, filename, file_bytes):
    """Construct a multipart/form-data body like the browser FormData does."""
    boundary = '----testBoundaryXYZ'
    parts = []

    def field(field_name, value):
        parts.append(('--%s' % boundary).encode())
        parts.append(('Content-Disposition: form-data; name="%s"' % field_name).encode())
        parts.append(b'')
        parts.append(value.encode())

    field('name', name)
    field('type', typ)
    parts.append(('--%s' % boundary).encode())
    parts.append(
        ('Content-Disposition: form-data; name="file"; filename="%s"' % filename).encode()
    )
    parts.append(b'Content-Type: application/octet-stream')
    parts.append(b'')
    parts.append(file_bytes)
    parts.append(('--%s--' % boundary).encode())
    parts.append(b'')
    body = b'\r\n'.join(parts)
    return 'multipart/form-data; boundary=%s' % boundary, body


class HelperTests(unittest.TestCase):
    def test_guess_type(self):
        self.assertEqual(server.guess_type('GD6-1.2.3-EU868-full.bin'), 'full')
        self.assertEqual(server.guess_type('littlefs.bin'), 'fs')
        self.assertEqual(server.guess_type('spiffs_data.bin'), 'fs')
        self.assertEqual(server.guess_type('filesystem.img'), 'fs')
        self.assertEqual(server.guess_type('firmware.bin'), 'app')
        self.assertEqual(server.guess_type('app_v2.bin'), 'app')
        # system-partition images classify to their own type, checked before fs/app
        self.assertEqual(server.guess_type('bootloader.bin'), 'bootloader')
        self.assertEqual(server.guess_type('partition-table.bin'), 'partition')
        self.assertEqual(server.guess_type('partitions.bin'), 'partition')
        self.assertEqual(server.guess_type('ota_data_initial.bin'), 'otadata')
        self.assertEqual(server.guess_type('otadata.bin'), 'otadata')

    def test_safe_name_rejects_traversal(self):
        self.assertIsNone(server.safe_name('../server.py'))
        self.assertIsNone(server.safe_name('a/b.bin'))
        self.assertIsNone(server.safe_name('a\\b.bin'))
        self.assertIsNone(server.safe_name('..%2f..%2fserver.py'))  # unquotes to ../../server.py
        self.assertIsNone(server.safe_name('..'))
        self.assertIsNone(server.safe_name(''))
        self.assertIsNone(server.safe_name('firmware.bin.type'))  # reserved sidecar suffix
        self.assertEqual(server.safe_name('firmware.bin'), 'firmware.bin')

    def test_parse_multipart(self):
        ctype, body = build_multipart('fw.bin', 'app', 'fw.bin', b'\x00\x01\x02BIN')
        fields, filename = server.parse_multipart(ctype, body)
        self.assertEqual(fields['name'], 'fw.bin')
        self.assertEqual(fields['type'], 'app')
        self.assertEqual(fields['file'], b'\x00\x01\x02BIN')
        self.assertEqual(filename, 'fw.bin')

    def test_parse_multipart_binary_safe(self):
        # CRLFs, leading dashes, and high bytes in the payload must survive byte-for-byte
        # (the payload deliberately does NOT contain the actual multipart boundary).
        payload = b'\r\n--notTheBoundary\r\nline2\r\n\x00\xff\x80\r\n----\r\nEND'
        ctype, body = build_multipart('blob.bin', 'fs', 'blob.bin', payload)
        fields, _ = server.parse_multipart(ctype, body)
        self.assertEqual(fields['file'], payload)

    def test_list_images_reads_type_sidecar_and_falls_back(self):
        store = tempfile.mkdtemp()
        with open(os.path.join(store, 'app_v1.bin'), 'wb') as f:
            f.write(b'1234')
        with open(os.path.join(store, 'app_v1.bin.type'), 'w', encoding='utf-8') as f:
            f.write('app')
        with open(os.path.join(store, 'littlefs.bin'), 'wb') as f:
            f.write(b'56789')
        items = {it['name']: it for it in server.list_images(store)}
        self.assertEqual(set(items), {'app_v1.bin', 'littlefs.bin'})
        self.assertEqual(items['app_v1.bin']['type'], 'app')
        self.assertEqual(items['app_v1.bin']['size'], 4)
        self.assertEqual(items['littlefs.bin']['type'], 'fs')
        self.assertIsInstance(items['littlefs.bin']['mtime'], int)


class EndpointTests(unittest.TestCase):
    def setUp(self):
        import auth
        self.tmp = tempfile.mkdtemp()
        self.store = os.path.join(self.tmp, 'store')
        os.makedirs(self.store, exist_ok=True)
        self.users = os.path.join(self.tmp, 'users.json')
        auth.clear_sessions()
        auth.bootstrap_admin(self.users)
        self.httpd = ThreadingHTTPServer(('127.0.0.1', 0), server.Handler)
        self.httpd.store = self.store
        self.httpd.users_path = self.users
        self.port = self.httpd.server_address[1]
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()
        self.token = self._login_token()

    def tearDown(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        import auth
        auth.clear_sessions()

    def _conn(self):
        return http.client.HTTPConnection('127.0.0.1', self.port, timeout=5)

    def _login_token(self):
        body = json.dumps({'username': 'admin', 'password': 'admin'})
        c = self._conn()
        c.request('POST', '/api/login', body=body,
                  headers={'Content-Type': 'application/json',
                           'Content-Length': str(len(body))})
        r = c.getresponse()
        data = json.loads(r.read()); c.close()
        return data['token']

    def _auth(self, extra=None):
        h = {'Authorization': 'Bearer ' + self.token}
        if extra:
            h.update(extra)
        return h

    def test_full_roundtrip(self):
        payload = b'\xde\xad\xbe\xef' * 64
        ctype, body = build_multipart('app_v1.bin', 'app', 'app_v1.bin', payload)

        c = self._conn()
        c.request('POST', '/api/firmware', body=body,
                  headers=self._auth({'Content-Type': ctype, 'Content-Length': str(len(body))}))
        r = c.getresponse()
        self.assertEqual(r.status, 200)
        r.read(); c.close()

        c = self._conn(); c.request('GET', '/api/firmware', headers=self._auth()); r = c.getresponse()
        self.assertEqual(r.status, 200)
        lst = json.loads(r.read()); c.close()
        self.assertEqual(len(lst), 1)
        self.assertEqual(lst[0]['name'], 'app_v1.bin')
        self.assertEqual(lst[0]['type'], 'app')
        self.assertEqual(lst[0]['size'], len(payload))

        c = self._conn(); c.request('GET', '/api/firmware/app_v1.bin', headers=self._auth()); r = c.getresponse()
        self.assertEqual(r.status, 200)
        self.assertEqual(r.read(), payload); c.close()

        c = self._conn(); c.request('DELETE', '/api/firmware/app_v1.bin', headers=self._auth()); r = c.getresponse()
        self.assertEqual(r.status, 200); r.read(); c.close()

        c = self._conn(); c.request('GET', '/api/firmware', headers=self._auth()); r = c.getresponse()
        self.assertEqual(json.loads(r.read()), []); c.close()

    def test_full_image_upload_list_and_download(self):
        name = 'GD6-1.2.3-EU868-full.bin'
        payload = b'\xa5' * (8 * 1024 * 1024)
        ctype, body = build_multipart(name, 'full', name, payload)

        c = self._conn()
        c.request('POST', '/api/firmware', body=body,
                  headers=self._auth({'Content-Type': ctype, 'Content-Length': str(len(body))}))
        r = c.getresponse()
        self.assertEqual(r.status, 200)
        r.read(); c.close()

        c = self._conn(); c.request('GET', '/api/firmware', headers=self._auth()); r = c.getresponse()
        self.assertEqual(r.status, 200)
        lst = json.loads(r.read()); c.close()
        self.assertEqual(len(lst), 1)
        self.assertEqual(lst[0]['name'], name)
        self.assertEqual(lst[0]['type'], 'full')
        self.assertEqual(lst[0]['size'], len(payload))

        c = self._conn(); c.request('GET', '/api/firmware/' + name, headers=self._auth()); r = c.getresponse()
        self.assertEqual(r.status, 200)
        self.assertEqual(r.read(), payload); c.close()

    def test_download_missing_is_404(self):
        c = self._conn(); c.request('GET', '/api/firmware/nope.bin', headers=self._auth()); r = c.getresponse()
        self.assertEqual(r.status, 404); r.read(); c.close()

    def test_download_traversal_rejected(self):
        c = self._conn()
        c.request('GET', '/api/firmware/..%2f..%2fserver.py', headers=self._auth())
        r = c.getresponse()
        self.assertIn(r.status, (400, 404))
        r.read(); c.close()

    def test_static_index_served(self):
        c = self._conn(); c.request('GET', '/'); r = c.getresponse()
        self.assertEqual(r.status, 200)
        self.assertTrue(r.getheader('Content-Type', '').startswith('text/html'))
        r.read(); c.close()

    def test_static_mjs_served_as_javascript(self):
        c = self._conn(); c.request('GET', '/reset.mjs'); r = c.getresponse()
        self.assertEqual(r.status, 200)
        self.assertTrue(r.getheader('Content-Type', '').startswith('application/javascript'))
        r.read(); c.close()

    def test_options_preflight(self):
        c = self._conn(); c.request('OPTIONS', '/api/firmware'); r = c.getresponse()
        self.assertEqual(r.status, 204)
        self.assertEqual(r.getheader('Access-Control-Allow-Origin'), '*')
        r.read(); c.close()

    def test_type_sidecar_overrides_name_guess(self):
        # name guesses 'app', but we declare 'fs' — the listing must reflect the
        # persisted sidecar, NOT the name heuristic (guards against a broken sidecar write).
        self.assertEqual(server.guess_type('myimage.bin'), 'app')  # precondition
        ctype, body = build_multipart('myimage.bin', 'fs', 'myimage.bin', b'data' * 16)
        c = self._conn()
        c.request('POST', '/api/firmware', body=body,
                  headers=self._auth({'Content-Type': ctype, 'Content-Length': str(len(body))}))
        r = c.getresponse(); self.assertEqual(r.status, 200); r.read(); c.close()

        c = self._conn(); c.request('GET', '/api/firmware', headers=self._auth()); r = c.getresponse()
        lst = json.loads(r.read()); c.close()
        self.assertEqual(len(lst), 1)
        self.assertEqual(lst[0]['name'], 'myimage.bin')
        self.assertEqual(lst[0]['type'], 'fs')

    def test_post_without_multipart_is_400(self):
        body = b'not multipart'
        c = self._conn()
        c.request('POST', '/api/firmware', body=body,
                  headers=self._auth({'Content-Type': 'text/plain', 'Content-Length': str(len(body))}))
        r = c.getresponse()
        self.assertEqual(r.status, 400)
        r.read(); c.close()

    def test_firmware_requires_auth(self):
        c = self._conn(); c.request('GET', '/api/firmware'); r = c.getresponse()
        self.assertEqual(r.status, 401); r.read(); c.close()

    def test_static_does_not_serve_secrets_or_source(self):
        # backend source and the per-image type route must not be downloadable
        for p in ['/server.py', '/auth.py', '/users.json', '/test_server.py']:
            c = self._conn(); c.request('GET', p); r = c.getresponse()
            self.assertNotEqual(r.status, 200, 'static route exposed %s' % p)
            r.read(); c.close()

    def test_firmware_write_requires_admin(self):
        import auth
        # no token at all -> 401 on writes and on download
        for method, path in [('POST', '/api/firmware'),
                             ('DELETE', '/api/firmware/x.bin'),
                             ('GET', '/api/firmware/x.bin')]:
            c = self._conn(); c.request(method, path); r = c.getresponse()
            self.assertEqual(r.status, 401, '%s %s' % (method, path)); r.read(); c.close()
        # operator token -> 403 on writes, 200 on read
        auth.create_user(self.users, 'op1', 'pw', 'operator', 1)
        ob = json.dumps({'username': 'op1', 'password': 'pw'})
        c = self._conn()
        c.request('POST', '/api/login', body=ob,
                  headers={'Content-Type': 'application/json', 'Content-Length': str(len(ob))})
        optok = json.loads(c.getresponse().read())['token']; c.close()
        oh = {'Authorization': 'Bearer ' + optok}
        c = self._conn(); c.request('POST', '/api/firmware', body=b'', headers=oh); r = c.getresponse()
        self.assertEqual(r.status, 403); r.read(); c.close()
        c = self._conn(); c.request('DELETE', '/api/firmware/x.bin', headers=oh); r = c.getresponse()
        self.assertEqual(r.status, 403); r.read(); c.close()
        c = self._conn(); c.request('GET', '/api/firmware', headers=oh); r = c.getresponse()
        self.assertEqual(r.status, 200); r.read(); c.close()


if __name__ == '__main__':
    unittest.main()
