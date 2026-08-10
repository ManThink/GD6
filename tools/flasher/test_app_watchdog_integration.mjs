import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';

const app = await readFile(new URL('./app.js', import.meta.url), 'utf8');
const html = await readFile(new URL('./index.html', import.meta.url), 'utf8');

function sourceSection(startMarker, endMarker) {
  const start = app.indexOf(startMarker);
  const end = app.indexOf(endMarker, start);

  assert.notEqual(start, -1, `源码必须包含 ${startMarker}`);
  assert.notEqual(end, -1, `源码必须包含 ${endMarker}`);
  assert.ok(start < end, `${startMarker} 必须位于 ${endMarker} 之前`);
  return app.slice(start, end);
}

function dictionarySection(language) {
  const start = app.indexOf(`  ${language}: {`);
  const end = language === 'zh'
    ? app.indexOf('\n  },', start)
    : app.indexOf('\n  }', start);

  assert.notEqual(start, -1, `${language} 文案字典必须存在`);
  assert.notEqual(end, -1, `${language} 文案字典必须完整结束`);
  return app.slice(start, end);
}

function deferred() {
  let resolve;
  let reject;
  const promise = new Promise((resolvePromise, rejectPromise) => {
    resolve = resolvePromise;
    reject = rejectPromise;
  });
  return { promise, resolve, reject };
}

function nextTurn() {
  return new Promise(resolve => setImmediate(resolve));
}

function createOperationHarness({ loader, plan, reset, tryFlashSize }) {
  const coordination = sourceSection(
    '// ---------- operation coordination ----------',
    '// ---------- helpers ----------',
  );
  const identify = sourceSection(
    'async function identify(){',
    'async function tryFlashSize(',
  );
  const doFlash = sourceSection(
    'async function doFlash(){',
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );
  const doStop = sourceSection(
    'async function doStop(){',
    '// ---------- busy state ----------',
  );
  const events = [];
  const logs = [];
  const statuses = [];
  const busyChanges = [];
  const transport = {
    async disconnect() {
      events.push('disconnect');
    },
  };
  const elements = new Map([
    ['#baud', { value: '115200' }],
    ['#opt-watchdog-feed', { checked: true }],
    ['#opt-erase', { checked: false }],
    ['#flash-size', { value: 'keep' }],
    ['#opt-compress', { checked: true }],
    ['#opt-write-gw', { checked: false }],
    ['#chip-sub', { textContent: '' }],
  ]);
  const runtime = {
    loader,
    plan,
    transport,
    reset,
    events,
    logs,
    statuses,
    busyChanges,
    tryFlashSize,
    element(selector) {
      return elements.get(selector) ?? { checked: false, value: '', textContent: '' };
    },
  };
  const createHarness = new Function('runtime', `
    const $=selector=>runtime.element(selector);
    const t=key=>key;
    const logLine=(message, level)=>runtime.logs.push({message, level});
    const setStatus=status=>runtime.statuses.push(status);
    let busy=false;
    const setBusy=value=>{ busy=value; runtime.busyChanges.push(value); };
    let abortFlag=false;
    let activeOperation=null;
    let activeTransport=null;
    let activeFlashLoader=null;
    let chipReady=true;
    let portRef={};
    let flashList=[];
    const ESPLoader=function(){ return runtime.loader; };
    const Transport=function(){ return runtime.transport; };
    const createTpl5010Loader=()=>runtime.loader;
    const createLoaderOptions=options=>options;
    const createHardReset=()=>({reset:runtime.reset});
    const createFlashPlan=()=>runtime.plan;
    const flashMode='full';
    const fullState={file:null};
    const FULL_IMAGE_SIZE=8*1024*1024;
    const ROWS=[];
    const rowState=new Map();
    const lang='zh';
    const espTerminal={};
    const chip={name:'', desc:'', flash:''};
    const parseAddr=value=>Number(value);
    const fmtBytes=value=>String(value);
    const u8bin=value=>value;
    const resetChipCells=()=>{};
    const syncWatchdogFeedUi=()=>{};
    const chipSupportsWatchdogFeed=()=>true;
    const adjustBootloaderOffset=()=>{};
    const tryFlashSize=async loaderInstance=>{
      if(runtime.tryFlashSize) await runtime.tryFlashSize(loaderInstance);
    };
    const updateFlashBtn=()=>{};
    const showProgress=()=>{};
    const setProgress=()=>{};
    const indet=()=>{};
    const markRowBar=()=>{};
    const clearRowBars=()=>{};
    const onFlashProgress=()=>{};
    const writeGatewayIdAfterFlash=async()=>{};
    const setTimeout=()=>{};
    ${coordination}
    ${identify}
    ${doFlash}
    ${doStop}
    return {
      identify,
      doFlash,
      doStop,
      state:()=>({
        busy,
        abortFlag,
        activeOperation,
        activeTransport,
        activeFlashLoader,
        chipReady,
      }),
    };
  `);
  return {
    ...createHarness(runtime),
    events,
    logs,
    statuses,
    busyChanges,
    transport,
  };
}

