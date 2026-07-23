import os
import tempfile
import unittest

import auth
import http.client
import json as _json
import threading as _threading
from http.server import ThreadingHTTPServer

import server


class HashTests(unittest.TestCase):
    def test_hash_roundtrip(self):
        salt_hex, hash_hex = auth.hash_password('s3cret')
        self.assertEqual(len(bytes.fromhex(salt_hex)), 16)
        record = {'salt': salt_hex, 'hash': hash_hex, 'iterations': auth.PBKDF2_ITERATIONS}
        self.assertTrue(auth.verify_password('s3cret', record))
        self.assertFalse(auth.verify_password('wrong', record))

    def test_hash_is_salted(self):
        a = auth.hash_password('same')[1]
        b = auth.hash_password('same')[1]
        self.assertNotEqual(a, b)  # different random salt -> different hash

    def test_verify_bad_record_is_false(self):
        self.assertFalse(auth.verify_password('x', {}))


class UserStoreTests(unittest.TestCase):
    def setUp(self):
        self.path = os.path.join(tempfile.mkdtemp(), 'users.json')

    def test_bootstrap_seeds_admin_once(self):
        self.assertTrue(auth.bootstrap_admin(self.path))      # first time seeds
        self.assertFalse(auth.bootstrap_admin(self.path))     # already has users
        users = auth.load_users(self.path)['users']
        self.assertIn('admin', users)
        self.assertEqual(users['admin']['role'], 'admin')
        self.assertNotIn('password', users['admin'])          # only salt+hash stored

    def test_authenticate(self):
        auth.bootstrap_admin(self.path)
        self.assertEqual(auth.authenticate(self.path, 'admin', 'admin'), ('admin', 'admin'))
        self.assertIsNone(auth.authenticate(self.path, 'admin', 'bad'))
        self.assertIsNone(auth.authenticate(self.path, 'ghost', 'admin'))

    def test_create_update_delete(self):
        auth.bootstrap_admin(self.path)
        auth.create_user(self.path, 'op1', 'pw', 'operator', 1)
        self.assertEqual(auth.authenticate(self.path, 'op1', 'pw'), ('op1', 'operator'))
        with self.assertRaises(KeyError):
            auth.create_user(self.path, 'op1', 'pw', 'operator', 1)  # duplicate
        auth.update_user(self.path, 'op1', password='new')
        self.assertEqual(auth.authenticate(self.path, 'op1', 'new'), ('op1', 'operator'))
        auth.update_user(self.path, 'op1', role='admin')
        self.assertEqual(auth.authenticate(self.path, 'op1', 'new'), ('op1', 'admin'))
        auth.delete_user(self.path, 'op1')
        self.assertIsNone(auth.authenticate(self.path, 'op1', 'new'))

    def test_last_admin_guards(self):
        auth.bootstrap_admin(self.path)                        # only admin
        with self.assertRaises(ValueError):
            auth.delete_user(self.path, 'admin')               # cannot delete last admin
        with self.assertRaises(ValueError):
            auth.update_user(self.path, 'admin', role='operator')  # cannot demote last admin

    def test_list_users_hides_secrets(self):
        auth.bootstrap_admin(self.path)
        rows = auth.list_users(self.path)
        self.assertEqual(rows[0]['username'], 'admin')
        self.assertNotIn('hash', rows[0])
        self.assertNotIn('salt', rows[0])


class SessionTests(unittest.TestCase):
    def tearDown(self):
        auth.clear_sessions()

    def test_create_lookup_drop(self):
        tk = auth.create_session('admin', 'admin')
        self.assertTrue(tk)
        sess = auth.lookup_session(tk)
        self.assertEqual(sess['user'], 'admin')
        self.assertEqual(sess['role'], 'admin')
        auth.drop_session(tk)
        self.assertIsNone(auth.lookup_session(tk))

    def test_expired_token_rejected(self):
        tk = auth.create_session('admin', 'admin', ttl=-1)  # already expired
        self.assertIsNone(auth.lookup_session(tk))

    def test_empty_and_unknown_token(self):
        self.assertIsNone(auth.lookup_session(''))
        self.assertIsNone(auth.lookup_session('nope'))


