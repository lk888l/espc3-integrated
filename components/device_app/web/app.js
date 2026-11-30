'use strict';
const $ = id => document.getElementById(id);
const styles = ['灵动双眼', '像素猫', '月兔', '糯米史莱姆', '自定义'];
const actions = {idle:'待机', blink:'眨眼', happy:'开心', eat:'进食', sleep:'睡觉',
                 surprised:'惊讶', sad:'难过', dance:'跳舞'};
const errors = {invalid_code:'配对码已失效或输入有误，请在设备上按 Up 重新配对。',
    sessions_full:'配对已满，可先退出一个客户端，或在设备 Network 页面按 Down 撤销全部配对。',
    pair_required:'会话已结束，请重新配对。', pet_inactive:'请先选择桌宠造型。',
    style_unavailable:'设备没有安装自定义动画。', invalid_wifi:'请检查 SSID 和密码的字节长度。',
    wifi_busy:'设备正在配网，请等待当前连接结果。', ui_busy:'设备正忙，请稍后操作。',
    ui_timeout:'设备尚未确认，请查看状态后再操作。', no_saved_wifi:'设备还没有配置局域网。'};
const provision = {idle:'', trying:'正在试连…', saved:'新网络已保存', failed:'试连失败，已恢复原配置',
                   storage_error:'保存失败，已恢复原配置'};
let token = '', state = null, busy = false, revision = 0, offline = false;
try { token = sessionStorage.getItem('c3-session') || ''; } catch {}
function remember(value) {
    token = value;
    revision++;
    try { if (value) sessionStorage.setItem('c3-session', value); else sessionStorage.removeItem('c3-session'); } catch {}
}
function say(message) { $('feedback').textContent = message; }
function showPairing() {
    state = null;
    $('screen').hidden = true;
    $('connected').hidden = true;
    $('pairing').hidden = false;
}
async function request(path, method = 'GET', data, binary = false) {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 5000);
    const headers = {};
    const sentToken = token;
    if (sentToken) headers.Authorization = 'Bearer ' + sentToken;
    if (data !== undefined) headers['Content-Type'] = 'application/json';
    try {
        const response = await fetch('/api/v1/' + path, {
            method, headers, body: JSON.stringify(data), cache: 'no-store', signal: controller.signal
        });
        if (!response.ok) {
            const reason = (await response.json()).error;
            if (reason === 'pair_required' && token === sentToken) { remember(''); showPairing(); }
            const error = new Error(errors[reason] || '设备请求失败 (' + response.status + ')');
            error.reason = reason;
            throw error;
        }
        return await (binary ? response.arrayBuffer() : response.json());
    } finally { clearTimeout(timeout); }
}
function addButton(group, label, onClick) {
    const button = document.createElement('button');
    button.textContent = label;
    button.onclick = onClick;
    $(group).append(button);
    return button;
}
const styleButtons = styles.map((name, style) =>
    addButton('styles', name, () => mutate('pet', {style})));
const actionButtons = Object.entries(actions).map(([action, name]) =>
    addButton('actions', name, () => mutate('pet', {action})));