test('看门狗喂狗选项默认启用且不带持久化字段', () => {
  const option = html.match(/<input\s+type="checkbox"\s+id="opt-watchdog-feed"\s+checked\s*>/);

  assert.ok(option, '应提供默认勾选的看门狗喂狗选项');
  assert.doesNotMatch(option[0], /\b(?:name|data-[\w-]+)=/, '选项不应带持久化字段');
});

test('中英文看门狗文案完整存在', () => {
  for (const key of [
    'o_watchdog_feed',
    'msg_watchdog_unsupported',
    'msg_watchdog_init_fail',
    'msg_power_cycle_required',
  ]) {
    assert.match(dictionarySection('zh'), new RegExp(`\\b${key}\\s*:`));
    assert.match(dictionarySection('en'), new RegExp(`\\b${key}\\s*:`));
  }
  assert.match(app, /o_watchdog_feed\s*:\s*['"]Feed GD6 external watchdog['"]/);
});

test('普通识别路径保持直接构造 ESPLoader', () => {
  const identifyStart = app.indexOf('async function identify(){');
  const identifyEnd = app.indexOf('async function tryFlashSize(', identifyStart);
  const identify = app.slice(identifyStart, identifyEnd);

  assert.notEqual(identifyStart, -1, 'identify 函数必须存在');
  assert.match(identify, /new\s+ESPLoader\s*\(/);
});

test('识别、断开和忙碌状态都会同步看门狗选项 UI', () => {
  assert.match(app, /function chipSupportsWatchdogFeed\(\)\s*\{[\s\S]*?ESP32-S3/i);
  assert.match(app, /function syncWatchdogFeedUi\(\)\s*\{[\s\S]*?option\.disabled\s*=\s*busy\s*\|\|\s*\(chipReady\s*&&\s*!chipSupportsWatchdogFeed\(\)\)/);

  const identifyStart = app.indexOf('async function identify(){');
  const identifyEnd = app.indexOf('async function tryFlashSize(', identifyStart);
  const identify = app.slice(identifyStart, identifyEnd);
  assert.match(identify, /chip\.name\s*=\s*[\s\S]*?chipReady\s*=\s*true;\s*syncWatchdogFeedUi\(\);/);
  assert.match(identify, /!chipSupportsWatchdogFeed\(\)[\s\S]*?logLine\(t\('msg_watchdog_unsupported'\)/);

  const disconnectStart = app.indexOf('async function doDisconnect(){');
  const disconnectEnd = app.indexOf('// ---------- flashing ----------', disconnectStart);
  const disconnect = app.slice(disconnectStart, disconnectEnd);
  assert.match(disconnect, /chipReady\s*=\s*false;[\s\S]*?syncWatchdogFeedUi\(\);/);

  const busyStart = app.indexOf('function setBusy(b){');
  const busyEnd = app.indexOf('// ---------- serial monitor ----------', busyStart);
  const busyState = app.slice(busyStart, busyEnd);
  assert.match(busyState, /busy\s*=\s*b;[\s\S]*?syncWatchdogFeedUi\(\);/);
});

test('识别和烧录开始时都会创建隔离的操作上下文', () => {
  assert.ok(
    /let abortFlag=false;\s*let activeOperation=null;/.test(app),
    '必须保存当前活动操作上下文',
  );

  const identify = sourceSection(
    'async function identify(){',
    'async function tryFlashSize(',
  );
  const doFlash = sourceSection(
    'async function doFlash(){',
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );

  for (const [name, section, operationMarker] of [
    ['识别', identify, 'resetChipCells()'],
    ['烧录', doFlash, 'showProgress(true)'],
  ]) {
    const contextIndex = section.indexOf('const operation=createOperationContext();');
    const activeIndex = section.indexOf('activeOperation=operation;', contextIndex);
    const abortIndex = section.indexOf('abortFlag=false;');
    const operationIndex = section.indexOf(operationMarker, abortIndex);

    assert.notEqual(contextIndex, -1, `${name}开始时必须创建操作上下文`);
    assert.notEqual(activeIndex, -1, `${name}开始时必须保存活动操作上下文`);
    assert.notEqual(abortIndex, -1, `${name}开始时必须归零 abortFlag`);
    assert.notEqual(operationIndex, -1, `${name}操作标记必须存在`);
    assert.ok(contextIndex < activeIndex, `${name}必须先创建再激活操作上下文`);
    assert.ok(activeIndex < abortIndex, `${name}激活新上下文后必须归零 abortFlag`);
    assert.ok(abortIndex < operationIndex, `${name}执行前必须完成操作状态初始化`);
  }
});

test('烧录在 loader 初始化后才擦写，并在硬复位前停止喂狗', () => {
  assert.match(
    app,
    /import\s+\{\s*createTpl5010Loader\s*\}\s+from\s+['"]\.\/tpl5010-feed\.mjs['"];/,
  );

  const doFlash = sourceSection(
    'async function doFlash(){',
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );
  const feedSnapshotIndex = doFlash.indexOf(
    "const feedEnabled = $('#opt-watchdog-feed')?.checked === true",
  );
  const loaderIndex = doFlash.indexOf('createTpl5010Loader(');
  const activeLoaderIndex = doFlash.indexOf('activeFlashLoader = loader');
  const mainIndex = doFlash.indexOf('await loader.main()');
  const eraseIndex = doFlash.indexOf('await loader.eraseFlash()');
  const writeIndex = doFlash.indexOf('await loader.writeFlash(opts)');
  const stopIndex = doFlash.indexOf('await loader.stopTpl5010Feed()');
  const resetIndex = doFlash.indexOf("await loader.after('hard_reset')");
  const successIndex = doFlash.indexOf("logLine(t('msg_flash_done'),'ok')");
  const gatewayIdIndex = doFlash.indexOf('await writeGatewayIdAfterFlash()');

  for (const [name, index] of [
    ['喂狗选项快照', feedSnapshotIndex],
    ['喂狗 loader', loaderIndex],
    ['活动 loader', activeLoaderIndex],
    ['loader.main', mainIndex],
    ['eraseFlash', eraseIndex],
    ['writeFlash', writeIndex],
    ['停止喂狗', stopIndex],
    ['hard reset', resetIndex],
    ['成功日志', successIndex],
    ['GatewayID', gatewayIdIndex],
  ]) {
    assert.notEqual(index, -1, `doFlash 必须包含${name}`);
  }

  assert.ok(feedSnapshotIndex < loaderIndex, '必须先快照复选框状态再创建 loader');
  assert.ok(loaderIndex < activeLoaderIndex, '创建 loader 后必须保存活动实例');
  assert.ok(activeLoaderIndex < mainIndex, '必须先保存活动实例再初始化 loader');
  assert.ok(mainIndex < eraseIndex, 'loader 初始化完成前不得擦除 Flash');
  assert.ok(eraseIndex < writeIndex, '可选整片擦除必须位于写入之前');
  assert.ok(mainIndex < writeIndex, 'loader 初始化完成前不得写入 Flash');
  assert.ok(writeIndex < stopIndex, '写入完成后必须先停止喂狗');
  assert.ok(stopIndex < resetIndex, '停止喂狗后才能执行 hard reset');
  assert.ok(resetIndex < successIndex, 'hard reset 完成后才能记录成功');
  assert.ok(successIndex < gatewayIdIndex, '成功日志必须位于可选 GatewayID 写入之前');
});

test('正常停止喂狗失败只记录 warning 并继续 hard reset', () => {
  const doFlash = sourceSection(
    'async function doFlash(){',
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );
  const stopIndex = doFlash.indexOf('await loader.stopTpl5010Feed()');
  const resetIndex = doFlash.indexOf("await loader.after('hard_reset')", stopIndex);
  const normalStopSource = doFlash.slice(stopIndex, resetIndex);

  assert.match(
    normalStopSource,
    /await loader\.stopTpl5010Feed\(\);\s*\}catch\(stopError\)\{[\s\S]*?logLine\([\s\S]*?['"]warn['"]\)/,
  );
  assert.ok(stopIndex < resetIndex, '停止喂狗失败不得阻止 hard reset');
});

test('非中止烧录失败依次尽力停止喂狗、硬复位并断开连接', () => {
  const doFlash = sourceSection(
    'async function doFlash(){',
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );
  const loaderIndex = doFlash.indexOf('createTpl5010Loader(');
  const catchIndex = doFlash.indexOf('}catch(err){', loaderIndex);
  const finallyIndex = doFlash.indexOf('}finally{', catchIndex);
  const catchSource = doFlash.slice(catchIndex, finallyIndex);
  const finallySource = doFlash.slice(finallyIndex);

  assert.match(catchSource, /err\?\.code\s*===\s*['"]TPL5010_FEED_INIT_FAILED['"]/);
  assert.match(catchSource, /logLine\(t\(['"]msg_watchdog_init_fail['"]\)[\s\S]*?['"]err['"]\)/);
  assert.match(catchSource, /loader\?\.tpl5010FeedAttempted\s*&&\s*!userAborted/);

  const stopIndex = catchSource.indexOf('await loader.stopTpl5010Feed()');
  const stopWarningIndex = catchSource.indexOf("'warn'", stopIndex);
  const resetIndex = catchSource.indexOf('await createHardReset(transport).reset()');
  const powerCycleIndex = catchSource.indexOf("t('msg_power_cycle_required')", resetIndex);

  assert.notEqual(stopIndex, -1, '失败恢复必须尝试停止喂狗');
  assert.notEqual(stopWarningIndex, -1, '停止喂狗失败必须只记录 warning');
  assert.notEqual(resetIndex, -1, '停止喂狗失败后仍必须尝试 PlatformIO hard reset');
  assert.notEqual(powerCycleIndex, -1, 'hard reset 失败必须提示断电重启');
  assert.ok(stopIndex < stopWarningIndex, '停止失败后才记录 warning');
  assert.ok(stopWarningIndex < resetIndex, '停止失败的 warning 不得阻止 hard reset');
  assert.ok(resetIndex < powerCycleIndex, 'hard reset 失败后才提示断电重启');
  const waitAbortIndex = finallySource.indexOf('await waitForAbortReset(operation)');
  const identityGuardIndex = finallySource.indexOf('if(activeOperation===operation){', waitAbortIndex);
  const transportSnapshotIndex = finallySource.indexOf('const finalTransport=activeTransport;', identityGuardIndex);
  const transportReleaseIndex = finallySource.indexOf('activeTransport=null;', transportSnapshotIndex);
  const loaderReleaseIndex = finallySource.indexOf('activeFlashLoader=null;', transportReleaseIndex);
  const disconnectIndex = finallySource.indexOf('await finalTransport?.disconnect()', loaderReleaseIndex);
  const busyReleaseIndex = finallySource.indexOf('setBusy(false)', disconnectIndex);

  for (const [name, index] of [
    ['等待中止复位', waitAbortIndex],
    ['操作身份门控', identityGuardIndex],
    ['transport 快照', transportSnapshotIndex],
    ['transport 所有权释放', transportReleaseIndex],
    ['loader 所有权释放', loaderReleaseIndex],
    ['transport 断开', disconnectIndex],
    ['busy 释放', busyReleaseIndex],
  ]) {
    assert.notEqual(index, -1, `finally 必须包含${name}`);
  }
  assert.ok(waitAbortIndex < identityGuardIndex, 'finally 必须等待 reset settle 后再清理当前操作');
  assert.ok(identityGuardIndex < transportSnapshotIndex, '只有所属操作仍活动时才能认领 transport');
  assert.ok(transportSnapshotIndex < transportReleaseIndex, '必须先保存 transport 再清空全局引用');
  assert.ok(transportReleaseIndex < disconnectIndex, '全局所有权移交后才能 await disconnect');
  assert.ok(disconnectIndex < busyReleaseIndex, 'disconnect 结束后才能释放 busy');
});

test('中止时先尝试 PlatformIO hard reset，再断开保存的 transport', () => {
  const coordination = sourceSection(
    '// ---------- operation coordination ----------',
    '// ---------- helpers ----------',
  );
  const doStop = sourceSection(
    'async function doStop(){',
    '// ---------- busy state ----------',
  );
  const abortIndex = doStop.indexOf('abortFlag=true;');
  const transportIndex = doStop.indexOf('const transport=activeTransport;', abortIndex);
  const operationIndex = doStop.indexOf('const operation=activeOperation;', transportIndex);
  const abortedIndex = doStop.indexOf('operation.aborted=true;', operationIndex);
  const releaseIndex = doStop.indexOf('activeTransport=null;', abortedIndex);
  const startResetIndex = doStop.indexOf('startAbortReset(', releaseIndex);
  const waitResetIndex = doStop.indexOf('await waitForAbortReset(operation)', startResetIndex);
  const powerCycleIndex = doStop.indexOf("t('msg_power_cycle_required')", waitResetIndex);
  const resetIndex = coordination.indexOf('await resetTransport(transport)');
  const succeededIndex = coordination.indexOf('operation.abortResetSucceeded=true;', resetIndex);
  const resetCatchIndex = coordination.indexOf('}catch(error){', succeededIndex);
  const disconnectIndex = coordination.indexOf('await transport.disconnect()', resetCatchIndex);

  for (const [name, index] of [
    ['中止标记', abortIndex],
    ['transport 局部快照', transportIndex],
    ['活动操作快照', operationIndex],
    ['操作中止状态', abortedIndex],
    ['活动 transport 所有权移交', releaseIndex],
    ['单一 reset Promise', startResetIndex],
    ['等待 reset Promise', waitResetIndex],
    ['PlatformIO hard reset', resetIndex],
    ['复位成功标记', succeededIndex],
    ['复位失败处理', resetCatchIndex],
    ['断电提示', powerCycleIndex],
    ['transport 断开', disconnectIndex],
  ]) {
    assert.notEqual(index, -1, `doStop 必须包含${name}`);
  }

  assert.ok(abortIndex < transportIndex, '必须先设置 abortFlag，再保存当前 transport');
  assert.ok(transportIndex < operationIndex, 'transport 快照后必须保存所属操作');
  assert.ok(operationIndex < abortedIndex, '必须在所属操作上记录中止');
  assert.ok(abortedIndex < releaseIndex, '记录中止后必须同步认领活动 transport');
  assert.ok(releaseIndex < startResetIndex, '认领 transport 后才能创建单一 reset Promise');
  assert.ok(startResetIndex < waitResetIndex, '创建 reset Promise 后必须等待其最终结果');
  assert.ok(resetIndex < succeededIndex, 'hard reset 完成后才记录成功');
  assert.ok(succeededIndex < resetCatchIndex, '复位成功标记必须位于 reset try 内');
  assert.ok(resetCatchIndex < disconnectIndex, '无论 reset 成败都必须进入 disconnect');
  assert.ok(waitResetIndex < powerCycleIndex, '等待 reset 最终结果后才能提示断电重启');
});

test('烧录 catch 优先识别中止，并以操作级状态阻止重复 hard reset', () => {
  const doFlash = sourceSection(
    'async function doFlash(){',
    '// ---------- post-flash GatewayID via debug CLI ----------',
  );
  const loaderIndex = doFlash.indexOf('createTpl5010Loader(');
  const catchIndex = doFlash.indexOf('}catch(err){', loaderIndex);
  const finallyIndex = doFlash.indexOf('}finally{', catchIndex);
  const catchSource = doFlash.slice(catchIndex, finallyIndex);
  const abortFlagIndex = catchSource.indexOf("operation.aborted || (activeOperation===operation && abortFlag) || msg==='__abort__'");
  const abortedBranchIndex = catchSource.indexOf('if(userAborted){', abortFlagIndex);
  const awaitResetIndex = catchSource.indexOf('await waitForAbortReset(operation)', abortedBranchIndex);
  const abortedLogIndex = catchSource.indexOf("logLine(t('msg_aborted'),'warn')", awaitResetIndex);
  const abortResetFailedIndex = catchSource.indexOf('if(!abortReset.succeeded){', abortedLogIndex);
  const abortPowerCycleIndex = catchSource.indexOf(
    "logLine(t('msg_power_cycle_required'),'warn')",
    abortResetFailedIndex,
  );
  const initFailureIndex = catchSource.indexOf("err?.code === 'TPL5010_FEED_INIT_FAILED'");
  const flashFailureIndex = catchSource.indexOf("logLine('Flash failed: '+msg,'err')");
  const resetGuardIndex = catchSource.indexOf(
    'if(loader?.tpl5010FeedAttempted && !userAborted){',
  );
  const stopIndex = catchSource.indexOf('await loader.stopTpl5010Feed()', resetGuardIndex);
  const resetPromiseRecheckIndex = catchSource.indexOf(
    'if(!operation.abortResetPromise){',
    stopIndex,
  );
  const startResetIndex = catchSource.indexOf(
    'startAbortReset(operation, transport, async()=>{',
    resetPromiseRecheckIndex,
  );
  const resetIndex = catchSource.indexOf(
    'await createHardReset(transport).reset()',
    startResetIndex,
  );

  for (const [name, index] of [
    ['abortFlag 优先判定', abortFlagIndex],
    ['中止分支', abortedBranchIndex],
    ['等待中止复位', awaitResetIndex],
    ['已中止日志', abortedLogIndex],
    ['中止复位失败判断', abortResetFailedIndex],
    ['断电提示', abortPowerCycleIndex],
    ['喂狗初始化失败分支', initFailureIndex],
    ['普通烧录失败分支', flashFailureIndex],
    ['普通失败恢复分支', resetGuardIndex],
    ['停止喂狗', stopIndex],
    ['reset Promise 二次检查', resetPromiseRecheckIndex],
    ['一次性 reset 登记', startResetIndex],
    ['失败恢复 hard reset', resetIndex],
  ]) {
    assert.notEqual(index, -1, `doFlash catch 必须包含${name}`);
  }

  assert.ok(abortedBranchIndex < initFailureIndex, 'abortFlag 必须优先于 transport 或喂狗错误分类');
  assert.ok(initFailureIndex < flashFailureIndex, '普通 Flash failed 只能位于中止与已知错误之后');
  assert.ok(awaitResetIndex < abortedLogIndex, '必须等待 reset settle 后才记录最终中止结果');
  assert.ok(abortedLogIndex < abortResetFailedIndex, '记录已中止后才检查复位结果');
  assert.ok(abortResetFailedIndex < abortPowerCycleIndex, '中止复位未成功时必须再次提示断电重启');
  assert.ok(stopIndex < resetPromiseRecheckIndex, '停止喂狗返回后必须重新检查 reset Promise');
  assert.ok(resetPromiseRecheckIndex < startResetIndex, '仅在没有 Promise 时登记失败恢复 reset');
  assert.ok(startResetIndex < resetIndex, '调用底层 hard reset 前必须先登记 operation Promise');
});

test('erase 或 write 因中止失败时，会等待同一 reset Promise 再断开和释放 busy', async t => {
  for (const stage of ['erase', 'write']) {
    await t.test(stage, async () => {
      const stageEntered = deferred();
      const stageGate = deferred();
      const resetGate = deferred();
      let resetCalls = 0;
      const loader = {
        chip: { CHIP_NAME: 'ESP32-S3' },
        tpl5010FeedAttempted: true,
        async main() {},
        eraseFlash() {
          if (stage !== 'erase') return Promise.resolve();
          stageEntered.resolve();
          return stageGate.promise;
        },
        writeFlash() {
          if (stage !== 'write') return Promise.resolve();
          stageEntered.resolve();
          return stageGate.promise;
        },
        async stopTpl5010Feed() {},
        async after() {},
      };
      const harness = createOperationHarness({
        loader,
        plan: {
          entries: [{ id: 'app', addrStr: '0x20000', name: 'firmware.bin', size: 1, data: new Uint8Array([1]), address: 0x20000 }],
          eraseAll: stage === 'erase',
          flashSize: 'keep',
        },
        reset() {
          resetCalls += 1;
          return resetGate.promise;
        },
      });

      const flashPromise = harness.doFlash();
      await stageEntered.promise;
      const stopPromise = harness.doStop();
      assert.equal(resetCalls, 1, 'doStop 必须同步创建唯一 reset Promise');

      stageGate.reject(new Error(`${stage} transport closed`));
      await nextTurn();

      const pendingMessages = harness.logs.map(entry => entry.message);
      assert.equal(harness.state().busy, true, 'reset pending 时不得释放 busy');
      assert.deepEqual(harness.events, [], 'reset pending 时不得 disconnect');
      assert.equal(pendingMessages.includes('msg_aborted'), false, 'reset pending 时不得读取并记录最终中止结果');
      assert.equal(
        pendingMessages.some(message => message.startsWith('msg_power_cycle_required')),
        false,
        'reset pending 时不得误判 reset 失败',
      );

      resetGate.reject(new Error('reset failed'));
      await Promise.all([flashPromise, stopPromise]);

      const settledMessages = harness.logs.map(entry => entry.message);
      assert.equal(harness.events.filter(event => event === 'disconnect').length, 1, 'reset settle 后只断开一次');
      assert.equal(harness.state().busy, false, 'reset 与 disconnect 都结束后才能释放 busy');
      assert.equal(settledMessages.includes('msg_aborted'), true, 'transport 异常必须记录为已中止');
      assert.equal(settledMessages.some(message => message.startsWith('Flash failed:')), false);
      assert.equal(
        settledMessages.filter(message => message.startsWith('msg_power_cycle_required')).length,
        2,
        'reset 失败后 doStop 和烧录 catch 应各提示一次断电重启',
      );
    });
  }
});

test('identify 中止会等待 reset，抑制 Connect failed 且不进入成功路径', async () => {
  const mainEntered = deferred();
  const mainGate = deferred();
  const resetGate = deferred();
  let flashSizeCalls = 0;
  const loader = {
    chip: { CHIP_NAME: 'ESP32-S3' },
    main() {
      mainEntered.resolve();
      return mainGate.promise;
    },
  };
  const harness = createOperationHarness({
    loader,
    plan: { entries: [], eraseAll: false, flashSize: 'keep' },
    reset: () => resetGate.promise,
    tryFlashSize: async () => {
      flashSizeCalls += 1;
    },
  });

  const identifyPromise = harness.identify();
  await mainEntered.promise;
  const stopPromise = harness.doStop();
  mainGate.resolve('ESP32-S3');
  await nextTurn();

  assert.equal(harness.state().busy, true, 'identify 必须在 reset pending 时保持 busy');
  assert.deepEqual(harness.events, [], 'identify finally 不得抢先 disconnect');
  assert.equal(harness.logs.some(entry => entry.message === 'msg_aborted'), false);
  assert.equal(harness.logs.some(entry => entry.message.startsWith('Connect failed:')), false);
  assert.equal(flashSizeCalls, 0, 'loader.main 后识别到中止时不得继续读取 Flash 大小');

  resetGate.resolve();
  await Promise.all([identifyPromise, stopPromise]);

  assert.equal(harness.events.filter(event => event === 'disconnect').length, 1);
  assert.equal(harness.state().busy, false);
  assert.equal(harness.state().chipReady, false);
  assert.equal(harness.logs.some(entry => entry.message === 'msg_aborted'), true);
  assert.equal(harness.logs.some(entry => entry.message.startsWith('Connect failed:')), false);
  assert.equal(harness.logs.some(entry => entry.message.includes('ready')), false);
});

test('连续操作使用独立上下文，旧 reset 未 settle 前不能启动新 identify', async () => {
  const firstMainEntered = deferred();
  const firstMainGate = deferred();
  const firstResetGate = deferred();
  let mainCalls = 0;
  const loader = {
    chip: { CHIP_NAME: 'ESP32-S3' },
    main() {
      mainCalls += 1;
      if (mainCalls === 1) {
        firstMainEntered.resolve();
        return firstMainGate.promise;
      }
      return Promise.resolve('ESP32-S3');
    },
  };
  const harness = createOperationHarness({
    loader,
    plan: { entries: [], eraseAll: false, flashSize: 'keep' },
    reset: () => firstResetGate.promise,
  });

  const firstIdentify = harness.identify();
  await firstMainEntered.promise;
  const stopPromise = harness.doStop();
  firstMainGate.resolve('ESP32-S3');
  await nextTurn();

  await harness.identify();
  assert.equal(mainCalls, 1, '旧 reset pending 时 busy 必须阻止下一次 identify');

  firstResetGate.reject(new Error('first reset failed'));
  await Promise.all([firstIdentify, stopPromise]);
  const warningCount = harness.logs.filter(
    entry => entry.message.startsWith('msg_power_cycle_required'),
  ).length;

  await harness.identify();

  assert.equal(mainCalls, 2, '旧操作完全 settle 后才能开始新的 identify');
  assert.equal(harness.state().busy, false);
  assert.equal(harness.state().abortFlag, false, '新操作不得继承旧操作的中止标记');
  assert.equal(harness.state().activeOperation, null, '新操作完成后不得残留旧上下文');
  assert.equal(
    harness.logs.filter(entry => entry.message.startsWith('msg_power_cycle_required')).length,
    warningCount,
    '旧 reset 失败不得污染后续操作',
  );
  assert.equal(harness.logs.filter(entry => entry.message.includes('ready')).length, 1);
});

test('普通失败恢复等待 stopTpl5010Feed 时中止，只复用一次 reset 和 disconnect', async () => {
  const stopEntered = deferred();
  const stopGate = deferred();
  const resetGate = deferred();
  let resetCalls = 0;
  const loader = {
    chip: { CHIP_NAME: 'ESP32-S3' },
    tpl5010FeedAttempted: true,
    async main() {},
    async eraseFlash() {},
    async writeFlash() {
      throw new Error('write failed');
    },
    stopTpl5010Feed() {
      stopEntered.resolve();
      return stopGate.promise;
    },
    async after() {},
  };
  const harness = createOperationHarness({
    loader,
    plan: {
      entries: [{ id: 'app', addrStr: '0x20000', name: 'firmware.bin', size: 1, data: new Uint8Array([1]), address: 0x20000 }],
      eraseAll: false,
      flashSize: 'keep',
    },
    reset() {
      resetCalls += 1;
      return resetGate.promise;
    },
  });

  const flashPromise = harness.doFlash();
  await stopEntered.promise;
  const stopPromise = harness.doStop();
  assert.equal(resetCalls, 1, 'doStop 应登记并启动第一次 reset');

  stopGate.resolve();
  await nextTurn();

  assert.equal(resetCalls, 1, '失败恢复在 await 后必须复查并复用 doStop 的 reset Promise');
  assert.deepEqual(harness.events, [], 'reset pending 时不得提前 disconnect');

  resetGate.resolve();
  await Promise.all([flashPromise, stopPromise]);

  assert.equal(resetCalls, 1, '同一 operation 只能调用一次底层 reset');
  assert.equal(harness.events.filter(event => event === 'disconnect').length, 1);
});

test('成功 hard_reset 已 pending 时中止，不启动第二次 reset', async () => {
  const resetEntered = deferred();
  const resetGate = deferred();
  let resetCalls = 0;
  const loader = {
    chip: { CHIP_NAME: 'ESP32-S3' },
    tpl5010FeedAttempted: true,
    async main() {},
    async eraseFlash() {},
    async writeFlash() {},
    async stopTpl5010Feed() {},
    after(mode) {
      assert.equal(mode, 'hard_reset');
      resetCalls += 1;
      resetEntered.resolve();
      return resetGate.promise;
    },
  };
  const harness = createOperationHarness({
    loader,
    plan: {
      entries: [{ id: 'app', addrStr: '0x20000', name: 'firmware.bin', size: 1, data: new Uint8Array([1]), address: 0x20000 }],
      eraseAll: false,
      flashSize: 'keep',
    },
    reset() {
      resetCalls += 1;
      return resetGate.promise;
    },
  });

  const flashPromise = harness.doFlash();
  await resetEntered.promise;
  const stopPromise = harness.doStop();
  await nextTurn();

  assert.equal(resetCalls, 1, '成功 reset 调用前必须已登记 Promise，doStop 只能等待');
  assert.deepEqual(harness.events, [], '成功 reset pending 时不得提前 disconnect');

  resetGate.resolve();
  await Promise.all([flashPromise, stopPromise]);

  const messages = harness.logs.map(entry => entry.message);
  assert.equal(resetCalls, 1, '成功与中止路径必须共享同一次底层 reset');
  assert.equal(harness.events.filter(event => event === 'disconnect').length, 1);
  assert.equal(messages.includes('msg_aborted'), true);
  assert.equal(messages.includes('msg_flash_done'), false, '中止后不得记录烧录成功');
});
