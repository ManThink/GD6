// 固件管理后台 — upload / download / delete images in the shared IndexedDB store.
import { listImages, getImage, putImage, deleteImage, apiBase, setApiBase,
         me, logout, listUsers, createUser, updateUser, deleteUser } from './api.js';
import { IMAGE_TYPES, TYPE_ABBR, TYPE_SYM, guessImageType } from './image-types.mjs';

// ---------- i18n ----------
const I18N = {
  zh: {
    app_name:'固件管理后台', nav_flash:'烧录工具', c_upload:'上传镜像', u_sub:'固件 / 文件系统 · .bin',
    dz_t:'拖拽 .bin 文件到此处,或 <b>点击选择</b>', dz_browse:'点击选择',
    dz_h:'支持固件镜像与文件系统镜像 (SPIFFS / LittleFS / FatFS)',
    b_clear:'清空', b_upload:'保存到库', c_lib:'镜像库', search_ph:'搜索文件名…',
    th_name:'文件名', th_type:'类型', th_size:'大小', th_date:'修改时间', th_act:'操作',
    empty:'镜像库为空 — 拖拽 .bin 文件到上方开始', foot_store:'后端服务器存储 · 与烧录工具共享',
    foot:'镜像上传到后端服务器,烧录工具从同一服务器拉取并烧录',
    type_full:'完整镜像', type_app:'固件', type_fs:'文件系统', type_bootloader:'引导加载器', type_partition:'分区表', type_otadata:'OTA 数据',
    t_saved:'已上传 {n} 个镜像', t_deleted:'已删除', t_upfail:'上传失败', t_downloaded:'已下载', uploading:'上传中…',
    api_ph:'后端地址,如 http://192.168.1.10 (留空 = 与本页同源)', api_ok:'已连接', api_off:'无法连接', api_checking:'检测中…',
    confirm_del:'确定删除「{name}」?', staged_one:'1 个文件待上传', staged_n:'{n} 个文件待上传 · 共 {size}',
  },
  en: {
    app_name:'Firmware Console', nav_flash:'Flasher', c_upload:'Upload images', u_sub:'firmware / filesystem · .bin',
    dz_t:'Drop .bin files here, or <b>browse</b>', dz_browse:'browse',
    dz_h:'Firmware images and filesystem images (SPIFFS / LittleFS / FatFS)',
    b_clear:'Clear', b_upload:'Save to library', c_lib:'Image library', search_ph:'Search file name…',
    th_name:'File name', th_type:'Type', th_size:'Size', th_date:'Modified', th_act:'Actions',
    empty:'Library is empty — drop .bin files above to start', foot_store:'Backend server storage · shared with the flasher',
    foot:'Images are uploaded to the backend server; the flasher pulls them from the same server',
    type_full:'Full image', type_app:'Firmware', type_fs:'Filesystem', type_bootloader:'Bootloader', type_partition:'Partition', type_otadata:'OTA data',
    t_saved:'Uploaded {n} image(s)', t_deleted:'Deleted', t_upfail:'Upload failed', t_downloaded:'Downloaded', uploading:'Uploading…',
    api_ph:'Backend URL, e.g. http://192.168.1.10 (blank = same origin)', api_ok:'Online', api_off:'Offline', api_checking:'Checking…',
    confirm_del:'Delete “{name}”?', staged_one:'1 file ready', staged_n:'{n} files ready · {size} total',
  }
};
let lang = localStorage.getItem('esp_lang') || 'zh';
const t = (k,vars) => { let s = I18N[lang][k] ?? I18N.zh[k] ?? k; if(vars) for(const v in vars) s=s.replace('{'+v+'}', vars[v]); return s; };

// ---------- helpers ----------
const $ = s => document.querySelector(s);
function el(tag, cls, html){ const e=document.createElement(tag); if(cls)e.className=cls; if(html!=null)e.innerHTML=html; return e; }
function fmtBytes(n){ if(n==null)return '—'; if(n<1024)return n+' B'; if(n<1048576)return (n/1024).toFixed(1)+' KB'; return (n/1048576).toFixed(2)+' MB'; }
function fmtDate(ms){ if(!ms)return '—'; const d=new Date(ms); const p=n=>String(n).padStart(2,'0'); return `${d.getFullYear()}-${p(d.getMonth()+1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`; }
// ---------- toast ----------
let toastT;
function toast(msg, kind){
  const el=$('#toast'); $('#toast-txt').textContent=msg;
  el.classList.toggle('err', kind==='err'); el.classList.add('show');
  clearTimeout(toastT); toastT=setTimeout(()=>el.classList.remove('show'), 2200);
}