function render() {
    if (!state) return;
    const {pet, display, wifi} = state;
    $('pairing').hidden = true;
    $('connected').hidden = false;
    $('identity').textContent = state.id;
    $('petState').textContent = pet.active ? styles[pet.style] + ' · ' + actions[pet.action] : '当前页面 · ' + state.view;
    $('empty').hidden = pet.active && !$('screen').hidden;
    if (!pet.active) { $('screen').hidden = true; $('empty').textContent = '选择造型以打开桌宠'; }
    else $('empty').textContent = '正在读取画面…';
    $('closePet').disabled = busy || !pet.active;
    $('logout').disabled = busy;
    styleButtons.forEach((button, i) => {
        button.disabled = busy || (i === 4 && !pet.custom);
        button.setAttribute('aria-pressed', String(pet.active && pet.style === i));
    });
    actionButtons.forEach((button, i) => {
        button.disabled = busy || !pet.active;
        button.setAttribute('aria-pressed', String(pet.active && Object.keys(actions)[i] === pet.action));
    });
    for (const [key, value] of Object.entries(display)) {
        $(key).selectedIndex = value;
        $(key).disabled = busy;
    }
    $('join').disabled = busy || wifi.provision === 'trying';
    $('reconnect').disabled = $('join').disabled || !wifi.configured;
    $('wifiStatus').textContent = [wifi.connected ? '局域网 ' + wifi.sta_ip : '局域网未连接',
        '热点 ' + wifi.ap_ip, provision[wifi.provision]].filter(Boolean).join(' · ');
}
async function run(work) {
    if (busy) return;
    busy = true; revision++; $('pairSubmit').disabled = true; render();
    try { await work(); } catch (e) {
        say(e.reason ? e.message : '未收到设备确认，请检查网络连接和设备 IP。');
    } finally { busy = false; revision++; $('pairSubmit').disabled = false; render(); }
}
function mutate(path, body) {
    return run(async () => { state = await request(path, 'POST', body); say(''); });
}
$('pairing').onsubmit = event => {
    event.preventDefault();
    run(async () => {
        const result = await request('session', 'POST', {code: $('code').value});
        remember(result.token);
        $('code').value = '';
        state = await request('status'); say('');
    });
};
$('logout').onclick = () => run(async () => {
    await request('session', 'DELETE'); remember(''); showPairing(); say('配对已退出。');
});
$('closePet').onclick = () => mutate('pet', {close:true});
for (const key of ['brightness','motion','header']) {
    $(key).onchange = () => mutate('display', {[key]: $(key).selectedIndex});
}
function join(body) {
    run(async () => {
        await request('wifi', 'POST', body);
        $('password').value = '';
        state.wifi.provision = 'trying';
        say('正在试连。网络切换后可使用设备 Network 页面显示的 IP 重新打开控制台。');
    });
}
$('wifiForm').onsubmit = event => {
    event.preventDefault();
    join({ssid:$('ssid').value, password:$('password').value});
};
$('reconnect').onclick = () => join({reconnect:true});
const context = $('screen').getContext('2d');
const pixels = context.createImageData(128, 64);
function draw(buffer) {
    if (buffer.byteLength !== 1024) return;
    const bytes = new Uint8Array(buffer);
    for (let y = 0; y < 64; y++) {
        for (let x = 0; x < 128; x++) {
            const on = bytes[(y >> 3) * 128 + x] & (1 << (y % 8));
            const p = (y * 128 + x) * 4;
            pixels.data[p] = on ? 213 : 21;
            pixels.data[p + 1] = on ? 239 : 41;
            pixels.data[p + 2] = on ? 142 : 33;
            pixels.data[p + 3] = 255;
        }
    }
    context.putImageData(pixels, 0, 0);
    $('screen').hidden = false;
    $('empty').hidden = true;
}
let lastStatus = 0;
async function poll() {
    const start = revision;
    try {
        if (!busy && !document.hidden && token) {
            if (!state || Date.now() - lastStatus >= 1500) {
                const next = await request('status');
                if (start !== revision) return;
                state = next; lastStatus = Date.now(); render();
                if (offline) { offline = false; say(''); }
            }
            if (state.pet.active) {
                const frame = await request('pet/frame', 'GET', undefined, true);
                if (start === revision) draw(frame);
            }
        }
    } catch (e) {
        if (e.reason === 'frame_unavailable') { lastStatus = 0; $('screen').hidden = true; $('empty').hidden = false; }
        else if (e.reason) say(e.message);
        else {
            offline = true; $('screen').hidden = true; $('empty').hidden = false; $('empty').textContent = '等待设备连接…';
            say('连接中断，正在重新读取设备状态。'); lastStatus = 0;
        }
    } finally { setTimeout(poll, offline ? 1500 : 350); }
}
request('info').then(info => { $('identity').textContent = info.id; }).catch(() => {});
$('pairSubmit').disabled = false;
poll();

