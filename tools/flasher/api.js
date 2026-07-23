// Shared backend API client — talks to a real HTTP firmware server.
// Adds bearer-token auth: a token from /api/login is stored in localStorage and
// attached to every request; any 401 clears it and bounces to the login page.

const KEY = 'esp_api_base';
const TOKEN_KEY = 'esp_token';

export function apiBase(){
  const p = new URLSearchParams(location.search).get('api');
  if(p != null){ localStorage.setItem(KEY, p); }
  return localStorage.getItem(KEY) || '';
}
export function setApiBase(v){ localStorage.setItem(KEY, (v||'').trim().replace(/\/$/,'')); }

export function getToken(){ return localStorage.getItem(TOKEN_KEY) || ''; }
export function setToken(t){ if(t) localStorage.setItem(TOKEN_KEY, t); else localStorage.removeItem(TOKEN_KEY); }

function authHeaders(extra){
  const h = Object.assign({}, extra||{});
  const tk = getToken();
  if(tk) h['Authorization'] = 'Bearer ' + tk;
  return h;
}
function onUnauthorized(){
  setToken(null);
  if(!/\/login\.html$/.test(location.pathname)) location.href = 'login.html';
}
// central fetch: injects auth header, intercepts 401 (except the caller opts out)
async function authFetch(url, opts={}){
  const res = await fetch(url, Object.assign({}, opts, {
    headers: authHeaders(opts.headers), cache:'no-store',
  }));
  if(res.status === 401){ onUnauthorized(); throw new Error('unauthorized'); }
  return res;
}
async function jsonOrThrow(res){
  if(!res.ok){ const e = await res.json().catch(()=>({})); throw new Error(e.error || ('HTTP '+res.status)); }
  return res.json().catch(()=>({}));
}

// ---------- auth ----------
export async function login(username, password){
  const res = await fetch(apiBase()+'/api/login', {
    method:'POST', headers:{'Content-Type':'application/json'},
    body: JSON.stringify({ username, password }),
  });
  const data = await jsonOrThrow(res);     // throws on 401 with server error message
  setToken(data.token);
  return data;                             // {token,user,role,expires_in}
}
export async function logout(){
  try{ await authFetch(apiBase()+'/api/logout', { method:'POST' }); }catch(e){}
  setToken(null);
}
export async function me(){                // returns {user,role}, or null on any failure (incl. network) — no redirect
  try{
    const res = await fetch(apiBase()+'/api/me', { headers: authHeaders(), cache:'no-store' });
    if(!res.ok) return null;
    return await res.json();
  }catch(e){ return null; }              // network down etc. -> treat as not-authenticated, caller decides
}

// ---------- users (admin) ----------
export async function listUsers(){
  return jsonOrThrow(await authFetch(apiBase()+'/api/users'));
}
export async function createUser(username, password, role){
  return jsonOrThrow(await authFetch(apiBase()+'/api/users', {
    method:'POST', headers:{'Content-Type':'application/json'},
    body: JSON.stringify({ username, password, role }),
  }));
}
export async function updateUser(username, patch){   // patch: {password?, role?}
  return jsonOrThrow(await authFetch(apiBase()+'/api/users/'+encodeURIComponent(username), {
    method:'PUT', headers:{'Content-Type':'application/json'},
    body: JSON.stringify(patch||{}),
  }));
}
export async function deleteUser(username){
  return jsonOrThrow(await authFetch(apiBase()+'/api/users/'+encodeURIComponent(username), { method:'DELETE' }));
}

// ---------- firmware ----------
const root = () => apiBase() + '/api/firmware';

export async function listImages(){
  const res = await authFetch(root());
  if(!res.ok) throw new Error('HTTP '+res.status);
  const data = await res.json();
  let arr = Array.isArray(data) ? data : (data.files || data.list || data.firmware || []);
  return arr.map(it => typeof it === 'string' ? { name:it } : it).filter(x => x && x.name);
}
export async function getImage(name){
  const res = await authFetch(root() + '/' + encodeURIComponent(name));
  if(!res.ok) throw new Error('HTTP '+res.status);
  const data = await res.arrayBuffer();
  return { name, data };
}
export async function putImage({ name, type, data }){
  const blob = data instanceof Blob ? data : new Blob([data], { type:'application/octet-stream' });
  const fd = new FormData();
  fd.append('file', blob, name);
  fd.append('name', name);
  fd.append('type', type || 'app');
  const res = await authFetch(root(), { method:'POST', body:fd });   // no Content-Type: browser sets multipart boundary
  if(!res.ok) throw new Error('HTTP '+res.status);
  return res.json().catch(() => ({}));
}
export async function deleteImage(name){
  const res = await authFetch(root() + '/' + encodeURIComponent(name), { method:'DELETE' });
  if(!res.ok) throw new Error('HTTP '+res.status);
}