// ---------- staging ----------
let staged = []; // {name, type, size, data:ArrayBuffer, id}
let sid = 0;
async function addFiles(fileList){
  for(const f of fileList){
    const data = await f.arrayBuffer();
    staged.push({ id:++sid, name:f.name, type:guessImageType(f.name), size:data.byteLength, data });
  }
  renderStage();
}
function renderStage(){
  const wrap=$('#stage'); wrap.innerHTML='';
  staged.forEach(s=>{
    const row=el('div','stage-row');
    // name
    const nmwrap=el('div','nmwrap');
    const nm=el('input','nm'); nm.value=s.name; nm.spellcheck=false;
    nm.addEventListener('input',()=>{ s.name=nm.value.trim(); updateStageInfo(); });
    const meta=el('div','meta'); meta.textContent=fmtBytes(s.size);
    nmwrap.appendChild(nm); nmwrap.appendChild(meta);
    // type select（6 类，分段按钮放不下中文标签）
    const seg=el('div','tysel-wrap');
    const tysel=el('select','tysel');
    IMAGE_TYPES.forEach(ty=>{
      const o=el('option'); o.value=ty; o.textContent=t('type_'+ty); if(ty===s.type) o.selected=true;
      tysel.appendChild(o);
    });
    tysel.addEventListener('change',()=>{ s.type=tysel.value; });
    seg.appendChild(tysel);
    // size
    const sz=el('div','sz'); sz.textContent=fmtBytes(s.size);
    // remove
    const rm=el('button','icon-btn');
    rm.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M18 6 6 18M6 6l12 12"/></svg>';
    rm.addEventListener('click',()=>{ staged=staged.filter(x=>x.id!==s.id); renderStage(); });

    row.appendChild(nmwrap); row.appendChild(seg); row.appendChild(sz); row.appendChild(rm);
    wrap.appendChild(row);
  });
  $('#stage-foot').classList.toggle('hidden', staged.length===0);
  updateStageInfo();
}
function updateStageInfo(){
  if(!staged.length) return;
  const total=staged.reduce((a,b)=>a+b.size,0);
  $('#stage-info').textContent = staged.length===1 ? t('staged_one') : t('staged_n',{n:staged.length,size:fmtBytes(total)});
}
async function commitStage(){
  const btn=$('#btn-upload'); const label=btn.querySelector('span'); const old=label.textContent;
  btn.disabled=true; label.textContent=t('uploading');
  const done=[]; let err=null;
  for(const s of staged){
    if(!s.name) continue;
    try{ await putImage({ name:s.name, type:s.type, data:s.data }); done.push(s.id); }
    catch(e){ err=e; }
  }
  staged = staged.filter(s=>!done.includes(s.id));
  renderStage(); await renderLibrary();
  btn.disabled=false; label.textContent=old;
  if(err && !done.length) toast(t('t_upfail')+' · '+(err.message||err),'err');
  else if(err) toast(t('t_saved',{n:done.length})+' · '+t('t_upfail'),'err');
  else if(done.length) toast(t('t_saved',{n:done.length}));
}

