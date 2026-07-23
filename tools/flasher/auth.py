"""Authentication for the flasher tool: user store, password hashing, sessions.

Zero external dependencies (stdlib only), mirroring server.py. Imported by
server.py; contains no HTTP logic.
"""
import hashlib
import hmac
import json
import os
import secrets
import threading
import time

PBKDF2_ITERATIONS = 200000
SESSION_TTL = 12 * 3600  # seconds
ROLES = ('admin', 'operator')

_users_lock = threading.Lock()
_sessions_lock = threading.Lock()
_SESSIONS = {}  # token -> {"user": str, "role": str, "exp": float}


# ---- password hashing ----
def hash_password(password, salt=None, iterations=PBKDF2_ITERATIONS):
    """Return (salt_hex, hash_hex). Generates a random 16-byte salt if none given."""
    if salt is None:
        salt = os.urandom(16)
    elif isinstance(salt, str):
        salt = bytes.fromhex(salt)
    dk = hashlib.pbkdf2_hmac('sha256', password.encode('utf-8'), salt, iterations)
    return salt.hex(), dk.hex()


def verify_password(password, record):
    """Constant-time check of a password against a stored user record."""
    try:
        _, computed = hash_password(
            password, salt=record['salt'],
            iterations=record.get('iterations', PBKDF2_ITERATIONS))
    except (AttributeError, KeyError, ValueError, TypeError):
        return False
    return hmac.compare_digest(computed, record.get('hash', ''))


# ---- user store ----
def _load_users_unlocked(path):
    if not os.path.isfile(path):
        return {'version': 1, 'users': {}}
    try:
        with open(path, 'r', encoding='utf-8') as f:
            data = json.load(f)
    except (ValueError, OSError):
        return {'version': 1, 'users': {}}
    if not isinstance(data, dict) or not isinstance(data.get('users'), dict):
        return {'version': 1, 'users': {}}
    return data


def _save_users_unlocked(path, data):
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(data, f, indent=2)
    os.replace(tmp, path)


def load_users(path):
    with _users_lock:
        return _load_users_unlocked(path)


def save_users(path, data):
    with _users_lock:
        _save_users_unlocked(path, data)


def _admin_count(users):
    return sum(1 for r in users.values() if r.get('role') == 'admin')


def make_user_record(password, role, created_ms):
    if role not in ROLES:
        raise ValueError('invalid role: %s' % role)
    salt_hex, hash_hex = hash_password(password)
    return {
        'role': role,
        'algo': 'pbkdf2_sha256',
        'iterations': PBKDF2_ITERATIONS,
        'salt': salt_hex,
        'hash': hash_hex,
        'created': created_ms,
    }


def bootstrap_admin(path, default_password='admin'):
    """Seed an 'admin' user if the store has no users. Returns True if it seeded."""
    with _users_lock:
        data = _load_users_unlocked(path)
        if data.get('users'):
            return False
        data['version'] = 1
        data['users'] = {
            'admin': make_user_record(default_password, 'admin', int(time.time() * 1000))
        }
        _save_users_unlocked(path, data)
        return True


def authenticate(path, username, password):
    """Return (username, role) on success, else None."""
    data = load_users(path)
    rec = data.get('users', {}).get(username)
    if rec is None or not verify_password(password, rec):
        return None
    return username, rec['role']


def list_users(path):
    data = load_users(path)
    return [
        {'username': u, 'role': r.get('role'), 'created': r.get('created')}
        for u, r in sorted(data.get('users', {}).items())
    ]


def create_user(path, username, password, role, created_ms):
    """Raise KeyError if the user already exists."""
    with _users_lock:
        data = _load_users_unlocked(path)
        users = data.setdefault('users', {})
        if username in users:
            raise KeyError('exists')
        users[username] = make_user_record(password, role, created_ms)
        _save_users_unlocked(path, data)


def update_user(path, username, password=None, role=None):
    """Raise KeyError if missing, ValueError on bad role / last-admin demotion."""
    with _users_lock:
        data = _load_users_unlocked(path)
        users = data.setdefault('users', {})
        rec = users.get(username)
        if rec is None:
            raise KeyError('not found')
        if role is not None:
            if role not in ROLES:
                raise ValueError('invalid role')
            if rec.get('role') == 'admin' and role != 'admin' and _admin_count(users) <= 1:
                raise ValueError('last admin')
            rec['role'] = role
        if password:
            salt_hex, hash_hex = hash_password(password)
            rec['salt'], rec['hash'] = salt_hex, hash_hex
            rec['iterations'] = PBKDF2_ITERATIONS
        _save_users_unlocked(path, data)


def delete_user(path, username):
    """Raise KeyError if missing, ValueError if deleting the last admin."""
    with _users_lock:
        data = _load_users_unlocked(path)
        users = data.setdefault('users', {})
        rec = users.get(username)
        if rec is None:
            raise KeyError('not found')
        if rec.get('role') == 'admin' and _admin_count(users) <= 1:
            raise ValueError('last admin')
        del users[username]
        _save_users_unlocked(path, data)


# ---- sessions (in-memory, lost on restart) ----
def create_session(user, role, ttl=SESSION_TTL):
    token = secrets.token_urlsafe(32)
    with _sessions_lock:
        _SESSIONS[token] = {'user': user, 'role': role, 'exp': time.time() + ttl}
    return token


def lookup_session(token):
    """Return a copy of the session record if valid & unexpired, else None."""
    if not token:
        return None
    with _sessions_lock:
        rec = _SESSIONS.get(token)
        if rec is None:
            return None
        if rec['exp'] < time.time():
            _SESSIONS.pop(token, None)
            return None
        return dict(rec)


def drop_session(token):
    with _sessions_lock:
        _SESSIONS.pop(token, None)


def clear_sessions():
    """Test helper: wipe all sessions."""
    with _sessions_lock:
        _SESSIONS.clear()
