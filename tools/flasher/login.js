import { login, me } from './api.js';

const $ = s => document.querySelector(s);

// already logged in? skip straight to the flasher
(async () => { if(await me()) location.href = 'index.html'; })();

$('#form').addEventListener('submit', async (e) => {
  e.preventDefault();
  const btn = $('#btn'), err = $('#err');
  err.classList.remove('show');
  btn.disabled = true; btn.textContent = '登录中…';
  try{
    await login($('#u').value.trim(), $('#p').value);
    location.href = 'index.html';
  }catch(ex){
    err.textContent = '登录失败：' + (ex.message === 'invalid credentials' ? '用户名或密码错误' : ex.message);
    err.classList.add('show');
    btn.disabled = false; btn.textContent = '登录';
  }
});