// ---------- library ----------
let libCache=[];
function setApiState(state, msg){
  const e=$('#api-state'); if(!e) return;
  e.dataset.state=state;
  e.textContent = state==='ok' ? t('api_ok') : state==='off' ? t('api_off') : t('api_checking');
  if(msg) e.title=msg; else e.removeAttribute('title');
}
async function renderLibrary(){
  setApiState('checking');
  try{ libCache = await listImages(); setApiState('ok'); }
  catch(e){ libCache = []; setApiState('off', e.message||String(e)); }
  applyFilter();
}
function applyFilter(){
  const q=$('#search').value.trim().toLowerCase();
  const rows = libCache.filter(r=>!q || r.name.toLowerCase().includes(q));
  const tbody=$('#lib-rows'); tbody.innerHTML='';
  $('#empty-lib').classList.toggle('hidden', libCache.length>0);
  $('#ltable').classList.toggle('hidden', libCache.length===0);

  rows.forEach(r=>{
    const tr=el('tr');
    // name
    const tdName=el('td');
    const fn=el('div','fname');
    const ic=el('div','fic '+r.type, TYPE_ABBR[r.type] || 'APP');
    const nm=el('div','fn'); nm.textContent=r.name; nm.title=r.name;
    fn.appendChild(ic); fn.appendChild(nm); tdName.appendChild(fn);
    // type
    const tdType=el('td');
    const badge=el('span','typebadge '+r.type, (TYPE_SYM[r.type] || '● ')+t('type_'+r.type));
    tdType.appendChild(badge);
    // size
    const tdSize=el('td','r cell-mono'); tdSize.textContent=fmtBytes(r.size);
    // date
    const tdDate=el('td','cell-date'); tdDate.textContent=fmtDate(r.mtime);
    // actions
    const tdAct=el('td','r');
    const acts=el('div','row-actions');
    const dl=el('button','act'); dl.title='Download';
    dl.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 3v12m0 0 4-4m-4 4-4-4M5 21h14"/></svg>';
    dl.addEventListener('click',()=>downloadImage(r.name));
    const del=el('button','act del'); del.title='Delete';
    del.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M3 6h18M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2m2 0v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6"/></svg>';
    del.addEventListener('click',()=>removeImage(r.name));
    acts.appendChild(dl); acts.appendChild(del); tdAct.appendChild(acts);

    tr.appendChild(tdName); tr.appendChild(tdType); tr.appendChild(tdSize); tr.appendChild(tdDate); tr.appendChild(tdAct);
    tbody.appendChild(tr);
  });

  const total=libCache.reduce((a,b)=>a+b.size,0);
  $('#lib-count').textContent = libCache.length + (lang==='zh'?' 个镜像':' image'+(libCache.length===1?'':'s'));
  $('#lib-total').textContent = fmtBytes(total);
}
async function downloadImage(name){
  const rec=await getImage(name); if(!rec) return;
  const blob=new Blob([rec.data],{type:'application/octet-stream'});
  const url=URL.createObjectURL(blob);
  const a=el('a'); a.href=url; a.download=name; document.body.appendChild(a); a.click(); a.remove();
  setTimeout(()=>URL.revokeObjectURL(url), 1000);
  toast(t('t_downloaded')+' · '+name);
}
async function removeImage(name){
  if(!confirm(t('confirm_del',{name}))) return;
  await deleteImage(name);
  await renderLibrary();
  toast(t('t_deleted')+' · '+name);
}

// ---------- language ----------
function applyLang(){
  document.documentElement.lang = lang==='zh'?'zh':'en';
  document.querySelectorAll('[data-i18n]').forEach(e=>{ const k=e.getAttribute('data-i18n'); if(I18N[lang][k]!=null) e.innerHTML=I18N[lang][k]; });
  document.querySelectorAll('[data-i18n-ph]').forEach(e=>{ const k=e.getAttribute('data-i18n-ph'); if(I18N[lang][k]!=null) e.placeholder=I18N[lang][k]; });
  $('#lang').querySelectorAll('button').forEach(b=>b.classList.toggle('on', b.dataset.lang===lang));
  renderStage();
  renderLibrary();
}

// ---------- admin guard ----------
let currentUser = null;
async function guardAdmin(){
  const info = await me();
  if(!info){ location.href = 'login.html'; return null; }
  if(info.role !== 'admin'){ location.href = 'index.html'; return null; }  // operators have no console
  currentUser = info.user;
  $('#uchip').textContent = '';
  $('#uchip').append(info.user, ' · ');
  const roleSpan = document.createElement('span');
  roleSpan.className = 'role';
  roleSpan.textContent = info.role;
  $('#uchip').append(roleSpan);
  $('#userbox').style.display = 'flex';
  const uc = $('#users-card'); if(uc) uc.style.display = '';
  $('#btn-logout').addEventListener('click', async ()=>{ await logout(); location.href = 'login.html'; }, { once:true });
  return info;
}

