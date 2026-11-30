// ESP32 串口烧录工具 — WebSerial flasher built on esptool-js
// ---------------------------------------------------------------
import { listImages, getImage, apiBase, me, logout } from './api.js';
import { createHardReset, createLoaderOptions } from './reset.mjs';
import { createTpl5010Loader } from './tpl5010-feed.mjs';
import { FLASH_MODES, FULL_IMAGE_SIZE, createFlashPlan } from './flash-plan.mjs';
import {
  beginFullImageSelection,
  commitFullImageSelection,
  createFullImageSelectionState,
  isCurrentFullImageSelection,
  reconcileFullImageSelection,
} from './full-image-selection.mjs';

const desktop = typeof window !== 'undefined' && window.flasherDesktop?.isDesktop
  ? window.flasherDesktop
  : null;
const isDesktop = !!desktop;

// ---------- i18n ----------
const I18N = {
  zh: {
    app_name:'ESP 串口烧录工具', nav_admin:'管理后台', st_idle:'未连接', st_conn:'已连接', st_busy:'操作中…', st_err:'错误',
    ban_title:'浏览器不支持 WebSerial',
    ban_body:'本工具需要在桌面版 Chrome / Edge / Opera 中打开（非隐私窗口、非内嵌预览）。如果你正在预览面板中查看，请在新标签页中打开本页面。',
    c_conn:'连接设备', f_baud:'连接波特率', b_connect:'选择串口并连接', b_disconnect:'断开连接',
    p_none:'尚未选择串口', c_chip:'芯片信息', k_chip:'芯片型号', k_mac:'MAC 地址', k_flash:'Flash 容量',
    k_crystal:'晶振', k_feat:'特性', dash_connect:'连接后读取',
    c_flash:'镜像烧录', mode_full:'完全烧录', mode_partition:'分区烧录', full_image:'Region 完整镜像', full_select:'选择完整镜像…', full_none:'无可用完整镜像', full_warning:'将擦除整片 8MB Flash，包括 NVS 和旧配置。', full_exact:'完整镜像必须恰好为 8MiB。', b_preset:'默认偏移', th_part:'分区', th_addr:'偏移地址', th_file:'镜像文件', th_size:'大小',
    choose:'从后端选择镜像…', b_refresh:'刷新列表', sel_ph:'选择镜像…', sel_loading:'加载中…', sel_err:'无可用文件', o_size:'Flash 大小', keep:'保持', o_compress:'压缩传输', o_watchdog_feed:'GD6 外部看门狗喂狗', o_erase:'烧录前整片擦除',
    b_flash:'开始烧录', b_stop:'中止', tab_log:'日志', tab_mon:'串口监视器',
    b_mon_start:'连接', b_mon_stop:'断开', log_empty:'操作日志将显示在这里',
    mon_empty:'点击「连接」开始查看设备串口输出', pg_label:'进度',
    foot:'基于 Espressif esptool-js · 固件不会上传到任何服务器，全部在你的浏览器本地完成',
    mon_send_ph:'发送到设备… (回车)',
    o_write_gw:'烧录后写入 GatewayID', gw_hint:'经 debug 串口发送 auth / set gw（115200）。需设备固件已支持 CLI；建议同时烧录含 global_conf 的文件系统。',
    f_gw_id:'GatewayID（16 位 hex）', f_gw_pass:'设备登录密码',
    // dynamic
    msg_need_chip:'请先连接设备', msg_no_files:'请至少为一个分区选择镜像文件', msg_connected:'已连接，开始读取芯片信息…',
    msg_flash_start:'开始烧录，请勿断开设备…', msg_flash_done:'✓ 烧录完成，设备已复位重启',
    msg_aborting:'正在中止…', msg_aborted:'操作已中止', msg_disconnected:'已断开串口连接',
    msg_select_first:'已选择串口', msg_erasing:'正在擦除整片 Flash…',
    msg_mon_on:'串口监视器已连接', msg_mon_off:'串口监视器已断开',
    msg_gw_bad_id:'GatewayID 须为恰好 16 位十六进制字符', msg_gw_need_pass:'请填写设备登录密码',
    msg_gw_start:'烧录完成，开始通过串口写入 GatewayID…', msg_gw_wait_cli:'等待设备 debug CLI 就绪…',
    msg_gw_auth:'发送 auth…', msg_gw_set:'发送 set gw…', msg_gw_ok:'✓ GatewayID 已写入，设备将自动重启',
    msg_gw_fail:'写入 GatewayID 失败', msg_gw_timeout:'等待设备响应超时',
    msg_watchdog_unsupported:'GD6 外部看门狗喂狗不支持当前芯片，已跳过', msg_watchdog_init_fail:'GD6 外部看门狗初始化失败', msg_power_cycle_required:'请断电重启设备后再试',
    // desktop
    f_port:'串口设备', b_connect_desktop:'连接设备', b_rescan:'重新扫描', b_pick_dir:'选择固件目录…', b_browse_bin:'浏览 .bin…',
    p_scanning:'正在扫描串口…', p_empty:'未检测到可用串口', p_none_desktop:'尚未连接设备',
    dir_none:'尚未选择固件目录（可直接浏览或拖拽 .bin 文件）', dir_scanning:'正在扫描本地固件目录…',
    full_drop_hint:'支持直接选择本地 8MiB .bin 或拖拽到此处',
    foot_desktop:'基于 Espressif esptool-js · 纯本地离线桌面端，直接读写本机固件与串口',
    msg_no_port:'请先在下拉列表中选择一个可用串口', msg_port_missing:'所选串口已不存在或被占用，请刷新串口列表后重试',
    msg_port_unplugged:'当前已连接的串口设备已拔出', msg_drop_unsupported:'不支持该文件类型，请选择 .bin / .img / .app 镜像',
  },
  en: {
    app_name:'ESP Serial Flasher', nav_admin:'Console', st_idle:'Disconnected', st_conn:'Connected', st_busy:'Working…', st_err:'Error',
    ban_title:'WebSerial not available',
    ban_body:'Open this tool in desktop Chrome / Edge / Opera (not a private window or embedded preview). If you are viewing it inside a preview pane, open the page in a new browser tab.',
    c_conn:'Connect device', f_baud:'Connect baud', b_connect:'Select port & connect', b_disconnect:'Disconnect',
    p_none:'No port selected', c_chip:'Chip info', k_chip:'Chip', k_mac:'MAC address', k_flash:'Flash size',
    k_crystal:'Crystal', k_feat:'Features', dash_connect:'Read after connect',
    c_flash:'Flash images', mode_full:'Full image', mode_partition:'Partitions', full_image:'Region full image', full_select:'Select a full image…', full_none:'No full images available', full_warning:'Erases the entire 8MB flash, including NVS and previous configuration.', full_exact:'The full image must be exactly 8MiB.', b_preset:'Default offsets', th_part:'Partition', th_addr:'Offset', th_file:'Image file', th_size:'Size',
    choose:'Choose from backend…', b_refresh:'Refresh list', sel_ph:'Select image…', sel_loading:'Loading…', sel_err:'No files', o_size:'Flash size', keep:'keep', o_compress:'Compress', o_watchdog_feed:'Feed GD6 external watchdog', o_erase:'Erase all before flash',
    b_flash:'Flash', b_stop:'Abort', tab_log:'Log', tab_mon:'Serial monitor',
    b_mon_start:'Connect', b_mon_stop:'Disconnect', log_empty:'Operation log appears here',
    mon_empty:'Click “Connect” to view device serial output', pg_label:'Progress',
    foot:'Powered by Espressif esptool-js · firmware never leaves your browser',
    mon_send_ph:'Send to device… (enter)',
    o_write_gw:'Write GatewayID after flash', gw_hint:'Sends auth / set gw over debug serial at 115200. Requires firmware with debug CLI; flash SPIFFS (global_conf) as well when possible.',
    f_gw_id:'GatewayID (16 hex)', f_gw_pass:'Device login password',
    msg_need_chip:'Connect a device first', msg_no_files:'Select an image for at least one partition',
    msg_connected:'Connected — reading chip info…', msg_flash_start:'Flashing — do not disconnect the device…',
    msg_flash_done:'✓ Flash complete, device has been reset', msg_aborting:'Aborting…', msg_aborted:'Operation aborted',
    msg_disconnected:'Serial port disconnected', msg_select_first:'Port selected',
    msg_erasing:'Erasing entire flash…', msg_mon_on:'Serial monitor connected', msg_mon_off:'Serial monitor disconnected',
    msg_gw_bad_id:'GatewayID must be exactly 16 hex characters', msg_gw_need_pass:'Enter the device login password',
    msg_gw_start:'Flash done — writing GatewayID over serial…', msg_gw_wait_cli:'Waiting for debug CLI…',
    msg_gw_auth:'Sending auth…', msg_gw_set:'Sending set gw…', msg_gw_ok:'✓ GatewayID written; device will reboot',
    msg_gw_fail:'Failed to write GatewayID', msg_gw_timeout:'Timed out waiting for device response',
    msg_watchdog_unsupported:'GD6 external watchdog feed is unsupported on this chip; skipped', msg_watchdog_init_fail:'Failed to initialize GD6 external watchdog feed', msg_power_cycle_required:'Power-cycle the device before trying again',
    // desktop
    f_port:'Serial port', b_connect_desktop:'Connect', b_rescan:'Rescan', b_pick_dir:'Choose folder…', b_browse_bin:'Browse .bin…',
    p_scanning:'Scanning COM ports…', p_empty:'No serial ports detected', p_none_desktop:'Not connected',
    dir_none:'No firmware folder selected (browse or drag .bin files directly)', dir_scanning:'Scanning local firmware folder…',
    full_drop_hint:'Select a local 8MiB .bin file or drag and drop it here',
    foot_desktop:'Powered by Espressif esptool-js · Offline desktop flasher using local files & COM ports',
    msg_no_port:'Select an available COM port first', msg_port_missing:'Selected COM port is no longer available; refresh ports and retry',
    msg_port_unplugged:'Connected serial device was unplugged', msg_drop_unsupported:'Unsupported file type; choose a .bin / .img / .app image',
  }
};
let lang = localStorage.getItem('esp_lang') || 'zh';
const t = k => (I18N[lang][k] ?? I18N.zh[k] ?? k);