// Web Crypto digest is unavailable on a plain HTTP device address in several browsers.
// SHA-256 identifies the transferred file. The ESP verifies its publisher's RSA signature.
function fileSha256(bytes) {
    const k = [0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2];
    const h = new Uint32Array([0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19]);
    const padded = new Uint8Array(Math.ceil((bytes.length + 9) / 64) * 64);
    const view = new DataView(padded.buffer);
    padded.set(bytes); padded[bytes.length] = 128;
    view.setUint32(padded.length - 4, bytes.length * 8);
    const w = new Uint32Array(64);
    const rot = (x, n) => (x >>> n) | (x << (32 - n));
    for (let start = 0; start < padded.length; start += 64) {
        for (let i = 0; i < 16; i++) w[i] = view.getUint32(start + 4 * i);
        for (let i = 16; i < 64; i++) {
            const x = w[i - 15], y = w[i - 2];
            w[i] = w[i - 16] + (rot(x,7) ^ rot(x,18) ^ (x >>> 3)) +
                w[i - 7] + (rot(y,17) ^ rot(y,19) ^ (y >>> 10));
        }
        let [a,b,c,d,e,f,g,t] = h;
        for (let i = 0; i < 64; i++) {
            const t1 = t + (rot(e,6) ^ rot(e,11) ^ rot(e,25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const t2 = (rot(a,2) ^ rot(a,13) ^ rot(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
            t=g; g=f; f=e; e=(d+t1)>>>0; d=c; c=b; b=a; a=(t1+t2)>>>0;
        }
        [a,b,c,d,e,f,g,t].forEach((x,i) => { h[i] += x; });
    }
    return Array.from(h, x => x.toString(16).padStart(8,'0')).join('');
}
let otaImage, otaTaskActive = false, otaCancelRequested = false;
let otaDevice, otaRead;
const otaText = text => { $('otaMessage').textContent = text; };
const otaErrors = {invalid_code:'升级码无效或已过期，请在掌机重新打开升级窗口。',
    open_new_window:'维护窗口已更换，请重新获取升级码。', ota_session_required:'上传会话已失效，请重新打开升级窗口。',
    ota_busy:'掌机正在处理另一个升级任务，请等待完成。', invalid_version:'请选择比运行版本更新的固件。',
    wrong_offset:'传输进度与掌机不一致，请重新上传。', image_metadata:'固件机型或版本与文件信息不一致。',
    image_verification:'固件验签失败，请使用本机发布方签名的完整文件。', sha256_mismatch:'文件校验失败，请重新选择完整固件。'};
async function otaFetch(path, method = 'GET', data, token) {
    const headers = {};
    if (token) headers.Authorization = 'Bearer ' + token;
    let body;
    if (data instanceof Uint8Array) { headers['Content-Type']='application/octet-stream'; body=data; }
    else if (data !== undefined) { headers['Content-Type']='application/json'; body=JSON.stringify(data); }
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 35000);
    try {
        const res = await fetch('/api/v1/ota/' + path, {method,headers,body,signal:controller.signal,cache:'no-store'});
        const result = await res.json();
        if (!res.ok) throw new Error(otaErrors[result.error] || result.error || String(res.status));
        return result;
    } finally { clearTimeout(timeout); }
}
function newerFirmware(candidate, running) {
    const old = running.split('.').map(Number), next = candidate.split('.').map(Number);
    for (let i=0; i<3; i++) if (old[i] !== next[i]) return next[i] > old[i];
    return false;
}
function otaControls() {
    const newer = otaImage && otaDevice && newerFirmware(otaImage.version, otaDevice.running);
    $('otaStart').disabled = otaTaskActive || !newer || otaDevice.busy || !$('otaCode').validity.valid;
    $('otaTarget').textContent = otaImage ? '待安装版本 ' + otaImage.version + ' · ' + otaImage.bytes.length +
        ' 字节' + (otaDevice && !newer ? '；请选择比运行版本更新的固件。' : '') : '';
}
function otaRefresh() {
    if (otaRead) return otaRead;
    const stages = {checking:'正在检查版本',available:'有新版本',up_to_date:'已是最新版本',
        downloading:'正在下载',receiving:'正在传输',verifying:'正在验签',reboot_pending:'等待重启',
        validating:'启动自检中',confirmed:'已通过启动自检',rolled_back:'已回滚',failed:'升级失败',canceled:'已取消'};
    otaRead = otaFetch('status').then(s => {
        otaDevice = s;
        const percent = s.size ? Math.min(100,Math.floor(100*s.received/s.size)) : 0;
        $('otaRunning').textContent = '运行版本 ' + s.running + ' · ' + s.slot;
        $('otaDeviceState').textContent = s.state === 'idle' ? '' : (stages[s.state] || s.state) +
            (s.state === 'receiving' ? ' ' + percent + '%' : '') + (s.error ? ' · ' + s.error : '');
        if (!otaTaskActive) {
            $('otaProgress').hidden = !s.busy || !s.size;
            $('otaProgress').value = percent;
        }
        return s;
    }).catch(error => {
        otaDevice = null;
        $('otaDeviceState').textContent = '无法读取掌机状态，请检查 Wi-Fi 连接。';
        throw error;
    }).finally(() => { otaRead=null; otaControls(); });
    return otaRead;
}
$('otaPanel').ontoggle = () => {
    if ($('otaPanel').open) otaRefresh().catch(() => {});
};
$('otaCode').oninput = otaControls;
setInterval(() => {
    if ($('otaPanel').open && !document.hidden && !otaTaskActive) otaRefresh().catch(() => {});
},4000);
if (location.pathname === '/ota') {
    document.title = 'C3 GameBox · 固件升级';
    $('otaPanel').open = true;
    $('pairing').hidden = true;
    $('otaPanel').scrollIntoView();
}
$('otaFile').onchange = async () => {
    const file = $('otaFile').files[0];
    otaImage = null; $('otaStart').disabled = true; $('otaTarget').textContent = '';
    if (!file) return;
    try {
        if (file.size < 288 || file.size > 0x1f0000) throw new Error('固件大小超出应用槽范围');
        const bytes = new Uint8Array(await file.arrayBuffer());
        const field = start => String.fromCharCode(...bytes.slice(start,start+32)).split('\0')[0];
        const version = field(48);
        if (bytes[0] !== 0xe9 || bytes[12] !== 5 || bytes[13] !== 0 ||
            new DataView(bytes.buffer).getUint32(32,true) !== 0xabcd5432 ||
            field(80) !== 'espc3_integrated' || !/^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$/.test(version) ||
            version.split('.').some(n => Number(n)>0xffffffff))
            throw new Error('请选择 ESP32-C3 GameBox 的应用固件');
        if (file !== $('otaFile').files[0]) return;
        otaImage = {bytes,version,sha256:fileSha256(bytes)};
        otaControls(); otaText('');
    } catch (e) { if (file === $('otaFile').files[0]) otaText(e.message); }
};
$('otaCancel').onclick = () => { otaCancelRequested = true; };
async function awaitBoot(job, version) {
    const end = Date.now() + 90000;
    while (Date.now() < end) {
        await new Promise(done => setTimeout(done, 1500));
        let s;
        try { s = await otaRefresh(); } catch { continue; }
        if (s.job !== job) continue;
        if (s.state === 'confirmed' && s.running === version) return;
        if (['rolled_back','failed','canceled'].includes(s.state))
            throw new Error('设备报告 ' + s.state + '，当前版本 ' + s.running + ' ' + s.error);
    }
    throw new Error('尚未收到首启确认，请重新连接掌机 Wi-Fi 并查看设备升级结果。');
}
$('otaForm').onsubmit = async event => {
    event.preventDefault();
    if ($('otaStart').disabled || !otaImage || otaTaskActive) return;
    const {bytes,version,sha256} = otaImage;
    otaTaskActive = true; otaCancelRequested = false;
    $('otaStart').disabled = $('otaFile').disabled = true; $('otaProgress').hidden = false; $('otaProgress').value = 0;
    let session, job, finishing = false;
    try {
        const current = await otaRefresh();
        if (current.busy) throw new Error('掌机正在处理另一个升级任务，请等待完成。');
        if (!newerFirmware(version,current.running)) throw new Error('请选择比运行版本更新的固件。');
        session = (await otaFetch('session','POST',{code:$('otaCode').value})).token;
        $('otaCode').value = '';
        job = (await otaFetch('begin','POST',{size:bytes.length,version,sha256},session)).job;
        $('otaCancel').disabled = false;
        for (let offset = 0; offset < bytes.length;) {
            if (otaCancelRequested) throw new Error('已请求取消传输');
            const chunk = bytes.subarray(offset,offset+16384);
            const res = await otaFetch('chunk?job='+job+'&offset='+offset,'POST',chunk,session);
            if (res.received !== offset+chunk.length) throw new Error('设备确认的进度有误');
            offset = res.received; $('otaProgress').value = Math.floor(100*offset/bytes.length);
            otaText('正在传输 ' + $('otaProgress').value + '%');
        }
        $('otaCancel').disabled = true; finishing = true;
        otaText('传输完成，等待设备验签、重启和自检…');
        try { await otaFetch('finish?job='+job,'POST',undefined,session); }
        catch (e) { if (e.name !== 'TypeError' && e.name !== 'AbortError') throw e; }
        await awaitBoot(job,version);
        otaText('升级成功，掌机已确认运行 ' + version);
    } catch (e) {
        if (job && !finishing) await otaFetch('cancel?job='+job,'POST',undefined,session).catch(()=>{});
        otaText(e.message);
    } finally {
        otaTaskActive=false; $('otaFile').disabled=false; $('otaCancel').disabled=true;
        otaControls(); otaRefresh().catch(() => {});
    }
};