// ---------- user management ----------
async function renderUsers(){
  let rows;
  try{ rows = await listUsers(); }catch(e){ toast('加载用户失败：'+(e.message||e),'err'); return; }
  const tb = $('#user-rows'); tb.innerHTML='';
  const adminCount = rows.filter(r=>r.role==='admin').length;
  rows.forEach(r=>{
    const tr=el('tr');
    const c1=el('td'); c1.textContent=r.username;
    const c2=el('td'); const safeRole=(r.role==='admin'||r.role==='operator')?r.role:'operator';
    const b=el('span','urole '+safeRole); b.textContent=r.role; c2.appendChild(b);
    const c3=el('td'); c3.textContent=fmtDate(r.created);
    const c4=el('td');
    const roleBtn=el('button','uact'); roleBtn.style.color='var(--ink-2)';
    roleBtn.textContent = r.role==='admin' ? '设为 operator' : '设为 admin';
    roleBtn.addEventListener('click', async ()=>{
      try{ await updateUser(r.username, { role: r.role==='admin'?'operator':'admin' }); await renderUsers(); }
      catch(e){ toast(e.message||String(e),'err'); }
    });
    const pwBtn=el('button','uact'); pwBtn.style.color='var(--ink-2)'; pwBtn.style.marginLeft='10px'; pwBtn.textContent='改密';
    pwBtn.addEventListener('click', async ()=>{
      const np=prompt('为 '+r.username+' 设置新密码：'); if(!np) return;
      try{ await updateUser(r.username, { password: np }); toast('已修改密码'); }
      catch(e){ toast(e.message||String(e),'err'); }
    });
    const delBtn=el('button','uact'); delBtn.style.marginLeft='10px'; delBtn.textContent='删除';
    const lastAdmin = r.role==='admin' && adminCount<=1;
    if(lastAdmin || r.username===currentUser){ delBtn.disabled=true; delBtn.style.opacity=.4; }
    delBtn.addEventListener('click', async ()=>{
      if(!confirm('删除用户「'+r.username+'」？')) return;
      try{ await deleteUser(r.username); await renderUsers(); toast('已删除'); }
      catch(e){ toast(e.message||String(e),'err'); }
    });
    c4.appendChild(roleBtn); c4.appendChild(pwBtn); c4.appendChild(delBtn);
    tr.appendChild(c1); tr.appendChild(c2); tr.appendChild(c3); tr.appendChild(c4);
    tb.appendChild(tr);
  });
}
async function addUserFromForm(){
  const name=$('#nu-name').value.trim(), pass=$('#nu-pass').value, role=$('#nu-role').value;
  if(!name || !pass){ toast('请填用户名和密码','err'); return; }
  try{
    await createUser(name, pass, role);
    $('#nu-name').value=''; $('#nu-pass').value='';
    await renderUsers(); toast('已创建用户 '+name);
  }catch(e){ toast(e.message==='user exists'?'用户名已存在':(e.message||String(e)),'err'); }
}

// ---------- init ----------
async function init(){
  if(!(await guardAdmin())) return;
  applyLang();
  const dz=$('#dz'), fi=$('#file-input');
  dz.addEventListener('click',(e)=>{ if(e.target.tagName!=='INPUT') fi.click(); });
  fi.addEventListener('change',async()=>{ if(fi.files.length){ await addFiles(fi.files); fi.value=''; } });
  ['dragenter','dragover'].forEach(ev=>dz.addEventListener(ev,e=>{e.preventDefault();dz.classList.add('drag');}));
  ['dragleave','dragend','drop'].forEach(ev=>dz.addEventListener(ev,e=>{e.preventDefault();dz.classList.remove('drag');}));
  dz.addEventListener('drop',async e=>{ if(e.dataTransfer.files.length){ await addFiles(e.dataTransfer.files); } });

  $('#btn-upload').addEventListener('click',commitStage);
  $('#btn-clear-stage').addEventListener('click',()=>{ staged=[]; renderStage(); });
  $('#search').addEventListener('input',applyFilter);
  $('#lang').addEventListener('click',e=>{ const b=e.target.closest('button'); if(!b)return; lang=b.dataset.lang; localStorage.setItem('esp_lang',lang); applyLang(); });

  // backend address
  const api=$('#api-base');
  api.value=apiBase();
  let apiT;
  api.addEventListener('input',()=>{ setApiBase(api.value); clearTimeout(apiT); apiT=setTimeout(renderLibrary, 500); });

  renderLibrary();
  $('#nu-add').addEventListener('click', addUserFromForm);
  renderUsers();
}
init();