// ---------- partition rows ----------
// 默认偏移取自本项目 partitions.csv（8 MB 双 OTA 布局）：
//   bootloader @ 0x0（ESP32-S3；ESP32/S2 为 0x1000，连接后由 adjustBootloaderOffset 按芯片自动校正）、
//   partition-table @ 0x8000、otadata @ 0xf000、app→ota_0 @ 0x20000、fs→storage(spiffs) @ 0x5A0000。
// 改 partitions.csv / bootloader 布局后需同步这里。
// bootloader / partition-table / otadata 默认关闭：日常只更新 app 时无需重烧；给空白芯片整片初烧
// 时勾选即可（选中镜像会经 onSelectFile 自动启用该行）。
// type：该行只列出后端标注为同类型的镜像，互不串选（如 bootloader 行不会列出 firmware.bin）。
const ROWS = [
  { id:'bootloader',      type:'bootloader', zh:'引导加载器',   en:'Bootloader',       hint:'bootloader.bin',        addr:'0x0',      on:false },
  { id:'partition-table', type:'partition',  zh:'分区表',       en:'Partition table',  hint:'partition-table.bin',   addr:'0x8000',   on:false },
  { id:'otadata',         type:'otadata',    zh:'OTA 数据',     en:'OTA data',         hint:'ota_data_initial.bin',  addr:'0xf000',   on:false },
  { id:'app',             type:'app',        zh:'固件 / App',   en:'Firmware / App',   hint:'firmware.bin',          addr:'0x20000',  on:true  },
  { id:'fs',              type:'fs',         zh:'文件系统镜像', en:'Filesystem image', hint:'spiffs / littlefs.bin', addr:'0x5A0000', on:true  },
];
const rowState = new Map(); // id -> {addr, on, file:{name,size,data}}
ROWS.forEach(r => rowState.set(r.id, { addr:r.addr, on:r.on, file:null, edited:false, selected:'' }));
let flashMode = FLASH_MODES.FULL;
const fullState = createFullImageSelectionState();

// ---------- element refs ----------
const $ = s => document.querySelector(s);
const logEl = $('#log'), monEl = $('#monitor');
const statusEl = $('#status');
const ftable = $('#ftable');

// ---------- state ----------
let ESPLoader=null, Transport=null, libReady=false;
let portRef=null;        // SerialPort
let chipReady=false;     // identified
let busy=false;
let abortFlag=false;
let activeOperation=null;
let activeTransport=null;
let activeFlashLoader=null;
let monitoring=false, monReader=null, monWriter=null, monClosing=false;
let desktopPorts=[];
let selectedDesktopPort=null;
let desktopFirmwareDir='';
let desktopDirCounts={};
let scannedFiles=[];
const directFiles=new Map(); // name -> { name, size, type, filePath, direct:true }

// ---------- operation coordination ----------
function createOperationContext(){
  return {
    aborted:false,
    abortResetAttempted:false,
    abortResetSucceeded:false,
    abortResetError:null,
    abortResetPromise:null,
  };
}
function startAbortReset(operation, transport, resetTransport){
  if(!operation || !transport || operation.abortResetPromise) return operation?.abortResetPromise||null;
  operation.abortResetAttempted=true;
  let settleReset;
  operation.abortResetPromise=new Promise(resolve=>{ settleReset=resolve; });
  (async()=>{
    try{
      await resetTransport(transport);
      operation.abortResetSucceeded=true;
    }catch(error){
      operation.abortResetError=error;
    }finally{
      try{ await transport.disconnect(); }catch(error){}
      settleReset();
    }
  })();
  return operation.abortResetPromise;
}
async function waitForAbortReset(operation){
  if(operation?.abortResetPromise) await operation.abortResetPromise;
  return {
    attempted:operation?.abortResetAttempted===true,
    succeeded:operation?.abortResetSucceeded===true,
    error:operation?.abortResetError||null,
  };
}