class _ServerCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.users = os.path.join(self.tmp, 'users.json')
        auth.clear_sessions()
        auth.bootstrap_admin(self.users)  # admin / admin
        self.httpd = ThreadingHTTPServer(('127.0.0.1', 0), server.Handler)
        self.httpd.store = self.tmp
        self.httpd.users_path = self.users
        self.port = self.httpd.server_address[1]
        self.thread = _threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    def tearDown(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        auth.clear_sessions()

    def _conn(self):
        return http.client.HTTPConnection('127.0.0.1', self.port, timeout=5)

    def _login(self, username='admin', password='admin'):
        c = self._conn()
        body = _json.dumps({'username': username, 'password': password})
        c.request('POST', '/api/login', body=body,
                  headers={'Content-Type': 'application/json',
                           'Content-Length': str(len(body))})
        r = c.getresponse()
        data = _json.loads(r.read()); c.close()
        return r.status, data

    def _get(self, path, token=None):
        c = self._conn()
        h = {'Authorization': 'Bearer ' + token} if token else {}
        c.request('GET', path, headers=h)
        r = c.getresponse()
        raw = r.read(); c.close()
        try:
            return r.status, _json.loads(raw)
        except ValueError:
            return r.status, raw


class LoginTests(_ServerCase):
    def test_login_success_and_me(self):
        status, data = self._login()
        self.assertEqual(status, 200)
        self.assertIn('token', data)
        self.assertEqual(data['role'], 'admin')
        s, me = self._get('/api/me', data['token'])
        self.assertEqual(s, 200)
        self.assertEqual(me, {'user': 'admin', 'role': 'admin'})

    def test_login_bad_password_401(self):
        status, _ = self._login(password='nope')
        self.assertEqual(status, 401)

    def test_me_without_token_401(self):
        status, _ = self._get('/api/me')
        self.assertEqual(status, 401)

    def test_logout_invalidates_token(self):
        _, data = self._login()
        tok = data['token']
        c = self._conn()
        c.request('POST', '/api/logout', headers={'Authorization': 'Bearer ' + tok})
        r = c.getresponse(); r.read(); c.close()
        self.assertEqual(r.status, 204)
        s, _ = self._get('/api/me', tok)
        self.assertEqual(s, 401)


class UserApiTests(_ServerCase):
    def _send(self, method, path, token, obj=None):
        c = self._conn()
        body = _json.dumps(obj) if obj is not None else ''
        h = {'Authorization': 'Bearer ' + token}
        if obj is not None:
            h['Content-Type'] = 'application/json'
            h['Content-Length'] = str(len(body))
        c.request(method, path, body=body, headers=h)
        r = c.getresponse()
        raw = r.read(); c.close()
        try:
            return r.status, _json.loads(raw)
        except ValueError:
            return r.status, raw

    def test_admin_user_crud(self):
        _, d = self._login()
        tok = d['token']
        s, _ = self._send('POST', '/api/users', tok,
                          {'username': 'op1', 'password': 'pw', 'role': 'operator'})
        self.assertEqual(s, 200)
        s, rows = self._get('/api/users', tok)
        self.assertEqual(s, 200)
        self.assertEqual({r['username'] for r in rows}, {'admin', 'op1'})
        s, _ = self._send('PUT', '/api/users/op1', tok, {'role': 'admin'})
        self.assertEqual(s, 200)
        s, rows = self._get('/api/users', tok)
        self.assertEqual(s, 200)
        self.assertEqual({r['username']: r['role'] for r in rows}['op1'], 'admin')
        s, _ = self._send('DELETE', '/api/users/op1', tok)
        self.assertEqual(s, 200)

    def test_duplicate_user_409(self):
        _, d = self._login(); tok = d['token']
        self._send('POST', '/api/users', tok,
                   {'username': 'op1', 'password': 'pw', 'role': 'operator'})
        s, _ = self._send('POST', '/api/users', tok,
                          {'username': 'op1', 'password': 'pw', 'role': 'operator'})
        self.assertEqual(s, 409)

    def test_delete_last_admin_409(self):
        _, d = self._login(); tok = d['token']
        s, _ = self._send('DELETE', '/api/users/admin', tok)
        self.assertEqual(s, 409)

    def test_operator_forbidden(self):
        _, d = self._login(); tok = d['token']
        self._send('POST', '/api/users', tok,
                   {'username': 'op1', 'password': 'pw', 'role': 'operator'})
        _, od = self._login('op1', 'pw')
        optok = od['token']
        s, _ = self._get('/api/users', optok)
        self.assertEqual(s, 403)                       # operator can't list users
        s, _ = self._send('POST', '/api/users', optok,
                          {'username': 'x', 'password': 'y', 'role': 'operator'})
        self.assertEqual(s, 403)
        s, _ = self._send('PUT', '/api/users/admin', optok, {'role': 'operator'})
        self.assertEqual(s, 403)
        s, _ = self._send('DELETE', '/api/users/admin', optok)
        self.assertEqual(s, 403)


    def test_user_validation_and_status_codes(self):
        _, d = self._login(); tok = d['token']
        # invalid username on create -> 400
        s, _ = self._send('POST', '/api/users', tok,
                          {'username': 'a/b', 'password': 'pw', 'role': 'operator'})
        self.assertEqual(s, 400)
        # missing password -> 400
        s, _ = self._send('POST', '/api/users', tok,
                          {'username': 'op2', 'role': 'operator'})
        self.assertEqual(s, 400)
        # invalid role -> 400
        s, _ = self._send('POST', '/api/users', tok,
                          {'username': 'op2', 'password': 'pw', 'role': 'superuser'})
        self.assertEqual(s, 400)
        # PUT missing user -> 404
        s, _ = self._send('PUT', '/api/users/ghost', tok, {'role': 'operator'})
        self.assertEqual(s, 404)
        # DELETE missing user -> 404
        s, _ = self._send('DELETE', '/api/users/ghost', tok)
        self.assertEqual(s, 404)
        # PUT password change -> can log in with new password
        self._send('POST', '/api/users', tok,
                   {'username': 'op3', 'password': 'old', 'role': 'operator'})
        s, _ = self._send('PUT', '/api/users/op3', tok, {'password': 'newpw'})
        self.assertEqual(s, 200)
        status, _ = self._login('op3', 'newpw')
        self.assertEqual(status, 200)
        status, _ = self._login('op3', 'old')
        self.assertEqual(status, 401)


if __name__ == '__main__':
    unittest.main()