// ---------- helpers ----------
function el(tag, cls, html){ const e=document.createElement(tag); if(cls)e.className=cls; if(html!=null)e.innerHTML=html; return e; }
function ts(){ const d=new Date(); const p=n=>String(n).padStart(2,'0'); return `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`; }
function fmtBytes(n){ if(n==null)return '—'; if(n<1024)return n+' B'; if(n<1048576)return (n/1024).toFixed(1)+' KB'; return (n/1048576).toFixed(2)+' MB'; }
function stripAnsi(s){ return s.replace(/\x1b\[[0-9;]*m/g,''); }
function u8bin(u8){ let s=''; const C=0x8000; for(let i=0;i<u8.length;i+=C) s+=String.fromCharCode.apply(null,u8.subarray(i,i+C)); return s; }
function parseAddr(a){ return parseInt(String(a).replace(/^0x/i,''),16); }

// ---------- logging ----------
function clearEmpty(term){ const es=term.querySelector('.empty-state'); if(es) es.remove(); }
function logLine(text, cls='info', term=logEl){
  clearEmpty(term);
  const ln=el('div','ln '+cls);
  const tsp=el('span','ts',ts()); const txp=el('span','tx'); txp.textContent=text;
  ln.appendChild(tsp); ln.appendChild(txp);
  const atBottom = term.scrollHeight - term.scrollTop - term.clientHeight < 40;
  term.appendChild(ln);
  if(atBottom) term.scrollTop=term.scrollHeight;
}
function classify(line){
  const l=line.toLowerCase();
  if(/error|fail|invalid|timed out|timeout|exception|no serial data/.test(l)) return 'err';
  if(/warn/.test(l)) return 'warn';
  if(/verified|success|completed|hash of data|leaving|hard resetting|wrote |compressed/.test(l)) return 'ok';
  if(/^chip is|^mac:|^features|^crystal|detecting|connecting|uploading stub|stub running|configuring|changing baud/.test(l)) return 'dim';
  return 'info';
}

// terminal adapter for esptool-js (buffers partial writes)
let termBuf='';
function termEmit(line){
  line=stripAnsi(line).replace(/\r/g,'');
  if(line.trim()==='') return;
  logLine(line, classify(line));
  captureInfo(line);
}
const espTerminal = {
  clean(){ /* keep history */ },
  writeLine(d){ termBuf+=d+'\n'; flushTerm(); },
  write(d){ termBuf+=d; flushTerm(); },
};
function flushTerm(){ let i; while((i=termBuf.indexOf('\n'))>=0){ const line=termBuf.slice(0,i); termBuf=termBuf.slice(i+1); termEmit(line); } }

// ---------- chip info capture ----------
const chip = { name:'', desc:'', mac:'', crystal:'', feat:'', flash:'' };
function captureInfo(line){
  let m;
  if((m=line.match(/^Chip is (.+)/i)))      { chip.desc=m[1].trim(); setChipCell('i-chip', chip.desc, true); }
  if((m=line.match(/^MAC:\s*(.+)/i)))        { chip.mac=m[1].trim(); setChipCell('i-mac', chip.mac); }
  if((m=line.match(/^Crystal is\s*(.+)/i)))  { chip.crystal=m[1].trim(); setChipCell('i-crystal', chip.crystal); }
  if((m=line.match(/^Features?:\s*(.+)/i)))  { chip.feat=m[1].trim(); setChipCell('i-feat', chip.feat); }
  if((m=line.match(/flash size:?\s*([0-9]+\s?[MK]B)/i))) { chip.flash=m[1].replace(/\s/,''); setChipCell('i-flash', chip.flash); }
}
function setChipCell(id, val, badge){
  const e=$('#'+id); if(!e) return;
  e.classList.remove('empty');
  if(badge){ e.innerHTML=''; const b=el('span','chip-badge'); b.textContent=val; e.appendChild(b); }
  else e.textContent=val;
}
function resetChipCells(){
  Object.keys(chip).forEach(k=>chip[k]='');
  setChipCell('i-chip', t('dash_connect')); $('#i-chip').classList.add('empty');
  ['i-mac','i-flash'].forEach(id=>{ const e=$('#'+id); e.textContent='—'; e.classList.add('empty'); });
  $('#chip-sub').textContent='—';
}
function chipSupportsWatchdogFeed() {
  return /ESP32-S3/i.test(chip.name || chip.desc || '');
}
function syncWatchdogFeedUi() {
  const option = $('#opt-watchdog-feed');
  if (!option) return;
  option.disabled = busy || (chipReady && !chipSupportsWatchdogFeed());
}

// ---------- status ----------
function setStatus(state){
  statusEl.dataset.state=state;
  const map={idle:'st_idle',connected:'st_conn',busy:'st_busy',error:'st_err'};
  statusEl.querySelector('.stxt').textContent=t(map[state]||'st_idle');
}

// ---------- render flash table ----------
function renderRows(){
  [...ftable.querySelectorAll('.frow')].forEach(n=>n.remove());
  ROWS.forEach(r=>{
    const st=rowState.get(r.id);
    const row=el('div','frow'+(st.on?'':' off'));
    row.dataset.row=r.id;

    const chk=el('label','chk');
    const cb=el('input'); cb.type='checkbox'; cb.checked=st.on;
    cb.addEventListener('change',()=>{ st.on=cb.checked; row.classList.toggle('off',!cb.checked); updateFlashBtn(); });
    chk.appendChild(cb);

    const label=el('div','frow-label');
    const nm=el('span','nm'); nm.textContent=lang==='zh'?r.zh:r.en;
    const hint=el('span','hint'); hint.textContent=r.hint;
    label.appendChild(nm); label.appendChild(hint);

    const addr=el('input','addr'); addr.value=st.addr; addr.spellcheck=false;
    addr.addEventListener('input',()=>{ st.addr=addr.value.trim(); st.edited=true; });

    const filecell=el('div','filecell');
    const sw=el('div','select-wrap');
    const sel=el('select'); sel.dataset.fileSelect=r.id;
    sel.addEventListener('change',()=>onSelectFile(r.id, sel.value, row));
    sw.appendChild(sel);
    if(isDesktop){
      const wrap=el('div','filecell-desktop');
      const browse=el('button','btn row-browse');
      browse.type='button';
      browse.title=t('b_browse_bin');
      browse.disabled=busy;
      browse.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M3 7v10a2 2 0 0 0 2 2h14a2 2 0 0 0 2-2V9a2 2 0 0 0-2-2h-7L9.6 4.6A2 2 0 0 0 8.2 4H5a2 2 0 0 0-2 2Z"/></svg>';
      browse.addEventListener('click',()=>pickDesktopRowFile(r.id, row));
      wrap.appendChild(sw); wrap.appendChild(browse);
      filecell.appendChild(wrap);
      bindDesktopDropZone(row, file=>dropDesktopRowFile(r.id, row, file));
    }else{
      filecell.appendChild(sw);
    }

    const size=el('div','fsize empty'); size.textContent='—';
    const bar=el('div','rowbar','<i></i>');

    row.appendChild(chk); row.appendChild(label); row.appendChild(addr); row.appendChild(filecell); row.appendChild(size); row.appendChild(bar);
    ftable.appendChild(row);
    setRowSize(row,st);
  });
  populateSelects();
  updateFlashBtn();
}
function populateSelects(){
  ROWS.forEach(r=>{
    const st=rowState.get(r.id);
    const sel=ftable.querySelector('select[data-file-select="'+r.id+'"]');
    if(!sel) return;
    sel.innerHTML='';
    const ph=el('option'); ph.value='';
    ph.textContent = listLoading ? t('sel_loading') : (filesCache.length ? t('sel_ph') : t('sel_err'));
    sel.appendChild(ph);
    const matching=filesCache.filter(f=>{
      if(!f.type) return true;      // 未标注类型的后端：宽松放行
      return f.type === r.type;     // 每行仅列出与其分区类型一致的镜像
    });
    matching.forEach(f=>{
      const o=el('option'); o.value=f.name;
      o.textContent=f.name + (f.size? '  ('+fmtBytes(f.size)+')' : '');
      if(f.name===st.selected) o.selected=true;
      sel.appendChild(o);
    });
    sel.disabled = isDesktop ? !matching.length : !filesCache.length;
  });
  populateFullImages();
}
function syncFlashModeUi(){
  $('#full-flash-panel').hidden = flashMode !== FLASH_MODES.FULL;
  $('#partition-flash-panel').hidden = flashMode !== FLASH_MODES.PARTITION;
  updateFlashBtn();
}
function populateFullImages(){
  const sel=$('#full-image-select');
  const invalidated=reconcileFullImageSelection(fullState,filesCache);
  const selected=fullState.selected;
  sel.innerHTML='';
  const ph=el('option'); ph.value=''; ph.textContent=t(filesCache.some(f=>f.type==='full')?'full_select':'full_none');
  sel.appendChild(ph);
  filesCache.filter(f=>f.type==='full').forEach(f=>{
    const o=el('option'); o.value=f.name; o.textContent=f.name+(f.size?'  ('+fmtBytes(f.size)+')':'');
    if(f.name===selected) o.selected=true;
    sel.appendChild(o);
  });
  sel.disabled=listLoading || !filesCache.some(f=>f.type==='full');
  if(invalidated) updateFlashBtn();
}
async function onSelectFullImage(name){
  const request=beginFullImageSelection(fullState,name);
  if(name){
    try{
      const data=await fetchFile(name);
      if(commitFullImageSelection(fullState,request,name,data)){
        logLine((isDesktop?'Loaded ':'Fetched ')+name+' ('+fmtBytes(data.length)+')'+(isDesktop?'':' from backend'),'ok');
      }
    }catch(err){
      if(isCurrentFullImageSelection(fullState,request,name)) throw err;
    }
  }
  updateFlashBtn();
}
async function onSelectFile(id, name, row){
  const st=rowState.get(id);
  if(!name){ st.selected=''; st.file=null; setRowSize(row,st); updateFlashBtn(); return; }
  st.selected=name;
  const size=row.querySelector('.fsize'); size.classList.remove('empty'); size.textContent='…';
  try{
    const data=await fetchFile(name);
    st.file={ name, size:data.length, data };
    setRowSize(row,st);
    if(!st.on){ st.on=true; row.classList.remove('off'); const cb=row.querySelector('.chk input'); if(cb) cb.checked=true; }
    logLine((isDesktop?'Loaded ':'Fetched ')+name+' ('+fmtBytes(data.length)+')'+(isDesktop?'':' from backend'),'ok');
  }catch(err){
    st.file=null; st.selected='';
    setRowSize(row,st);
    logLine((isDesktop?'Read ':'Fetch ')+name+' failed: '+(err.message||err),'err');
  }
  updateFlashBtn();
}
function setRowSize(row, st){
  const s=row.querySelector('.fsize');
  if(st.file){ s.textContent=fmtBytes(st.file.size); s.classList.remove('empty'); }
  else { s.textContent='—'; s.classList.add('empty'); }
}
let filesCache=[], listLoading=false, listError=false;
function mergeDesktopFiles(){
  const out=[...scannedFiles];
  const seenPaths=new Set(scannedFiles.map(f=>`${f.type}|${String(f.filePath||'').toLowerCase()}`));
  for(const rec of directFiles.values()){
    const key=`${rec.type}|${String(rec.filePath||'').toLowerCase()}`;
    if(!seenPaths.has(key)){
      seenPaths.add(key);
      out.push(rec);
    }
  }
  return out;
}
function registerDirectFile(rawRec, forcedType){
  const type=forcedType || rawRec.type || 'app';
  const existingScanned=scannedFiles.find(
    f=>f.type===type && f.filePath && f.filePath.toLowerCase()===String(rawRec.filePath||'').toLowerCase()
  );
  if(existingScanned) return existingScanned;
  for(const prev of directFiles.values()){
    if(prev.type===type && prev.filePath && prev.filePath.toLowerCase()===String(rawRec.filePath||'').toLowerCase()){
      prev.size=rawRec.size;
      return prev;
    }
  }
  let name=rawRec.name;
  const usedNames=new Set([
    ...scannedFiles.map(f=>f.name),
    ...Array.from(directFiles.keys()),
  ]);
  if(usedNames.has(name)){
    let idx=2;
    while(usedNames.has(`${rawRec.name} (${idx})`)) idx+=1;
    name=`${rawRec.name} (${idx})`;
  }
  const entry={
    name,
    size:rawRec.size,
    type,
    filePath:rawRec.filePath,
    direct:true,
  };
  directFiles.set(name, entry);
  return entry;
}
function renderLocalDirBar(){
  if(!isDesktop) return;
  const pathEl=$('#local-dir-path');
  const statsEl=$('#local-dir-stats');
  if(!pathEl || !statsEl) return;
  if(!desktopFirmwareDir){
    pathEl.textContent=t('dir_none');
    pathEl.title='';
    pathEl.classList.add('empty');
    statsEl.textContent='';
    return;
  }
  pathEl.textContent=desktopFirmwareDir;
  pathEl.title=desktopFirmwareDir;
  pathEl.classList.remove('empty');
  if(listLoading){
    statsEl.textContent=t('dir_scanning');
    return;
  }
  const labels=lang==='zh'
    ? { full:'完整', app:'固件', fs:'文件系统', bootloader:'引导', partition:'分区表', otadata:'OTA' }
    : { full:'full', app:'app', fs:'fs', bootloader:'boot', partition:'part', otadata:'ota' };
  const parts=Object.entries(labels)
    .map(([k, lbl])=>desktopDirCounts[k]?`${lbl}:${desktopDirCounts[k]}`:'')
    .filter(Boolean);
  const total=scannedFiles.length;
  statsEl.textContent=total
    ? (lang==='zh'?`共 ${total} 个镜像`:`${total} image(s)`) + (parts.length?` · ${parts.join(' / ')}`:'')
    : (lang==='zh'?'目录内未发现 .bin 镜像':'No .bin images found in folder');
}
function bindDesktopDropZone(zone, onFile){
  if(!isDesktop || !zone) return;
  ['dragenter','dragover'].forEach(ev=>zone.addEventListener(ev, e=>{
    e.preventDefault(); e.stopPropagation();
    zone.classList.add('dragover');
  }));
  ['dragleave','dragend'].forEach(ev=>zone.addEventListener(ev, e=>{
    e.preventDefault(); e.stopPropagation();
    if(!zone.contains(e.relatedTarget)) zone.classList.remove('dragover');
  }));
  zone.addEventListener('drop', async e=>{
    e.preventDefault(); e.stopPropagation();
    zone.classList.remove('dragover');
    const file=e.dataTransfer?.files?.[0];
    if(!file) return;
    await onFile(file);
  });
}
async function pickDesktopDir(){
  if(!isDesktop || busy) return;
  try{
    const scan=await desktop.pickFirmwareDir();
    if(!scan) return;
    desktopFirmwareDir=scan.dir||'';
    scannedFiles=scan.files||[];
    desktopDirCounts=scan.counts||{};
    filesCache=mergeDesktopFiles();
    renderLocalDirBar();
    populateSelects();
    logLine(`✓ ${desktopFirmwareDir} (${scannedFiles.length} image(s))`, 'ok');
  }catch(err){
    logLine('Scan folder failed: '+(err.message||err),'err');
  }
}
async function applyDesktopFullRecord(rawRec){
  if(!rawRec) return;
  if(rawRec.size !== FULL_IMAGE_SIZE){
    logLine(`${t('full_exact')} (${rawRec.name}: ${fmtBytes(rawRec.size)})`, 'err');
    return;
  }
  const entry=registerDirectFile(rawRec, 'full');
  filesCache=mergeDesktopFiles();
  populateFullImages();
  const sel=$('#full-image-select');
  if(sel) sel.value=entry.name;
  await onSelectFullImage(entry.name);
}
async function pickDesktopFullFile(){
  if(!isDesktop || busy) return;
  try{
    const rawRec=await desktop.pickFirmwareFile({
      forcedType:'full',
      title: lang==='zh' ? '选择 8MiB 完整镜像 (.bin)' : 'Select 8MiB Full Image (.bin)',
    });
    await applyDesktopFullRecord(rawRec);
  }catch(err){
    logLine('Open file failed: '+(err.message||err),'err');
  }
}
async function dropDesktopFullFile(file){
  if(!isDesktop || busy) return;
  try{
    const rawRec=await desktop.registerDroppedFile(file, { forcedType:'full' });
    await applyDesktopFullRecord(rawRec);
  }catch(err){
    logLine(t('msg_drop_unsupported')+' ('+(err.message||err)+')','err');
  }
}
async function applyDesktopRowRecord(rowId, row, rawRec){
  if(!rawRec) return;
  const rowDef=ROWS.find(r=>r.id===rowId);
  const entry=registerDirectFile(rawRec, rowDef?.type || 'app');
  filesCache=mergeDesktopFiles();
  populateSelects();
  const sel=row.querySelector('select[data-file-select="'+rowId+'"]');
  if(sel) sel.value=entry.name;
  await onSelectFile(rowId, entry.name, row);
}
async function pickDesktopRowFile(rowId, row){
  if(!isDesktop || busy) return;
  const rowDef=ROWS.find(r=>r.id===rowId);
  try{
    const rawRec=await desktop.pickFirmwareFile({
      forcedType: rowDef?.type || 'app',
      title: (lang==='zh'?`选择 ${rowDef?.zh||rowId} 镜像`:`Select ${rowDef?.en||rowId} image`),
    });
    await applyDesktopRowRecord(rowId, row, rawRec);
  }catch(err){
    logLine('Open file failed: '+(err.message||err),'err');
  }
}
async function dropDesktopRowFile(rowId, row, file){
  if(!isDesktop || busy) return;
  const rowDef=ROWS.find(r=>r.id===rowId);
  try{
    const rawRec=await desktop.registerDroppedFile(file, { forcedType: rowDef?.type || 'app' });
    await applyDesktopRowRecord(rowId, row, rawRec);
  }catch(err){
    logLine(t('msg_drop_unsupported')+' ('+(err.message||err)+')','err');
  }
}
async function fetchFileList(){
  if(isDesktop){
    if(desktopFirmwareDir){
      const scan=await desktop.scanFirmwareDir(desktopFirmwareDir);
      desktopFirmwareDir=scan.dir || desktopFirmwareDir;
      scannedFiles=scan.files || [];
      desktopDirCounts=scan.counts || {};
    }else{
      scannedFiles=[];
      desktopDirCounts={};
    }
    if(directFiles.size){
      const paths=[...directFiles.values()].map(f=>f.filePath).filter(Boolean);
      const existsMap=await desktop.checkFilesExist(paths);
      for(const [k, rec] of directFiles.entries()){
        if(rec.filePath && existsMap[rec.filePath]===false) directFiles.delete(k);
      }
    }
    return mergeDesktopFiles();
  }
  const imgs=await listImages();
  return imgs.map(i=>({ name:i.name, size:i.size, type:i.type }));
}
async function fetchFile(name){
  if(isDesktop){
    const rec=filesCache.find(f=>f.name===name) || directFiles.get(name);
    if(!rec || !rec.filePath) throw new Error('local firmware file not found');
    const data=await desktop.readFirmwareFile(rec.filePath);
    return new Uint8Array(data);
  }
  const rec=await getImage(name);
  if(!rec || !rec.data) throw new Error('image not found on server');
  return new Uint8Array(rec.data);
}
async function refreshFileList(silent){
  listLoading=true; listError=false; populateSelects();
  if(isDesktop){
    renderLocalDirBar();
    try{
      const prev=filesCache.length;
      filesCache=await fetchFileList();
      if(!silent || filesCache.length!==prev){
        if(desktopFirmwareDir){
          logLine(`✓ ${desktopFirmwareDir} (${scannedFiles.length} image(s))`,'ok');
        }else if(!silent){
          logLine(t('dir_none'),'dim');
        }
      }
    }catch(err){
      scannedFiles=[]; desktopDirCounts={};
      filesCache=mergeDesktopFiles(); listError=true;
      logLine('Scan folder failed: '+(err.message||err),'err');
    }finally{
      listLoading=false; renderLocalDirBar(); populateSelects();
    }
    return;
  }
  const base=apiBase()||'';
  if(!silent) logLine('Loading image list — GET '+base+'/api/firmware','cmd');
  try{
    const prev=filesCache.length;
    filesCache=await fetchFileList();
    if(!silent || filesCache.length!==prev){
      if(filesCache.length) logLine('✓ '+filesCache.length+' image(s) from server '+(base||'(same origin)'),'ok');
      else logLine('No images on server — upload firmware / filesystem images in 管理后台 (Firmware Console).','dim');
    }
  }catch(err){
    filesCache=[]; listError=true;
    logLine('Cannot reach image server: '+(err.message||err),'err');
    logLine('Expected: GET '+base+'/api/firmware → JSON [names]; GET '+base+'/api/firmware/<name> → raw .bin. Set the server address in 管理后台.','dim');
  }finally{
    listLoading=false; populateSelects();
  }
}
function updateFlashBtn(){
  const ready = flashMode===FLASH_MODES.FULL
    ? !!fullState.file
    : ROWS.some(r=>{const s=rowState.get(r.id);return s.on && s.file;});
  $('#btn-flash').disabled = !(chipReady && ready && !busy);
}

// ---------- language ----------
function applyLang(){
  document.documentElement.lang = lang==='zh'?'zh':'en';
  document.querySelectorAll('[data-i18n]').forEach(e=>{ const k=e.getAttribute('data-i18n'); if(I18N[lang][k]!=null) e.textContent=I18N[lang][k]; });
  $('#lang').querySelectorAll('button').forEach(b=>b.classList.toggle('on', b.dataset.lang===lang));
  $('#mon-send').placeholder=t('mon_send_ph');
  setStatus(statusEl.dataset.state||'idle');
  // update connect btn label
  const connectLbl = isDesktop ? t('b_connect_desktop') : t('b_connect');
  $('#btn-connect').querySelector('span').textContent = portRef ? t('b_disconnect') : connectLbl;
  if(isDesktop){
    const rf=$('#btn-refresh')?.querySelector('span');
    if(rf) rf.textContent=t('b_rescan');
    const ft=$('#foot-text');
    if(ft) ft.textContent=t('foot_desktop');
    if(!portRef) setPortLine(t('p_none_desktop'), false);
    renderLocalDirBar();
    renderDesktopPorts(desktopPorts);
  }
  $('#btn-mon').querySelector('span').textContent = monitoring ? t('b_mon_stop') : t('b_mon_start');
  if(!chipReady){ const c=$('#i-chip'); if(c.classList.contains('empty')) c.textContent=t('dash_connect'); }
  renderRows();
}

// ---------- esptool-js dynamic import ----------
async function ensureLib(){
  if(libReady) return true;
  try{
    const mod = await import('./vendor/esptool-js.bundle.js');
    ESPLoader = mod.ESPLoader; Transport = mod.Transport;
    libReady = !!(ESPLoader && Transport);
    return libReady;
  }catch(err){
    logLine('Failed to load esptool-js library: '+err.message,'err');
    logLine('Check that vendor/esptool-js.bundle.js is accessible (must be served over HTTP, not opened as file://).','dim');
    return false;
  }
}

// ---------- desktop COM ports ----------
function syncDesktopPortSelectDisabled(){
  if(!isDesktop) return;
  const sel=$('#port-select');
  if(sel) sel.disabled = busy || !!portRef || !desktopPorts.length;
  const btn=$('#btn-connect');
  if(btn) btn.disabled = busy || (!portRef && !desktopPorts.length);
}
function renderDesktopPorts(ports, { preferredPort = '' } = {}){
  if(!isDesktop) return;
  desktopPorts = Array.isArray(ports) ? ports : [];
  const sel=$('#port-select');
  if(!sel) return;
  const prev = selectedDesktopPort?.portName || sel.value || preferredPort || '';
  sel.innerHTML='';
  if(!desktopPorts.length){
    const ph=el('option'); ph.value=''; ph.textContent=t('p_empty');
    sel.appendChild(ph);
    syncDesktopPortSelectDisabled();
    return;
  }
  desktopPorts.forEach(p=>{
    const o=el('option');
    o.value=p.portName;
    o.textContent=p.label || p.portName;
    sel.appendChild(o);
  });
  const keep = desktopPorts.find(p=>p.portName===prev);
  if(keep){
    sel.value=keep.portName;
  }else{
    const esp = desktopPorts.find(p=>p.usbVendorId===0x303A) || desktopPorts[0];
    sel.value=esp.portName;
  }
  syncDesktopPortSelectDisabled();
}
async function refreshDesktopPorts(silent, { preferredPort = '' } = {}){
  if(!isDesktop) return;
  try{
    const ports = await desktop.listSerialPorts();
    renderDesktopPorts(ports, { preferredPort });
    if(!silent){
      if(ports.length) logLine(`✓ ${ports.length} COM port(s): ${ports.map(p=>p.portName).join(', ')}`,'dim');
      else logLine(t('p_empty'),'dim');
    }
  }catch(err){
    renderDesktopPorts([]);
    logLine('List COM ports failed: '+(err.message||err),'err');
  }
}

// ---------- connect / identify ----------
async function doConnect(){
  if(portRef){ await doDisconnect(); return; }
  if(!('serial' in navigator)){ showBanner('warn'); return; }
  if(!(await ensureLib())){ setStatus('error'); return; }
  let port;
  let desktopPortMeta = null;
  if(isDesktop){
    const targetCom = $('#port-select')?.value || '';
    if(!targetCom){ logLine(t('msg_no_port'),'warn'); return; }
    desktopPortMeta = desktopPorts.find(p=>p.portName===targetCom) || { portName:targetCom, label:targetCom };
    try{
      await desktop.selectPendingPort(targetCom);
      port = await navigator.serial.requestPort();
    }catch(e){
      if(e && e.name==='NotFoundError'){
        logLine(`${t('msg_port_missing')} (${targetCom})`,'warn');
        await refreshDesktopPorts(true);
        return;
      }
      showBanner('err', e.message);
      return;
    }finally{
      await desktop.clearPendingPort().catch(()=>{});
    }
  }else{
    try{ port = await navigator.serial.requestPort(); }
    catch(e){ if(e && e.name==='NotFoundError'){ /* user cancelled */ return; } showBanner('err', e.message); return; }
  }

  portRef = port;
  selectedDesktopPort = desktopPortMeta;
  const info = port.getInfo ? port.getInfo() : {};
  const pname = desktopPortMeta
    ? (desktopPortMeta.label || desktopPortMeta.portName)
    : (info.usbVendorId!=null
      ? `USB ${hex4(info.usbVendorId)}:${hex4(info.usbProductId)}`
      : 'Serial Port');
  setPortLine(pname, true);
  $('#btn-connect').querySelector('span').textContent=t('b_disconnect');
  syncDesktopPortSelectDisabled();

  await identify();
}
function hex4(n){ return '0x'+Number(n).toString(16).padStart(4,'0'); }
function setPortLine(name, active){
  $('#port-name').textContent=name;
  $('#port-name').classList.toggle('muted', !active);
  $('#port-line').classList.toggle('active', active);
}

async function identify(){
  if(busy) return;
  const operation=createOperationContext();
  activeOperation=operation;
  setBusy(true); setStatus('busy'); abortFlag=false;
  resetChipCells();
  logLine(t('msg_connected'),'cmd');
  const baud=parseInt($('#baud').value,10);
  let transport;
  try{
    transport = new Transport(portRef, true);
    activeTransport=transport;
    const loader = new ESPLoader(createLoaderOptions({
      transport,
      baudrate: baud,
      terminal: espTerminal,
    }));
    const chipName = await loader.main();
    if(operation.aborted) throw new Error('__abort__');
    chip.name = (loader.chip && loader.chip.CHIP_NAME) || chipName || '';
    if(chip.name){ $('#chip-sub').textContent=chip.name; }
    await tryFlashSize(loader);
    if(operation.aborted) throw new Error('__abort__');
    adjustBootloaderOffset(chip.name||chip.desc);
    chipReady=true;
    syncWatchdogFeedUi();
    if($('#opt-watchdog-feed')?.checked && !chipSupportsWatchdogFeed()){
      logLine(t('msg_watchdog_unsupported'),'warn');
    }
    setStatus('connected');
    logLine('✓ '+(chip.desc||chip.name||'chip')+' ready','ok');
  }catch(err){
    const msg=(err && err.message)||String(err);
    const userAborted=operation.aborted || (activeOperation===operation && abortFlag) || msg==='__abort__';
    chipReady=false;
    if(userAborted){
      const abortReset=await waitForAbortReset(operation);
      logLine(t('msg_aborted'),'warn');
      setStatus('connected');
      if(abortReset.attempted && !abortReset.succeeded){
        logLine(t('msg_power_cycle_required'),'warn');
      }
    }else{
      setStatus('error');
      logLine('Connect failed: '+msg,'err');
      logLine('Tip: hold BOOT (and tap EN/RST) to force download mode, then retry.','dim');
    }
  }finally{
    await waitForAbortReset(operation);
    if(activeOperation===operation){
      const finalTransport=activeTransport;
      activeTransport=null;
      try{ await finalTransport?.disconnect(); }catch(e){}
      if(activeOperation===operation){
        activeOperation=null;
        setBusy(false);
        updateFlashBtn();
      }
    }
  }
}
async function tryFlashSize(loader){
  if(chip.flash) return;
  try{
    if(typeof loader.readFlashId==='function'){
      const fid=await loader.readFlashId();
      const exp=(fid>>16)&0xff;
      if(exp>=0x12 && exp<=0x1b){ chip.flash=fmtBytes(2**exp); setChipCell('i-flash', chip.flash); }
    }
  }catch(e){ /* ignore */ }
}
function adjustBootloaderOffset(name){
  if(!name) return;
  const second = /S3|C3|C2|C6|H2|C5|P4/i.test(name);
  const off = second ? '0x0' : '0x1000';
  const st=rowState.get('bootloader');
  if(!st) return;
  if(!st.edited && st.addr!==off){
    st.addr=off;
    const row=ftable.querySelector('[data-row="bootloader"] .addr');
    if(row) row.value=off;
    logLine(`Bootloader offset set to ${off} for ${name}`,'dim');
  }
}

async function doDisconnect(){
  if(monitoring) await stopMonitor();
  try{ await activeTransport?.disconnect(); }catch(e){}
  activeTransport=null; portRef=null; selectedDesktopPort=null; chipReady=false;
  syncWatchdogFeedUi();
  setPortLine(isDesktop?t('p_none_desktop'):t('p_none'), false);
  $('#btn-connect').querySelector('span').textContent=isDesktop?t('b_connect_desktop'):t('b_connect');
  syncDesktopPortSelectDisabled();
  resetChipCells(); setStatus('idle'); updateFlashBtn();
  logLine(t('msg_disconnected'),'dim');
}

// ---------- flashing ----------
let flashList=[];
async function doFlash(){
  if(!chipReady){ logLine(t('msg_need_chip'),'warn'); return; }
  let plan;
  try{
    plan=createFlashPlan({
      mode:flashMode,
      fullFile:fullState.file,
      eraseRequested:$('#opt-erase').checked,
      flashSize:$('#flash-size').value,
      partitions:ROWS.map(r=>{
        const s=rowState.get(r.id);
        return {
          id:r.id,
          name:lang==='zh'?r.zh:r.en,
          on:s.on,
          address:parseAddr(s.addr),
          addrStr:s.addr,
          file:s.file,
        };
      }),
    });
  }catch(err){
    const wrongFullSize=fullState.file && (fullState.file.size!==FULL_IMAGE_SIZE || fullState.file.data.length!==FULL_IMAGE_SIZE);
    const message=wrongFullSize && err.message==='The complete image must be exactly 8MiB' ? t('full_exact') : (err.message||String(err));
    logLine(message,'err');
    return;
  }
  flashList=plan.entries;

  const operation=createOperationContext();
  activeOperation=operation;
  setBusy(true); setStatus('busy'); abortFlag=false;
  showProgress(true); setProgress(0,''); indet(true);
  logLine('— '+t('msg_flash_start'),'cmd');
  flashList.forEach(f=>logLine(`  ${f.addrStr.padEnd(10)} ${f.name}  (${fmtBytes(f.size)})`,'dim'));

  const baud=parseInt($('#baud').value,10);
  const feedEnabled = $('#opt-watchdog-feed')?.checked === true;
  let transport;
  let loader;
  try{
    transport=new Transport(portRef, true);
    activeTransport=transport;
    loader = createTpl5010Loader(
      ESPLoader,
      createLoaderOptions({ transport, baudrate: baud, terminal: espTerminal }),
      { enabled: feedEnabled },
    );
    activeFlashLoader = loader;
    await loader.main();
    if(operation.aborted) throw new Error('__abort__');

    if(plan.eraseAll){
      logLine(t('msg_erasing'),'cmd'); indet(true); setProgress(null,'erase');
      await loader.eraseFlash();
      if(operation.aborted) throw new Error('__abort__');
    }

    const opts={
      fileArray: flashList.map(f=>({ data:u8bin(f.data), address:f.address })),
      flashSize: plan.flashSize,
      flashMode: 'keep',
      flashFreq: 'keep',
      eraseAll: false,
      compress: $('#opt-compress').checked,
      reportProgress: (idx,written,total)=>onFlashProgress(idx,written,total),
    };
    indet(false);
    await loader.writeFlash(opts);
    if(operation.aborted) throw new Error('__abort__');

    setProgress(100,''); markRowBar(null);
    try{
      await loader.stopTpl5010Feed();
    }catch(stopError){
      logLine('Watchdog feed cleanup failed: '+(stopError?.message||stopError),'warn');
    }
    if(operation.aborted) throw new Error('__abort__');
    if(activeTransport===transport) activeTransport=null;
    startAbortReset(operation, transport, async()=>{
      await loader.after('hard_reset');
    });
    const successfulReset=await waitForAbortReset(operation);
    if(successfulReset.error){
      logLine(t('msg_power_cycle_required')+': '+(successfulReset.error?.message||successfulReset.error),'warn');
      throw successfulReset.error;
    }
    if(operation.aborted) throw new Error('__abort__');
    logLine(t('msg_flash_done'),'ok');

    /* reset Promise 已断开 esptool transport，可以用 WebSerial 打开 115200 做 CLI */
    if($('#opt-write-gw')?.checked){
      await writeGatewayIdAfterFlash();
    }
    setStatus('connected');
  }catch(err){
    const msg=(err && err.message)||String(err);
    const userAborted=operation.aborted || (activeOperation===operation && abortFlag) || msg==='__abort__';
    if(userAborted){
      const abortReset=await waitForAbortReset(operation);
      logLine(t('msg_aborted'),'warn');
      setStatus('connected');
      if(!abortReset.succeeded){
        logLine(t('msg_power_cycle_required'),'warn');
      }
    }else if(err?.code === 'TPL5010_FEED_INIT_FAILED'){
      logLine(t('msg_watchdog_init_fail')+': '+msg,'err');
      setStatus('error');
    }else{
      logLine('Flash failed: '+msg,'err');
      setStatus('error');
    }

    if(loader?.tpl5010FeedAttempted && !userAborted){
      try{
        await loader.stopTpl5010Feed();
      }catch(stopError){
        logLine('Watchdog feed cleanup failed: '+(stopError?.message||stopError),'warn');
      }
      let startedRecoveryReset=false;
      if(!operation.abortResetPromise){
        if(activeTransport===transport) activeTransport=null;
        startAbortReset(operation, transport, async()=>{
          await createHardReset(transport).reset();
        });
        startedRecoveryReset=true;
      }
      const recoveryReset=await waitForAbortReset(operation);
      if(startedRecoveryReset && recoveryReset.error){
        logLine(t('msg_power_cycle_required')+': '+(recoveryReset.error?.message||recoveryReset.error),'warn');
      }
    }
  }finally{
    await waitForAbortReset(operation);
    if(activeOperation===operation){
      const finalTransport=activeTransport;
      activeTransport=null;
      activeFlashLoader=null;
      try{ await finalTransport?.disconnect(); }catch(e){}
      if(activeOperation===operation){
        activeOperation=null;
        clearRowBars();
        setBusy(false);
        setTimeout(()=>showProgress(false), 1200);
        updateFlashBtn();
      }
    }
  }
}

// ---------- post-flash GatewayID via debug CLI ----------
const GW_CLI_BAUD = 115200;
const GW_BOOT_WAIT_MS = 45000;
const GW_CMD_TIMEOUT_MS = 8000;

function sleep(ms){ return new Promise(r=>setTimeout(r, ms)); }

function normalizeGwId(raw){
  const s=String(raw||'').trim().toLowerCase();
  if(!/^[0-9a-f]{16}$/.test(s)) return null;
  return s;
}

function syncGwFieldsUi(){
  const on=!!$('#opt-write-gw')?.checked;
  $('#gw-fields')?.classList.toggle('disabled', !on);
}

async function ensurePortClosed(){
  try{ await activeTransport?.disconnect(); }catch(e){}
  activeTransport=null;
  if(monitoring){
    try{ await stopMonitor(); }catch(e){}
  }
  try{
    if(portRef && portRef.readable) await portRef.close();
  }catch(e){}
}

function isEspUsbSerialJtag(port){
  const info = port?.getInfo?.() || {};
  return Number(info.usbVendorId) === 0x303A;
}

/**
 * UART0 USB-UART（GD6-Downloader / H1）打开串口时常置位 DTR，并可能对 RTS 产生毛刺。
 * 复位释放时若 DTR 仍为 true，IO0 被采样为低，芯片停在 ROM 下载模式，debug CLI 不会出现。
 * 原生 USB-Serial-JTAG（VID 0x303A）没有这套自动复位电路，再拉 RTS 会让 USB 重新枚举，必须跳过。
 */
async function ensureAppModeAfterOpen(port){
  if(!port || isEspUsbSerialJtag(port) || typeof port.setSignals !== 'function') return;
  await port.setSignals({ dataTerminalReady: false, requestToSend: true });
  await sleep(100);
  await port.setSignals({ dataTerminalReady: false, requestToSend: false });
}

/* CLI 回复可能与 ESP_LOG 粘在同一行（UART0 上常见 "OK authI (1234) tag: ..."）。 */
function isCliReadyLine(ln){
  return /debug CLI ready/i.test(ln);
}
function isCliErrLine(ln){
  return /ERR /.test(ln);
}
function isOkAuthLine(ln){
  return /OK auth/.test(ln);
}
function isOkGwLine(ln){
  return /OK gw=/.test(ln);
}
function isOkSetGwLine(ln){
  return /OK set gw=/.test(ln);
}

/**
 * 烧录 hard_reset 后：115200 打开串口 → 等 CLI → auth → set gw。
 * 协议与固件 src/debug_cli.c 一致。
 */
async function writeGatewayIdAfterFlash(){
  const gw=normalizeGwId($('#gw-id')?.value);
  const pass=String($('#gw-pass')?.value||'');
  if(!gw){ logLine(t('msg_gw_bad_id'),'err'); return; }
  if(!pass){ logLine(t('msg_gw_need_pass'),'err'); return; }
  if(!portRef){ logLine(t('msg_need_chip'),'err'); return; }

  logLine('— '+t('msg_gw_start'),'cmd');
  logLine(t('msg_gw_wait_cli'),'dim');

  await ensurePortClosed();
  /* 给 hard_reset 一点时间释放 USB */
  await sleep(1500);

  let reader=null, writer=null;
  const decoder=new TextDecoder();
  let buf='';
  try{
    await portRef.open({ baudRate: GW_CLI_BAUD });
    try{
      await ensureAppModeAfterOpen(portRef);
    }catch(e){
      logLine('UART0 run-mode reset skipped: '+(e.message||e),'warn');
    }
    reader=portRef.readable.getReader();
    writer=portRef.writable.getWriter();

    const sendLine=async (line)=>{
      logLine('» '+line.replace(/auth\s+\S+/i,'auth ****'),'cmd');
      await writer.write(new TextEncoder().encode(line+'\r\n'));
    };

    const waitMatch=async (pred, timeoutMs, label)=>{
      const deadline=Date.now()+timeoutMs;
      while(Date.now()<deadline){
        if(abortFlag) throw new Error('__abort__');
        const remaining=deadline-Date.now();
        const raced=await Promise.race([
          reader.read().then(r=>({kind:'data', r})),
          sleep(Math.min(200, Math.max(1, remaining))).then(()=>({kind:'tick'})),
        ]);
        if(raced.kind==='data'){
          const {value, done}=raced.r;
          if(done) break;
          if(value){
            buf+=decoder.decode(value,{stream:true});
            let i;
            while((i=buf.indexOf('\n'))>=0){
              const ln=buf.slice(0,i).replace(/\r/g,'');
              buf=buf.slice(i+1);
              if(ln.trim()) logLine(ln, /\bERR\b/i.test(ln)?'err':(/\bOK\b/.test(ln)?'ok':'dim'));
              if(pred(ln)) return ln;
            }
          }
        }
      }
      throw new Error(label||t('msg_gw_timeout'));
    };

    /* 只认 "debug CLI ready"。/debug_cli/ 会误匹配 "USJ driver installed" 并过早发 auth。 */
    let ready=false;
    try{
      await waitMatch(isCliReadyLine, GW_BOOT_WAIT_MS, t('msg_gw_timeout'));
      ready=true;
    }catch(e){
      /* 未匹配到 banner：仍尝试发命令（部分构建日志被过滤） */
      logLine('CLI banner not seen; probing with get gw…','warn');
    }
    if(!ready){
      await sendLine('get gw');
      try{
        await waitMatch(ln=>isOkGwLine(ln) || isCliErrLine(ln), GW_CMD_TIMEOUT_MS);
      }catch(e){
        throw new Error(t('msg_gw_timeout'));
      }
    }

    logLine(t('msg_gw_auth'),'cmd');
    await sendLine('auth '+pass);
    const authLine=await waitMatch(
      ln=>isOkAuthLine(ln) || isCliErrLine(ln),
      GW_CMD_TIMEOUT_MS
    );
    if(!isOkAuthLine(authLine) || isCliErrLine(authLine)){
      throw new Error(authLine||t('msg_gw_fail'));
    }

    logLine(t('msg_gw_set'),'cmd');
    await sendLine('set gw '+gw);
    const setLine=await waitMatch(
      ln=>isOkSetGwLine(ln) || isCliErrLine(ln),
      GW_CMD_TIMEOUT_MS
    );
    if(!isOkSetGwLine(setLine) || isCliErrLine(setLine)){
      throw new Error(setLine||t('msg_gw_fail'));
    }
    logLine(t('msg_gw_ok'),'ok');
  }catch(err){
    const msg=(err && err.message)||String(err);
    if(msg==='__abort__') logLine(t('msg_aborted'),'warn');
    else logLine(t('msg_gw_fail')+': '+msg,'err');
  }finally{
    try{ reader?.releaseLock(); }catch(e){}
    try{ writer?.releaseLock(); }catch(e){}
    try{ if(portRef?.readable) await portRef.close(); }catch(e){}
  }
}

function onFlashProgress(idx, written, total){
  const f=flashList[idx]; if(!f) return;
  const filePct = total? written/total : 0;
  // overall across files weighted by size
  let done=0, all=0;
  flashList.forEach((x,i)=>{ all+=x.size; if(i<idx) done+=x.size; else if(i===idx) done+=x.size*filePct; });
  const pct=all? Math.round(done/all*100):0;
  setProgress(pct, `${idx+1}/${flashList.length} · ${f.name}`);
  markRowBar(f.id, Math.round(filePct*100));
}

// ---------- progress UI ----------
function showProgress(on){ $('#progress').style.display=on?'flex':'none'; }
function setProgress(pct, stage){
  $('#pg-stage').textContent=stage?(' · '+stage):'';
  if(pct==null){ $('#pg-pct').textContent='…'; return; }
  $('#pg-pct').textContent=pct+'%';
  $('#pbar i').style.width=pct+'%';
}
function indet(on){ $('#pbar').classList.toggle('indet',on); if(on)$('#pbar i').style.width=''; }
function markRowBar(id, pct){
  ftable.querySelectorAll('.frow').forEach(r=>{
    const bar=r.querySelector('.rowbar i');
    if(id && r.dataset.row===id){ r.classList.add('flashing'); bar.style.width=(pct||0)+'%'; }
    else if(id && r.dataset.row!==id){ r.classList.remove('flashing'); }
  });
}
function clearRowBars(){ ftable.querySelectorAll('.frow').forEach(r=>{ r.classList.remove('flashing'); r.querySelector('.rowbar i').style.width='0'; }); }

// ---------- abort ----------
async function doStop(){
  if(!busy) return;
  abortFlag=true;
  const transport=activeTransport;
  const operation=activeOperation;
  logLine(t('msg_aborting'),'warn');
  if(!operation) return;
  operation.aborted=true;
  let startedReset=false;
  if(transport && !operation.abortResetPromise){
    activeTransport=null;
    startAbortReset(
      operation,
      transport,
      currentTransport=>createHardReset(currentTransport).reset(),
    );
    startedReset=true;
  }
  const abortReset=await waitForAbortReset(operation);
  if(startedReset && abortReset.error){
    logLine(t('msg_power_cycle_required')+': '+(abortReset.error?.message||abortReset.error),'warn');
  }
}

// ---------- busy state ----------
function setBusy(b){
  busy=b;
  syncWatchdogFeedUi();
  $('#btn-connect').disabled=b;
  $('#btn-refresh').disabled=b;
  $('#btn-flash').disabled = b || !chipReady;
  $('#btn-stop').disabled=!b;
  $('#btn-mon').disabled=b;
  if(isDesktop){
    const rfp=$('#btn-refresh-ports'); if(rfp) rfp.disabled=b;
    const pd=$('#btn-pick-dir'); if(pd) pd.disabled=b;
    const pf=$('#btn-pick-full'); if(pf) pf.disabled=b;
    document.querySelectorAll('.row-browse').forEach(btn=>{ btn.disabled=b; });
    syncDesktopPortSelectDisabled();
  }
  if(!b) updateFlashBtn();
}

// ---------- serial monitor ----------
async function toggleMonitor(){
  if(monitoring){ await stopMonitor(); return; }
  if(!portRef){ logLine(t('msg_need_chip'),'warn'); return; }
  if(busy){ return; }
  const baud=parseInt($('#mon-baud').value,10);
  try{
    // make sure any esptool transport is closed
    try{ await activeTransport?.disconnect(); }catch(e){}
    activeTransport=null;
    if(portRef.readable){ /* already open */ } else { await portRef.open({ baudRate:baud }); }
    monitoring=true; monClosing=false;
    $('#btn-mon').querySelector('span').textContent=t('b_mon_stop');
    $('#btn-mon').classList.add('danger');
    $('#mon-send').disabled=false;
    clearEmpty(monEl);
    logLine('— '+t('msg_mon_on')+` @ ${baud} —`,'cmd',monEl);
    readMonitorLoop();
  }catch(err){
    monitoring=false;
    logLine('Monitor error: '+(err.message||err),'err',monEl);
  }
}
async function readMonitorLoop(){
  const decoder=new TextDecoder();
  try{
    monReader=portRef.readable.getReader();
    let line='';
    while(monitoring){
      const {value,done}=await monReader.read();
      if(done) break;
      if(value){
        const text=decoder.decode(value,{stream:true});
        line+=text;
        let i;
        while((i=line.indexOf('\n'))>=0){ const ln=line.slice(0,i).replace(/\r/g,''); line=line.slice(i+1); appendMon(ln); }
      }
    }
    if(line.trim()) appendMon(line.replace(/\r/g,''));
  }catch(err){
    if(!monClosing) logLine('Monitor read error: '+(err.message||err),'err',monEl);
  }finally{
    try{ monReader?.releaseLock(); }catch(e){}
    monReader=null;
  }
}
function appendMon(ln){
  if(ln==='') { logLine(' ', 'dim', monEl); return; }
  const cls = /error|fail|abort|panic|guru meditation|backtrace/i.test(ln)?'err'
            : /warn/i.test(ln)?'warn'
            : /\bok\b|ready|connected|started|success/i.test(ln)?'ok':'info';
  logLine(ln, cls, monEl);
}
async function stopMonitor(){
  monClosing=true; monitoring=false;
  try{ await monReader?.cancel(); }catch(e){}
  try{ monWriter?.releaseLock(); }catch(e){} monWriter=null;
  try{ if(portRef && portRef.readable) await portRef.close(); }catch(e){}
  $('#btn-mon').querySelector('span').textContent=t('b_mon_start');
  $('#btn-mon').classList.remove('danger');
  $('#mon-send').disabled=true;
  logLine('— '+t('msg_mon_off')+' —','dim',monEl);
}
async function monitorSend(text){
  if(!monitoring || !portRef?.writable) return;
  try{
    monWriter=portRef.writable.getWriter();
    await monWriter.write(new TextEncoder().encode(text+'\r\n'));
    monWriter.releaseLock(); monWriter=null;
    logLine('» '+text,'cmd',monEl);
  }catch(e){ logLine('Send failed: '+e.message,'err',monEl); }
}

// ---------- banner ----------
function showBanner(kind, extra){
  const b=$('#serial-banner');
  b.className='banner '+(kind==='err'?'err':'warn')+' show';
  if(extra) logLine('WebSerial: '+extra,'err');
}

// ---------- tabs ----------
function switchTab(tab){
  document.querySelectorAll('.tab').forEach(b=>b.classList.toggle('on',b.dataset.tab===tab));
  const isLog=tab==='log';
  logEl.classList.toggle('mono-hide',!isLog);
  monEl.classList.toggle('mono-hide',isLog);
  $('#mon-input').classList.toggle('mono-hide',isLog);
  $('#log-tools').classList.toggle('mono-hide',!isLog);
  $('#mon-tools').classList.toggle('mono-hide',isLog);
}

// ---------- session guard ----------
async function guardSession(){
  if(isDesktop){
    document.body.classList.add('desktop');
    $('#nav-admin')?.classList.add('hide');
    const box=$('#userbox'); if(box) box.style.display='none';
    const bsub=$('#brand-sub'); if(bsub) bsub.textContent='esptool-js · Desktop (Windows COM) · ESP32 / S2 / S3 / C3 / C6 / H2';
    const csub=$('#conn-sub'); if(csub) csub.textContent='Windows COM';
    return { user:'local', role:'local' };
  }
  const info = await me();
  if(!info){ location.href = 'login.html'; return null; }
  const box = $('#userbox');
  const roleCls = info.role === 'operator' ? 'operator' : '';
  $('#uchip').textContent = '';
  $('#uchip').append(info.user, ' · ');
  const roleSpan = document.createElement('span');
  roleSpan.className = 'role ' + roleCls;
  roleSpan.textContent = info.role;
  $('#uchip').append(roleSpan);
  box.style.display = 'flex';
  // operators have no management console — hide the link
  const nav = $('#nav-admin'); if(nav && info.role !== 'admin') nav.classList.add('hide');
  $('#btn-logout').addEventListener('click', async ()=>{ await logout(); location.href = 'login.html'; }, { once:true });
  return info;
}

// ---------- wire up ----------
async function init(){
  if(!(await guardSession())) return;   // not logged in → redirected to login
  applyLang();
  setStatus('idle');
  if(!('serial' in navigator)) showBanner('warn');

  $('#lang').addEventListener('click',e=>{ const b=e.target.closest('button'); if(!b)return; lang=b.dataset.lang; localStorage.setItem('esp_lang',lang); applyLang(); });
  $('#btn-connect').addEventListener('click',doConnect);
  $('#btn-flash').addEventListener('click',()=>{
    if($('#opt-write-gw')?.checked){
      if(!normalizeGwId($('#gw-id')?.value)){ logLine(t('msg_gw_bad_id'),'warn'); return; }
      if(!String($('#gw-pass')?.value||'')){ logLine(t('msg_gw_need_pass'),'warn'); return; }
    }
    doFlash();
  });
  $('#btn-stop').addEventListener('click',doStop);
  $('#btn-refresh').addEventListener('click',refreshFileList);
  $('#mode-full').addEventListener('change',()=>{ flashMode=FLASH_MODES.FULL; syncFlashModeUi(); });
  $('#mode-partition').addEventListener('change',()=>{ flashMode=FLASH_MODES.PARTITION; syncFlashModeUi(); });
  $('#full-image-select').addEventListener('change',e=>{
    onSelectFullImage(e.target.value).catch(err=>{
      fullState.file=null;
      logLine('Fetch '+e.target.value+' failed: '+(err.message||err),'err');
      updateFlashBtn();
    });
  });
  syncFlashModeUi();
  $('#opt-write-gw')?.addEventListener('change',syncGwFieldsUi);
  syncGwFieldsUi();
  $('#btn-clear').addEventListener('click',()=>{ logEl.innerHTML=''; clearEmpty(logEl); logEl.appendChild(emptyState('log')); });
  $('#btn-copy').addEventListener('click',()=>{ const txt=[...logEl.querySelectorAll('.ln .tx')].map(n=>n.textContent).join('\n'); navigator.clipboard?.writeText(txt); flashIcon('#btn-copy'); });

  document.querySelectorAll('.tab').forEach(b=>b.addEventListener('click',()=>switchTab(b.dataset.tab)));
  $('#btn-mon').addEventListener('click',toggleMonitor);
  $('#mon-baud').addEventListener('change',e=>{ $('#mon-baud-badge').textContent=e.target.value; });
  $('#mon-send').addEventListener('keydown',e=>{ if(e.key==='Enter'&&e.target.value){ monitorSend(e.target.value); e.target.value=''; } });

  // pre-load library in background (best effort)
  if('serial' in navigator) ensureLib();

  if(isDesktop){
    // Prevent default browser file-open when dropping files outside a drop zone
    ['dragover','drop'].forEach(ev=>window.addEventListener(ev, e=>e.preventDefault()));
    $('#btn-refresh-ports')?.addEventListener('click',()=>refreshDesktopPorts(false));
    $('#port-select')?.addEventListener('change',e=>{ if(e.target.value) desktop.saveLastPort(e.target.value).catch(()=>{}); });
    $('#btn-pick-dir')?.addEventListener('click',pickDesktopDir);
    $('#btn-pick-full')?.addEventListener('click',pickDesktopFullFile);
    bindDesktopDropZone($('#full-flash-panel'), dropDesktopFullFile);

    desktop.onPortsChanged(ports=>{
      renderDesktopPorts(ports);
      if(!busy && portRef && selectedDesktopPort && !ports.some(p=>p.portName===selectedDesktopPort.portName)){
        logLine(`${t('msg_port_unplugged')} (${selectedDesktopPort.portName})`,'warn');
        doDisconnect();
      }
    });
    navigator.serial?.addEventListener('disconnect', e=>{
      if(!busy && portRef && (!e.target || e.target===portRef)){
        logLine(t('msg_port_unplugged'),'warn');
        doDisconnect();
      }
      refreshDesktopPorts(true);
    });

    const [settings, appInfo] = await Promise.all([
      desktop.getInitialSettings().catch(()=>({})),
      desktop.getAppInfo().catch(()=>null),
    ]);
    if(appInfo?.version){
      const ls=$('#lib-status');
      if(ls) ls.textContent=`GD6 Flasher Desktop v${appInfo.version} · esptool-js v0.5.7`;
    }
    desktopFirmwareDir = settings?.firmwareDir || '';
    renderLocalDirBar();
    await refreshDesktopPorts(true, { preferredPort: settings?.lastPortName || '' });
    await refreshFileList(true);
    return;
  }

  // fetch available images from backend
  refreshFileList();
  // re-sync when returning from the management console
  window.addEventListener('focus', ()=>{ if(!busy) refreshFileList(true); });
}
function emptyState(kind){
  const d=el('div','empty-state');
  if(kind==='log') d.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.6"><path d="m7 8 4 4-4 4M13 16h4"/><rect x="2" y="3" width="20" height="18" rx="2"/></svg><span>'+t('log_empty')+'</span>';
  return d;
}
function flashIcon(sel){ const e=$(sel); e.style.color='var(--accent-ink)'; setTimeout(()=>e.style.color='',600); }

init();
