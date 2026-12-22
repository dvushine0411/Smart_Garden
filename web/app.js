/* Smart Garden – giao diện đăng nhập & điều khiển qua ThingsBoard REST API + WebSocket.
 * Không cần build, không thư viện ngoài. Khớp hợp đồng MQTT của firmware (src/cloud_protocol.cpp). */
'use strict';

// ======================= Hằng số khớp firmware =======================
const AUTH_KEY = 'sg.auth';
const LAST_KEY = 'sg.last';
const DEV_KEY = 'sg.device';
const RPC_TIMEOUT_MS = 8000;

const CFG_KEYS = [
  { k: 'soil_low', tile: true, label: 'Đất khô dưới mức này thì tưới', unit: '%', min: 0, max: 90, step: 1, def: 40 },
  { k: 'soil_high', tile: true, label: 'Ngừng tưới khi đất đạt', unit: '%', min: 10, max: 100, step: 1, def: 65 },
  { k: 'temp_high', tile: true, label: 'Nhiệt độ được coi là nóng', unit: '°C', min: 15, max: 60, step: 0.5, def: 35 },
  { k: 'gas_threshold', tile: true, label: 'Ngưỡng báo gas (raw)', unit: '', min: 200, max: 4000, step: 10, def: 1800 },
  { k: 'max_pump_run_ms', label: 'Bơm tối đa mỗi lần', unit: 's', ms: true, min: 2000, max: 60000, def: 15000 },
  { k: 'pump_cooldown_ms', label: 'Nghỉ giữa 2 lần bơm', unit: 's', ms: true, min: 1000, max: 60000, def: 10000 },
  { k: 'manual_pump_timeout_ms', label: 'Tự tắt bơm thủ công sau', unit: 's', ms: true, min: 2000, max: 120000, def: 30000 },
  { k: 'gate_auto_close_ms', label: 'Cổng tự đóng sau', unit: 's', ms: true, min: 1000, max: 30000, def: 4000 },
  { k: 'telemetry_interval_ms', label: 'Chu kỳ gửi dữ liệu', unit: 's', ms: true, min: 2000, max: 60000, def: 3000 },
  { k: 'safety_pump_on_fire', label: 'Bật bơm khi phát hiện lửa', bool: true, def: false },
  { k: 'auto_open_gate_on_emergency', label: 'Mở cổng khi khẩn cấp', bool: true, def: true },
];
// Ngưỡng CHỈ để cảnh báo trên web: lưu ở Server attributes, thiết bị không dùng tới
const ALERT_KEYS = [
  { k: 'hum_low', label: 'Cảnh báo khô khi độ ẩm dưới', unit: '%', min: 0, max: 95, step: 1, def: 40 },
  { k: 'hum_high', label: 'Cảnh báo ẩm khi độ ẩm trên', unit: '%', min: 5, max: 100, step: 1, def: 90 },
];
const THRESHOLDS = {
  temp: { title: 'Ngưỡng nhiệt độ', keys: ['temp_high'], note: 'Từ mức này web cảnh báo nóng, và ở chế độ tự động bơm sẽ tưới sớm hơn bình thường.' },
  hum: { title: 'Ngưỡng độ ẩm không khí', keys: ['hum_low', 'hum_high'], note: 'Chỉ dùng để cảnh báo, không ảnh hưởng tới bơm.' },
  soil: { title: 'Ngưỡng độ ẩm đất', keys: ['soil_low', 'soil_high'], note: 'Quyết định lúc bơm tự chạy và tự dừng ở chế độ tự động. Dưới mức thấp, web cảnh báo đất khô.' },
  gas: { title: 'Ngưỡng khí gas', keys: ['gas_threshold'], note: 'Vượt mức này thiết bị báo động khẩn cấp: hú còi và mở cổng. Đừng đặt quá cao.' },
};
const NAMES_KEY = 'card_names'; // Server attribute: {"A3 4F 12 9B": "Dũng"}
const SOIL_MIN_GAP = 6; // firmware: soil_low <= soil_high - 6

const ERR_VI = {
  EMERGENCY_ACTIVE: 'Đang khẩn cấp (lửa/gas) – lệnh bị chặn để đảm bảo an toàn',
  BAD_PARAM: 'Tham số không hợp lệ',
  BAD_UID: 'UID thẻ không hợp lệ (4–10 byte dạng hex)',
  CARDS_FULL: 'Đã đủ 10 thẻ – hãy xóa bớt',
  NOT_FOUND: 'Không tìm thấy thẻ này',
  NO_LAST_UID: 'Chưa có thẻ nào được quẹt',
  BAD_CALIB: 'Giá trị khô và ướt phải chênh nhau ít nhất 200',
  BUSY: 'Thiết bị đang bận, thử lại sau giây lát',
  UNKNOWN_METHOD: 'Firmware không hỗ trợ lệnh này',
};
const PUMP_REASON_VI = {
  IDLE: 'Đang nghỉ', AUTO_SOIL: 'Tự động – đất khô', AUTO_TEMP: 'Tự động – trời nóng',
  MANUAL: 'Bật thủ công', FIRE_SAFETY: 'Chữa cháy', COOLDOWN: 'Nghỉ giữa 2 lần bơm', FAULT_LOCK: 'Bị khóa do lỗi',
};
const GATE_REASON_VI = {
  IDLE: '', RFID_ALLOW: 'Mở bằng thẻ hợp lệ', RFID_DENY: 'Vừa từ chối thẻ lạ', MANUAL: 'Điều khiển thủ công', EMERGENCY: 'Mở do khẩn cấp',
};
const MODE_VI = { AUTO: 'Tự động', MANUAL: 'Thủ công', EMERGENCY: 'KHẨN CẤP' };
const RPC_LABEL = {
  setAutoMode: (p) => (p ? 'Chuyển sang tự động' : 'Chuyển sang thủ công'),
  setPump: (p) => (p ? 'Bật bơm' : 'Tắt bơm'),
  setGate: (p) => ({ OPEN: 'Mở cổng', CLOSE: 'Đóng cổng', PULSE: 'Mở cổng rồi tự đóng' }[p] || 'Cổng'),
  silenceAlarm: (p) => (p === false ? 'Bật lại tiếng còi' : `Tắt tiếng còi ${p} s`),
  addCard: (p) => `Thêm thẻ ${p}`,
  removeCard: (p) => `Xóa thẻ ${p}`,
  listCards: () => 'Đọc danh sách thẻ',
  calibrateSoil: () => 'Lưu hiệu chuẩn đất',
  clearFault: () => 'Xóa lỗi bơm',
};

// ======================= Trạng thái =======================
const S = {
  auth: null,           // {server, token, refreshToken, remember}
  user: null,
  devices: [],
  dev: null,            // id thiết bị đang chọn
  tel: {},              // key -> {ts, v}
  client: {}, shared: {}, server: {},  // attribute theo scope: key -> {ts, v}
  primed: false,        // đã có snapshot đầu (tránh ghi log sự kiện giả)
  prev: {},
  ws: null, wsGen: 0, wsMode: 'new', wsGotData: false, wsRetry: 0,
  pollTimer: null, wsTimer: null,
  dirty: new Set(),     // ô cấu hình người dùng đang sửa
  cardsLoadedFor: null,
  access: [], accessTs: 0, accessTimer: 0,  // lịch sử quẹt thẻ (mới nhất trước)
  alerts: {},           // cảnh báo vượt ngưỡng đang bật
  thrOpen: null, cardEdit: null,
  cards: null,          // danh sách UID đã đọc từ thiết bị
  chart: { pts: [], pump: [], agg: false, loading: false, reqId: 0 },
};

// ======================= Tiện ích DOM =======================
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
function el(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v == null || v === false) continue;
    if (k === 'class') e.className = v;
    else if (k === 'text') e.textContent = v;
    else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else e.setAttribute(k, v === true ? '' : v);
  }
  for (const c of kids.flat()) if (c != null) e.append(c);
  return e;
}
const SVGNS = 'http://www.w3.org/2000/svg';
function svg(tag, attrs = {}) {
  const e = document.createElementNS(SVGNS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  return e;
}
let toastTimer = 0;
function toast(msg, isErr = false) {
  const t = $('#toast');
  t.textContent = msg;
  t.className = 'toast' + (isErr ? ' err' : '');
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.hidden = true; }, isErr ? 6000 : 3000);
}
function setBusy(btn, on) {
  if (!btn) return;
  btn.classList.toggle('busy', on);
  btn.disabled = on;
}
const pad2 = (n) => String(n).padStart(2, '0');
function fmtTime(ts, withDate = false) {
  const d = new Date(ts);
  const t = `${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
  return withDate ? `${pad2(d.getDate())}/${pad2(d.getMonth() + 1)} ${t}` : t;
}
function fmtAgo(ts) {
  if (!ts) return 'chưa có dữ liệu';
  const s = Math.max(0, Math.round((Date.now() - ts) / 1000));
  if (s < 5) return 'vừa xong';
  if (s < 60) return `${s} giây trước`;
  if (s < 3600) return `${Math.floor(s / 60)} phút trước`;
  if (s < 86400) return `${Math.floor(s / 3600)} giờ trước`;
  return fmtTime(ts, true);
}
function fmtDuration(sec) {
  sec = Math.floor(sec);
  const d = Math.floor(sec / 86400), h = Math.floor((sec % 86400) / 3600), m = Math.floor((sec % 3600) / 60);
  if (d) return `${d} ngày ${h} giờ`;
  if (h) return `${h} giờ ${m} phút`;
  return `${m} phút ${sec % 60} giây`;
}
function parseVal(v) {
  if (typeof v !== 'string') return v;
  if (v === 'true') return true;
  if (v === 'false') return false;
  if (v.trim() !== '' && !isNaN(v)) return Number(v);
  return v;
}

// ======================= Lưu phiên =======================
function loadAuth() {
  try { return JSON.parse(localStorage.getItem(AUTH_KEY) || sessionStorage.getItem(AUTH_KEY) || 'null'); }
  catch { return null; }
}
function saveAuth() {
  const a = S.auth;
  localStorage.removeItem(AUTH_KEY);
  sessionStorage.removeItem(AUTH_KEY);
  (a.remember ? localStorage : sessionStorage).setItem(AUTH_KEY, JSON.stringify(a));
}
function clearAuth() {
  localStorage.removeItem(AUTH_KEY);
  sessionStorage.removeItem(AUTH_KEY);
}
function normServer(s) {
  s = (s || '').trim().replace(/\/+$/, '');
  if (s && !/^https?:\/\//i.test(s)) s = 'https://' + s;
  return s;
}

// ======================= REST API =======================
class ApiError extends Error {
  constructor(status, message, data) { super(message); this.status = status; this.data = data; }
}
let refreshing = null;
async function refreshToken() {
  if (!S.auth?.refreshToken) return false;
  if (!refreshing) {
    refreshing = (async () => {
      try {
        const r = await fetch(S.auth.server + '/api/auth/token', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
          body: JSON.stringify({ refreshToken: S.auth.refreshToken }),
        });
        if (!r.ok) return false;
        const j = await r.json();
        S.auth.token = j.token;
        S.auth.refreshToken = j.refreshToken;
        saveAuth();
        return true;
      } catch { return false; }
      finally { setTimeout(() => { refreshing = null; }, 0); }
    })();
  }
  return refreshing;
}
async function api(path, { method = 'GET', body, auth = true, server, retry = true } = {}) {
  const headers = { Accept: 'application/json' };
  if (body !== undefined) headers['Content-Type'] = 'application/json';
  if (auth) headers['X-Authorization'] = 'Bearer ' + S.auth.token;
  let res;
  try {
    res = await fetch((server || S.auth.server) + path, {
      method, headers, body: body !== undefined ? JSON.stringify(body) : undefined,
    });
  } catch {
    throw new ApiError(0, 'Không kết nối được máy chủ ThingsBoard (kiểm tra Internet / địa chỉ máy chủ)');
  }
  if (res.status === 401 && auth && retry) {
    if (await refreshToken()) return api(path, { method, body, auth, server, retry: false });
    logout('Phiên đăng nhập đã hết hạn, vui lòng đăng nhập lại');
    throw new ApiError(401, 'Phiên đăng nhập đã hết hạn');
  }
  const text = await res.text();
  let data = null;
  if (text) { try { data = JSON.parse(text); } catch { data = text; } }
  if (!res.ok) throw new ApiError(res.status, (data && data.message) || res.statusText || `HTTP ${res.status}`, data);
  return data;
}
function tokenExpSoon() {
  try {
    const p = JSON.parse(atob(S.auth.token.split('.')[1].replace(/-/g, '+').replace(/_/g, '/')));
    return p.exp * 1000 - Date.now() < 120000;
  } catch { return false; }
}

// ======================= Đăng nhập / Đăng xuất =======================
function showLogin(msg) {
  $('#appView').hidden = true;
  $('#loginView').hidden = false;
  const last = JSON.parse(localStorage.getItem(LAST_KEY) || '{}');
  if (last.server) $('#loginServer').value = last.server;
  if (last.user && !$('#loginUser').value) $('#loginUser').value = last.user;
  if (last.server && last.server !== 'https://thingsboard.cloud') $('#advanced').open = true;
  const err = $('#loginError');
  err.hidden = !msg;
  err.textContent = msg || '';
  ($('#loginUser').value ? $('#loginPass') : $('#loginUser')).focus();
}

async function onLogin(ev) {
  ev.preventDefault();
  const btn = $('#loginBtn');
  const err = $('#loginError');
  err.hidden = true;
  const server = normServer($('#loginServer').value);
  const username = $('#loginUser').value.trim();
  const password = $('#loginPass').value;
  setBusy(btn, true);
  try {
    const j = await api('/api/auth/login', { method: 'POST', auth: false, server, body: { username, password } });
    S.auth = { server, token: j.token, refreshToken: j.refreshToken, remember: $('#loginRemember').checked };
    saveAuth();
    localStorage.setItem(LAST_KEY, JSON.stringify({ server, user: username }));
    $('#loginPass').value = '';
    await boot();
  } catch (e) {
    if (S.auth) { stopLive(); clearAuth(); S.auth = null; $('#appView').hidden = true; $('#loginView').hidden = false; }
    err.textContent = e.status === 401 ? 'Sai email hoặc mật khẩu'
      : e.status === 0 ? `Không kết nối được tới ${server}. Kiểm tra Internet và địa chỉ máy chủ.`
      : e.message;
    err.hidden = false;
  } finally {
    setBusy(btn, false);
  }
}

function logout(msg) {
  const a = S.auth;
  if (a?.token) {
    fetch(a.server + '/api/auth/logout', { method: 'POST', headers: { 'X-Authorization': 'Bearer ' + a.token } }).catch(() => {});
  }
  stopLive();
  for (const d of $$('dialog[open]')) d.close();
  clearAuth();
  S.auth = null;
  S.dev = null;
  showLogin(msg);
}

// ======================= Khởi động sau đăng nhập =======================
async function boot() {
  S.user = await api('/api/auth/user');
  $('#loginView').hidden = true;
  $('#appView').hidden = false;
  $('#userLabel').textContent = S.user.email;
  buildCfgForm();
  await loadDevices();
}

async function loadDevices() {
  const u = S.user;
  let path;
  if (u.authority === 'TENANT_ADMIN') path = '/api/tenant/devices?pageSize=100&page=0&sortProperty=name&sortOrder=ASC';
  else if (u.authority === 'CUSTOMER_USER') path = `/api/customer/${u.customerId.id}/devices?pageSize=100&page=0&sortProperty=name&sortOrder=ASC`;
  else throw new ApiError(403, 'Tài khoản quản trị hệ thống không có thiết bị. Hãy đăng nhập bằng tài khoản Tenant hoặc Customer.');
  const page = await api(path);
  S.devices = (page.data || []).map((d) => ({ id: d.id.id, name: d.label || d.name }));
  const sel = $('#deviceSelect');
  sel.replaceChildren(...S.devices.map((d) => el('option', { value: d.id, text: d.name })));
  sel.hidden = S.devices.length < 2;
  $('#noDevice').hidden = S.devices.length > 0;
  $('#dash').hidden = S.devices.length === 0;
  if (!S.devices.length) { $('#onlineBadge').textContent = 'Không có thiết bị'; return; }
  const saved = localStorage.getItem(DEV_KEY);
  // Ưu tiên thiết bị đã chọn lần trước, sau đó thiết bị có tên giống "garden"
  const pick = S.devices.find((d) => d.id === saved) || S.devices.find((d) => /garden/i.test(d.name)) || S.devices[0];
  sel.value = pick.id;
  await selectDevice(pick.id);
}

async function selectDevice(id) {
  stopLive();
  S.dev = id;
  localStorage.setItem(DEV_KEY, id);
  S.tel = {}; S.client = {}; S.shared = {}; S.server = {};
  S.primed = false; S.prev = {}; S.dirty.clear(); S.cardsLoadedFor = null; S.cards = null;
  S.access = []; S.accessTs = 0; S.alerts = {}; clearTimeout(S.accessTimer);
  $('#accessList').replaceChildren(); $('#lastCard').hidden = true; delete $('#lastCard').dataset.key;
  for (const d of $$('dialog[open]')) d.close();
  $('#log').replaceChildren();
  $('#cardList').replaceChildren(el('li', { class: 'muted', text: 'Đang chờ thiết bị…' }));
  render();
  try {
    await loadSnapshot();
  } catch (e) {
    toast(e.message, true);
  }
  if (S.dev !== id || !S.auth) return;
  S.accessTs = S.tel.access_event?.ts || 0;
  updateAlerts();
  S.primed = true;
  snapshotPrev();
  render();
  fillCfgForm(true);
  startWs();
  loadChart();
  loadAccess();
}

// ======================= Dữ liệu: REST snapshot =======================
function putTs(target, obj) {  // {key: [{ts, value}]}
  let changed = false;
  for (const [k, arr] of Object.entries(obj || {})) {
    if (!arr || !arr.length) continue;
    const it = arr[0];
    const ts = Number(it.ts ?? it[0]);
    const v = parseVal(it.value ?? it[1]);
    const cur = target[k];
    if (!cur || ts >= cur.ts) { target[k] = { ts, v }; changed = true; }
  }
  return changed;
}
function putAttrList(target, list) { // [{key, value, lastUpdateTs}]
  for (const a of list || []) target[a.key] = { ts: a.lastUpdateTs, v: parseVal(a.value) };
}
async function loadSnapshot() {
  const base = `/api/plugins/telemetry/DEVICE/${S.dev}`;
  const [ts, cl, sh, sv] = await Promise.all([
    api(`${base}/values/timeseries?useStrictDataTypes=true`),
    api(`${base}/values/attributes/CLIENT_SCOPE`),
    api(`${base}/values/attributes/SHARED_SCOPE`),
    api(`${base}/values/attributes/SERVER_SCOPE`),
  ]);
  putTs(S.tel, ts);
  putAttrList(S.client, cl);
  putAttrList(S.shared, sh);
  putAttrList(S.server, sv);
}

// ======================= Dữ liệu: WebSocket thời gian thực =======================
const SUB = { 1: 'tel', 2: 'client', 3: 'shared', 4: 'server' };
function wsCmds(token) {
  const ent = { entityType: 'DEVICE', entityId: S.dev };
  if (S.wsMode === 'new') {
    // ThingsBoard ≥ 3.6: /api/ws + authCmd
    return {
      authCmd: { cmdId: 0, token },
      cmds: [
        { ...ent, type: 'TIMESERIES', scope: 'LATEST_TELEMETRY', cmdId: 1 },
        { ...ent, type: 'ATTRIBUTES', scope: 'CLIENT_SCOPE', cmdId: 2 },
        { ...ent, type: 'ATTRIBUTES', scope: 'SHARED_SCOPE', cmdId: 3 },
        { ...ent, type: 'ATTRIBUTES', scope: 'SERVER_SCOPE', cmdId: 4 },
      ],
    };
  }
  // Bản cũ: /api/ws/plugins/telemetry?token=
  return {
    tsSubCmds: [{ ...ent, scope: 'LATEST_TELEMETRY', cmdId: 1 }],
    attrSubCmds: [
      { ...ent, scope: 'CLIENT_SCOPE', cmdId: 2 },
      { ...ent, scope: 'SHARED_SCOPE', cmdId: 3 },
      { ...ent, scope: 'SERVER_SCOPE', cmdId: 4 },
    ],
    historyCmds: [],
  };
}

async function startWs() {
  const gen = ++S.wsGen;
  if (tokenExpSoon()) await refreshToken();
  if (gen !== S.wsGen || !S.auth) return;
  const base = S.auth.server.replace(/^http/i, 'ws');
  const url = S.wsMode === 'new' ? `${base}/api/ws` : `${base}/api/ws/plugins/telemetry?token=${encodeURIComponent(S.auth.token)}`;
  let ws;
  try { ws = new WebSocket(url); } catch { return wsFailed(gen); }
  S.ws = ws;
  S.wsGotData = false;
  ws.onopen = () => ws.send(JSON.stringify(wsCmds(S.auth.token)));
  ws.onmessage = (ev) => {
    if (gen !== S.wsGen) return;
    let m;
    try { m = JSON.parse(ev.data); } catch { return; }
    if (m.errorCode) {
      console.warn('WS error', m);
      if (/auth|token|unauthor/i.test(m.errorMsg || '')) { refreshToken(); ws.close(); }
      return;
    }
    const scope = SUB[m.subscriptionId];
    if (!scope || !m.data) return;
    S.wsGotData = true;
    S.wsRetry = 0;
    if (S.pollTimer) { stopPolling(); loadAccess(); }
    onData(scope, m.data);
  };
  ws.onclose = () => {
    if (gen !== S.wsGen) return;
    if (!S.wsGotData && S.wsMode === 'new') { S.wsMode = 'legacy'; return startWs(); }
    wsFailed(gen);
  };
}
function wsFailed(gen) {
  if (gen !== S.wsGen) return;
  startPolling(); // dự phòng: vẫn cập nhật mỗi 5 s nếu WebSocket bị chặn
  const delay = Math.min(30000, 2000 * 2 ** S.wsRetry++);
  S.wsTimer = setTimeout(() => { if (gen === S.wsGen) { S.wsMode = 'new'; startWs(); } }, delay);
}
function startPolling() {
  if (S.pollTimer) return;
  S.pollTimer = setInterval(async () => {
    if (!S.dev) return;
    try {
      await loadSnapshot();
      onData(null, null);
    } catch { /* bỏ qua, lần sau thử lại */ }
  }, 5000);
}
function stopPolling() { clearInterval(S.pollTimer); S.pollTimer = null; }
function stopLive() {
  S.wsGen++;
  clearTimeout(S.wsTimer);
  stopPolling();
  if (S.ws) { S.ws.onclose = null; try { S.ws.close(); } catch { /* */ } S.ws = null; }
}

function onData(scope, data) {
  if (scope) putTs(S[scope], data);
  if (scope === 'tel' || scope === null) chartLiveAppend();
  onAccess();
  updateAlerts();
  detectEvents();
  scheduleRender();
  if (scope === 'shared' || scope === 'client' || scope === null) fillCfgForm(false);
}

// ======================= Truy cập giá trị =======================
const tv = (k) => S.tel[k]?.v;
function cfg(k) {
  const a = S.client['active_' + k];
  if (a !== undefined) return a.v;
  if (S.shared[k] !== undefined) return S.shared[k].v;
  return CFG_KEYS.find((c) => c.k === k)?.def;
}
const cfgDef = (k) => CFG_KEYS.find((c) => c.k === k) || ALERT_KEYS.find((c) => c.k === k);
function alertCfg(k) {
  const v = S.server[k]?.v;
  return typeof v === 'number' ? v : cfgDef(k).def;
}
const thrVal = (k) => (ALERT_KEYS.some((c) => c.k === k) ? alertCfg(k) : S.shared[k] !== undefined ? S.shared[k].v : cfg(k));
function lastTelTs() {
  let m = 0;
  for (const k of ['uptime_s', 'pump_state', 'soil_raw']) m = Math.max(m, S.tel[k]?.ts || 0);
  return m;
}
function isOnline() {
  if (S.server.active && S.server.active.v === false) return false;
  const ts = lastTelTs();
  if (!ts) return false;
  const interval = Number(cfg('telemetry_interval_ms')) || 3000;
  return Date.now() - ts < Math.max(3 * interval + 5000, 20000);
}

// ======================= Phát hiện sự kiện để ghi nhật ký =======================
function snapshotPrev() {
  for (const k of ['pump_state', 'gate_state', 'gate_reason', 'emergency', 'flame_detected', 'gas_detected', 'mode', 'pump_reason', 'sensor_fault_dht', 'sensor_fault_soil']) S.prev[k] = tv(k);
  S.prev.online = isOnline();
}
function detectEvents() {
  if (!S.primed) return;
  const p = S.prev;
  const ch = (k) => tv(k) !== undefined && tv(k) !== p[k];
  if (ch('pump_state')) addLog(tv('pump_state') ? `Bơm BẬT – ${PUMP_REASON_VI[tv('pump_reason')] || tv('pump_reason')}` : 'Bơm TẮT');
  if (ch('gate_state')) addLog(tv('gate_state') === 'OPEN' ? 'Cổng MỞ' : 'Cổng ĐÓNG');
  if (ch('emergency')) {
    if (tv('emergency')) addLog(`KHẨN CẤP: ${hazardText()}`, true);
    else addLog('Hết khẩn cấp');
  }
  if (ch('pump_reason') && tv('pump_reason') === 'FAULT_LOCK') addLog('Bơm bị khóa (FAULT_LOCK)', true);
  if (ch('sensor_fault_dht') && tv('sensor_fault_dht')) addLog('Lỗi cảm biến DHT', true);
  if (ch('sensor_fault_soil') && tv('sensor_fault_soil')) addLog('Lỗi cảm biến độ ẩm đất', true);
  if (ch('mode') && p.mode !== undefined && tv('mode') !== 'EMERGENCY' && p.mode !== 'EMERGENCY') addLog(`Chế độ: ${MODE_VI[tv('mode')] || tv('mode')}`);
  snapshotPrev();
}
function hazardText() {
  const f = tv('flame_detected'), g = tv('gas_detected');
  return f && g ? 'LỬA + GAS' : f ? 'PHÁT HIỆN LỬA' : g ? 'RÒ RỈ GAS' : 'NGUY HIỂM';
}
function addLog(text, isErr = false, cls = '') {
  const ul = $('#log');
  ul.prepend(el('li', { class: isErr ? 'err' : cls }, el('time', { text: fmtTime(Date.now()) + ':' + pad2(new Date().getSeconds()) }), el('span', { text })));
  while (ul.children.length > 60) ul.lastChild.remove();
}

// ======================= RPC =======================
async function rpc(method, params, btn) {
  if (!S.dev) return null;
  setBusy(btn, true);
  const label = (RPC_LABEL[method] || (() => method))(params);
  try {
    const body = { method, params: params === undefined ? {} : params, timeout: RPC_TIMEOUT_MS };
    const r = await api(`/api/rpc/twoway/${S.dev}`, { method: 'POST', body });
    if (r && typeof r === 'object' && !Array.isArray(r) && r.ok === false) {
      throw new ApiError(200, ERR_VI[r.error] || r.error || 'Lỗi không xác định');
    }
    applyRpcResult(method, r);
    if (method !== 'listCards') addLog(label, false, 'ok');
    return r;
  } catch (e) {
    const msg = e.status === 408 || e.status === 504 ? 'Thiết bị không phản hồi (đang offline?)' : e.message;
    addLog(`${label}: ${msg}`, true);
    toast(`${label}: ${msg}`, true);
    return null;
  } finally {
    setBusy(btn, false);
  }
}
function applyRpcResult(method, r) {
  // Cập nhật lạc quan ngay; telemetry sự kiện từ thiết bị sẽ tới sau ~0,3 s
  const now = Date.now();
  const set = (k, v) => { S.tel[k] = { ts: Math.max(now, (S.tel[k]?.ts || 0) + 1), v }; };
  if (!r || typeof r !== 'object') return;
  if (method === 'setPump' && 'pump_state' in r) set('pump_state', r.pump_state);
  if (method === 'setGate' && 'gate_state' in r) set('gate_state', r.gate_state);
  if ((method === 'setAutoMode') && 'auto_mode' in r) { set('auto_mode', r.auto_mode); if (tv('mode') !== 'EMERGENCY') set('mode', r.auto_mode ? 'AUTO' : 'MANUAL'); }
  detectEvents();
  scheduleRender();
}

// ======================= Hiển thị =======================
let renderQueued = false;
function scheduleRender() {
  if (renderQueued) return;
  renderQueued = true;
  requestAnimationFrame(() => { renderQueued = false; render(); });
}
function setText(sel, text) { const e = typeof sel === 'string' ? $(sel) : sel; if (e && e.textContent !== text) e.textContent = text; }
function setBadge(sel, text, kind) { const e = $(sel); setText(e, text); e.className = 'badge' + (kind ? ' ' + kind : ''); }

function render() {
  if (!S.dev) return;
  const online = isOnline();
  const has = Object.keys(S.tel).length > 0;
  setBadge('#onlineBadge', !has ? 'Chưa có dữ liệu' : online ? 'Trực tuyến' : 'Offline', online ? '' : 'off');
  if (online !== S.prev.online && S.primed && has) { addLog(online ? 'Thiết bị trực tuyến' : 'Thiết bị mất kết nối', !online); S.prev.online = online; }

  // --- Ô cảm biến ---
  const num = (k, d = 1) => (typeof tv(k) === 'number' ? tv(k).toFixed(d) : '--');
  const dhtFault = tv('sensor_fault_dht') === true;
  $$('[data-k]').forEach((e) => {
    const k = e.dataset.k;
    const d = k === 'temperature' || k === 'humidity' ? 1 : 0;
    setText(e, (k === 'temperature' || k === 'humidity') && dhtFault ? 'Lỗi' : num(k, d));
  });
  $('#t-temp').classList.toggle('stale', dhtFault);
  $('#t-hum').classList.toggle('stale', dhtFault);
  const wait = (keys, text) => (keys.some(isPending) ? 'Ngưỡng mới: chờ thiết bị áp dụng' : text);
  setText('[data-sub=temp]', dhtFault ? 'Cảm biến DHT lỗi' : wait(['temp_high'], S.alerts.temp ? `NÓNG (từ ${cfg('temp_high')} °C)` : `Nóng từ ${cfg('temp_high')} °C`));
  const hl = alertCfg('hum_low'), hh = alertCfg('hum_high');
  setText('[data-sub=hum]', dhtFault ? 'Cảm biến DHT lỗi' : S.alerts.hum === 'low' ? `QUÁ KHÔ (dưới ${hl}%)` : S.alerts.hum === 'high' ? `QUÁ ẨM (trên ${hh}%)` : `Bình thường: ${hl}–${hh}%`);
  $('#t-temp').classList.toggle('caution', !!S.alerts.temp);
  $('#t-hum').classList.toggle('caution', !!S.alerts.hum);
  $('#t-soil').classList.toggle('caution', !!S.alerts.soil);

  const lo = Number(cfg('soil_low')), hi = Number(cfg('soil_high'));
  const soil = tv('soil_moisture');
  const soilFault = tv('sensor_fault_soil') === true;
  $('#soilBand').style.cssText = `left:${lo}%;width:${Math.max(0, hi - lo)}%`;
  $('#soilFill').style.width = (typeof soil === 'number' ? Math.min(100, Math.max(0, soil)) : 0) + '%';
  $('#t-soil').classList.toggle('alert', soilFault);
  setText('[data-sub=soil]', soilFault ? 'Cảm biến đất lỗi'
    : ['soil_low', 'soil_high'].some(isPending) ? wait(['soil_low', 'soil_high'])
    : typeof soil !== 'number' ? '' : soil < lo ? `Khô (< ${lo}%)` : soil >= hi ? `Đủ ẩm (≥ ${hi}%)` : `Trong khoảng ${lo}–${hi}%`);

  const gas = tv('gas_raw'), thr = Number(cfg('gas_threshold'));
  $('#gasFill').style.width = (typeof gas === 'number' ? Math.min(100, gas / 40.95) : 0) + '%';
  $('#gasFill').classList.toggle('over', tv('gas_detected') === true);
  $('#gasMark').style.left = Math.min(100, thr / 40.95) + '%';
  $('#t-gas').classList.toggle('alert', tv('gas_detected') === true);
  setText('[data-sub=gas]', tv('gas_warmup') ? 'Đang làm nóng cảm biến…' : tv('gas_detected') ? `VƯỢT NGƯỠNG ${thr}` : wait(['gas_threshold'], `Ngưỡng ${thr}`));

  const flame = tv('flame_detected');
  setText('#flameVal', flame === undefined ? '--' : flame ? 'CÓ LỬA' : 'An toàn');
  $('#t-flame').classList.toggle('alert', flame === true);
  setText('[data-sub=flame]', S.tel.flame_detected ? fmtAgo(S.tel.flame_detected.ts) : '');

  // --- Điều khiển ---
  const mode = tv('mode'), auto = tv('auto_mode'), emerg = tv('emergency') === true;
  setBadge('#modeBadge', MODE_VI[mode] || '--', mode === 'EMERGENCY' ? 'bad' : mode === 'MANUAL' ? 'warn' : mode ? '' : 'off');
  $('#btnAuto').classList.toggle('on', auto === true);
  $('#btnManual').classList.toggle('on', auto === false);

  const pumpOn = tv('pump_state') === true, reason = tv('pump_reason');
  setBadge('#pumpBadge', pumpOn ? 'Đang chạy' : tv('pump_state') === false ? 'Tắt' : '--', pumpOn ? '' : reason === 'FAULT_LOCK' ? 'bad' : 'off');
  setText('#pumpReason', PUMP_REASON_VI[reason] || '');
  for (const id of ['#btnPumpOn', '#btnPumpOff']) {
    const b = $(id);
    if (!b.classList.contains('busy')) b.disabled = emerg;
    b.title = emerg ? 'Đang khẩn cấp – lệnh bơm tay bị chặn' : '';
  }
  const tmo = Math.round(Number(cfg('manual_pump_timeout_ms')) / 1000);
  setText('#pumpHint', emerg ? 'Đang khẩn cấp: không thể điều khiển bơm bằng tay.'
    : auto ? `Chế độ tự động: bật tay được ưu tiên tối đa ${tmo} s rồi trả lại cho chế độ tự động.`
    : `Chế độ thủ công: bơm tự tắt sau ${tmo} s nếu quên tắt.`);

  const gate = tv('gate_state');
  setBadge('#gateBadge', gate === 'OPEN' ? 'Đang mở' : gate === 'CLOSED' ? 'Đóng' : '--', gate === 'OPEN' ? 'warn' : gate ? '' : 'off');
  setText('#gateReason', GATE_REASON_VI[tv('gate_reason')] || '');
  const gc = $('#btnGateClose');
  const blockClose = emerg && cfg('auto_open_gate_on_emergency') !== false;
  if (!gc.classList.contains('busy')) gc.disabled = blockClose;
  gc.title = blockClose ? 'Đang khẩn cấp – cổng được giữ mở' : '';

  const alarm = tv('alarm_active') === true, muted = tv('alarm_muted') === true;
  setBadge('#alarmBadge', alarm ? (muted ? 'Đang kêu (tắt tiếng)' : 'Đang kêu') : muted ? 'Đã tắt tiếng' : 'Im lặng', alarm && !muted ? 'bad' : muted ? 'warn' : 'off');

  renderBanners(online, has);
  renderLastCard();
  renderCards();
  renderAccess();
  setText('#accessStatus', S.client.fw_version && parseFloat(S.client.fw_version.v) < 1.2 ? 'Cần nạp firmware 1.2.0' : '');
  renderInfo();
  if (online && S.cardsLoadedFor !== S.dev) { S.cardsLoadedFor = S.dev; loadCards(); }
}

let bannerKey = '';
function renderBanners(online, has) {
  const list = [];
  if (tv('emergency')) {
    list.push(['danger', `KHẨN CẤP: ${hazardText()}`, tv('alarm_muted') ? 'Còi đang tắt tiếng' : 'Còi đang hú – cổng mở để thoát hiểm', ['Tắt tiếng còi 60 s', 'silenceAlarm', 60]]);
  }
  if (has && !online) list.push(['warn', 'Thiết bị đang offline', `Dữ liệu cuối: ${fmtAgo(lastTelTs())}. Lệnh điều khiển sẽ không có hiệu lực cho tới khi thiết bị kết nối lại.`]);
  const emergNow = tv('emergency') === true;
  if (S.alerts.temp) list.push(['warn', 'Nhiệt độ cao', `Hiện tại ${tv('temperature')} °C, ngưỡng ${cfg('temp_high')} °C.`]);
  if (S.alerts.soil) list.push(['warn', 'Đất khô', `Hiện tại ${tv('soil_moisture')}%, ngưỡng ${cfg('soil_low')}%. ${emergNow ? 'Tạm ngừng tưới vì đang khẩn cấp.' : tv('pump_state') ? 'Bơm đang tưới.' : tv('auto_mode') ? 'Chế độ tự động sẽ tưới khi đủ điều kiện.' : 'Đang ở chế độ thủ công, bơm không tự chạy.'}`]);
  if (S.alerts.hum) list.push(['warn', S.alerts.hum === 'low' ? 'Không khí quá khô' : 'Không khí quá ẩm', `Hiện tại ${tv('humidity')}%, mức bình thường ${alertCfg('hum_low')}–${alertCfg('hum_high')}%.`]);
  if (tv('pump_reason') === 'FAULT_LOCK' && !tv('sensor_fault_soil')) {
    list.push(['warn', 'Bơm bị khóa do nghi chạy khô', 'Bơm nhiều lần mà độ ẩm đất không tăng: kiểm tra bể nước và cảm biến đất rồi bấm “Xóa lỗi”.', ['Xóa lỗi', 'clearFault', undefined]]);
  }
  if (tv('sensor_fault_soil')) list.push(['warn', 'Cảm biến độ ẩm đất lỗi', 'Tưới tự động tạm dừng. Kiểm tra dây AOUT ở GPIO 34.']);
  if (tv('sensor_fault_dht')) list.push(['warn', 'Cảm biến nhiệt độ/độ ẩm (DHT) lỗi', 'Không tưới theo nhiệt độ. Kiểm tra dây DATA ở GPIO 33.']);
  if (tv('rfid_ready') === false) list.push(['info', 'Đầu đọc RFID chưa sẵn sàng', 'Thiết bị đang tự khởi tạo lại RC522.']);
  if (tv('gas_warmup')) list.push(['info', 'Cảm biến gas đang làm nóng', 'Chưa phát hiện gas trong 20 s đầu sau khi khởi động.']);
  if (tv('sim_active')) list.push(['info', 'Thiết bị đang dùng dữ liệu giả lập', 'Có lệnh “sim” trên Serial – số liệu không phải từ cảm biến thật.']);

  // Chỉ dựng lại khi danh sách cảnh báo đổi; số liệu đổi thì chỉ thay chữ (không làm mất nút đang bấm)
  const key = JSON.stringify(list.map(([kind, title, , action]) => [kind, title, action]));
  if (key === bannerKey) {
    $$('#banners .banner small').forEach((e, i) => setText(e, list[i][2]));
    return;
  }
  bannerKey = key;
  $('#banners').replaceChildren(...list.map(([kind, title, sub, action]) => el('div', { class: `banner ${kind}`, role: kind === 'danger' ? 'alert' : null },
    el('div', { class: 'grow' }, title, el('small', { text: sub })),
    action ? el('button', { class: 'btn small', text: action[0], onclick: (e) => rpc(action[1], action[2], e.currentTarget) }) : null)));
}

function renderLastCard() {
  const box = $('#lastCard');
  const uid = tv('last_uid');
  if (!uid) { box.hidden = true; return; }
  // Ưu tiên danh sách thẻ hiện tại: thẻ có thể vừa được thêm/xóa sau lần quẹt
  const valid = S.cards ? S.cards.includes(uid) : tv('last_uid_valid') === true;
  const name = cardName(uid);
  const key = JSON.stringify([uid, valid, name]);
  if (box.dataset.key === key) return;
  box.dataset.key = key;
  box.hidden = false;
  box.replaceChildren(...[
    el('span', {}, 'Quẹt gần nhất: ', el('b', name ? { text: name } : { class: 'uid', text: uid }), ' ', el('span', { class: 'badge ' + (valid ? '' : 'bad'), text: valid ? 'Đã đăng ký' : 'Chưa đăng ký' })),
    valid ? null : el('button', { class: 'btn small primary', text: 'Thêm thẻ này', onclick: () => openCard(uid, true) })].filter(Boolean));
}

function renderInfo() {
  const c = (k) => S.client[k]?.v;
  const rows = [
    ['Firmware', c('fw_version')], ['Board', c('board')], ['MAC', c('mac')], ['IP', c('ip')],
    ['Wi-Fi', typeof tv('rssi') === 'number' ? `${tv('rssi')} dBm` : undefined],
    ['Thời gian chạy', typeof tv('uptime_s') === 'number' ? fmtDuration(tv('uptime_s')) : undefined],
    ['RAM trống', typeof c('free_heap') === 'number' ? `${(c('free_heap') / 1024).toFixed(1)} KB` : undefined],
    ['Số thẻ', c('cards_count')],
    ['Dữ liệu cuối', lastTelTs() ? fmtAgo(lastTelTs()) : undefined],
  ];
  const dl = $('#devInfo');
  const key = JSON.stringify(rows);
  if (dl.dataset.key === key) return;
  dl.dataset.key = key;
  dl.replaceChildren(...rows.flatMap(([k, v]) => [el('dt', { text: k }), el('dd', { text: v === undefined || v === null ? '—' : String(v) })]));
}

// ======================= Thẻ RFID =======================
async function loadCards(btn) {
  const r = await rpc('listCards', {}, btn);
  if (!Array.isArray(r)) return;
  S.cards = r;
  scheduleRender();
  const ul = $('#cardList');
  renderCards();
}
let cardsKey = '';
function renderCards() {
  if (!S.cards) { cardsKey = ''; return; }
  const key = JSON.stringify(S.cards.map((u) => [u, cardName(u)]));
  if (key === cardsKey) return;
  cardsKey = key;
  const ul = $('#cardList');
  if (!S.cards.length) { ul.replaceChildren(el('li', { class: 'muted', text: 'Chưa có thẻ nào' })); return; }
  ul.replaceChildren(...S.cards.map((uid) => el('li', {},
    whoEl(uid, 'Chưa đặt tên'),
    el('span', { class: 'row' },
      el('button', { class: 'btn ghost small', text: 'Đổi tên', onclick: () => openCard(uid, false) }),
      el('button', { class: 'btn ghost small', text: 'Xóa', onclick: async (e) => {
        const btn = e.currentTarget;
        if (!confirm(`Xóa thẻ ${cardName(uid) || uid}? Thẻ này sẽ không mở được cổng nữa.`)) return;
        if (await rpc('removeCard', uid, btn)) loadCards();
      } })))));
}

// ---- Tên chủ thẻ ----
function parseObj(v) {
  if (typeof v === 'string') { try { v = JSON.parse(v); } catch { return null; } }
  return v && typeof v === 'object' && !Array.isArray(v) ? v : null;
}
function cardName(uid) {
  const m = parseObj(S.server[NAMES_KEY]?.v);
  return m && Object.hasOwn(m, uid) ? String(m[uid]) : '';
}
function whoEl(uid, noName) {
  const n = cardName(uid);
  return el('span', { class: 'who' }, el('b', { text: n || noName }), el('small', { class: 'uid', text: uid }));
}
async function saveServerAttrs(body) {
  await api(`/api/plugins/telemetry/DEVICE/${S.dev}/attributes/SERVER_SCOPE`, { method: 'POST', body });
  for (const [k, v] of Object.entries(body)) S.server[k] = { ts: Date.now(), v };
  updateAlerts();
  render();
}
async function saveCardName(uid, name) {
  // Đọc bản mới nhất trước khi ghi, để không xóa mất tên do máy khác vừa đặt
  const cur = await api(`/api/plugins/telemetry/DEVICE/${S.dev}/values/attributes/SERVER_SCOPE?keys=${NAMES_KEY}`);
  const m = { ...(parseObj(cur?.[0]?.value) || {}) };
  if (name) m[uid] = name; else delete m[uid];
  await saveServerAttrs({ [NAMES_KEY]: m });
}
function showErr(sel, msg) { const e = $(sel); e.textContent = msg || ''; e.hidden = !msg; }
function openCard(uid, isNew) {
  S.cardEdit = { uid, isNew };
  setText('#cardTitle', isNew ? 'Thêm thẻ' : 'Đổi tên chủ thẻ');
  $('#cardName').value = uid ? cardName(uid) : '';
  $('#cardUid').value = uid || '';
  $('#cardUid').readOnly = !!uid;
  showErr('#cardError');
  $('#cardDialog').showModal();
}
async function submitCard(ev) {
  ev.preventDefault();
  const { isNew } = S.cardEdit;
  let uid = $('#cardUid').value.trim();
  const name = $('#cardName').value.trim();
  if (!uid) return showErr('#cardError', 'Hãy nhập mã thẻ');
  if (!name && isNew) return showErr('#cardError', 'Hãy nhập tên để biết ai quẹt thẻ');
  showErr('#cardError');
  const btn = $('#cardSave');
  setBusy(btn, true);
  try {
    if (isNew) {
      const r = await rpc('addCard', uid);
      if (!r) return showErr('#cardError', $('#toast').textContent);
      uid = r.uid || uid; // thiết bị trả về mã đã chuẩn hóa
      loadCards();
    }
    try { await saveCardName(uid, name); } catch (e) {
      const why = e.status === 403 ? 'tài khoản không có quyền' : e.message;
      if (isNew) { S.cardEdit = { uid, isNew: false }; $('#cardUid').value = uid; $('#cardUid').readOnly = true; }
      return showErr('#cardError', `${isNew ? 'Thẻ đã thêm nhưng c' : 'C'}hưa lưu được tên: ${why}`);
    }
    $('#cardDialog').close();
    toast(isNew ? `Đã thêm thẻ của ${name}` : 'Đã lưu tên');
  } finally { setBusy(btn, false); }
}

// ======================= Lịch sử ra vào =======================
function parseAccess(ts, raw) {
  const o = parseObj(raw);
  if (!o || typeof o.uid !== 'string') return null;
  // age_ms: lượt quẹt lúc mất mạng được gửi bù, phải lùi về thời điểm quẹt thật
  return { key: ts, at: ts - (Number(o.age_ms) || 0), uid: o.uid, ok: o.ok === true };
}
async function loadAccess() {
  const dev = S.dev, end = Date.now() + 60000;
  try {
    const r = await api(`/api/plugins/telemetry/DEVICE/${dev}/values/timeseries?keys=access_event&startTs=${end - 30 * 86400000}&endTs=${end}&limit=50&agg=NONE&orderBy=DESC&useStrictDataTypes=true`);
    if (dev !== S.dev) return;
    S.access = (r.access_event || []).map((p) => parseAccess(Number(p.ts), p.value)).filter(Boolean).sort((a, b) => b.at - a.at);
    renderAccess();
  } catch (e) { if (dev === S.dev) setText('#accessStatus', 'Không tải được lịch sử'); }
}
function onAccess() {
  const t = S.tel.access_event;
  if (!S.primed || !t || t.ts <= S.accessTs) return;
  S.accessTs = t.ts;
  const a = parseAccess(t.ts, t.v);
  if (!a) return;
  if (!S.access.some((x) => x.key === a.key)) S.access = [a, ...S.access].sort((x, y) => y.at - x.at).slice(0, 50);
  renderAccess();
  const who = cardName(a.uid) || `Thẻ ${a.uid}`;
  const late = Date.now() - a.at > 30000 ? ` lúc ${fmtTime(a.at)}` : '';
  const msg = a.ok ? `${who} đã quẹt thẻ vào${late}` : cardName(a.uid) ? `Từ chối ${who}: thẻ chưa đăng ký${late}` : `Từ chối thẻ lạ ${a.uid}${late}`;
  addLog(msg, !a.ok);
  toast(msg, !a.ok);
  // Nhiều lượt tới sát nhau (gửi bù) có thể bị gộp -> đọc lại danh sách đầy đủ
  clearTimeout(S.accessTimer);
  S.accessTimer = setTimeout(loadAccess, 1500);
}
let accessKey = '';
function renderAccess() {
  const today = new Date().toDateString();
  const key = JSON.stringify([S.dev, today, S.access.map((a) => [a.key, cardName(a.uid)])]);
  if (key === accessKey) return;
  accessKey = key;
  $('#accessList').replaceChildren(...S.access.map((a) => el('li', {},
    el('time', { text: fmtTime(a.at, new Date(a.at).toDateString() !== today) }),
    whoEl(a.uid, a.ok ? 'Thẻ chưa đặt tên' : 'Thẻ lạ'),
    el('span', { class: 'badge ' + (a.ok ? '' : 'bad'), text: a.ok ? 'Được vào' : 'Từ chối' }))));
}

// ======================= Cảnh báo vượt ngưỡng =======================
// Bật ngay khi chạm ngưỡng, chỉ tắt khi đã lùi hẳn qua khoảng đệm -> không nhấp nháy quanh ngưỡng
function updateAlerts() {
  const a = S.alerts, was = { ...a };
  const t = tv('temperature'), h = tv('humidity'), s = tv('soil_moisture');
  const on = isOnline();
  const dht = on && tv('sensor_fault_dht') !== true;
  const th = Number(cfg('temp_high')), sl = Number(cfg('soil_low')), hl = alertCfg('hum_low'), hh = alertCfg('hum_high');
  a.temp = dht && typeof t === 'number' && t >= (was.temp ? th - 1 : th);
  a.soil = on && tv('sensor_fault_soil') !== true && typeof s === 'number' && s < (was.soil ? sl + 3 : sl);
  a.hum = !dht || typeof h !== 'number' ? false
    : h < (was.hum === 'low' ? hl + 3 : hl) ? 'low'
    : h > (was.hum === 'high' ? hh - 3 : hh) ? 'high' : false;
  if (!S.primed || !on) return;
  if (a.temp && !was.temp) addLog(`Nhiệt độ cao: ${t} °C`, true);
  if (a.soil && !was.soil) addLog(`Đất khô: ${s}%`, true);
  if (a.hum && a.hum !== was.hum) addLog(`Không khí quá ${a.hum === 'low' ? 'khô' : 'ẩm'}: ${h}%`, true);
}

// ======================= Hộp thoại chỉnh ngưỡng =======================
function openThr(id) {
  const t = THRESHOLDS[id];
  S.thrOpen = id;
  setText('#thrTitle', t.title);
  setText('#thrNote', t.note);
  showErr('#thrError');
  $('#thrFields').replaceChildren(...t.keys.map((k) => {
    const c = cfgDef(k);
    const inp = el('input', { id: 'thr_' + k, type: 'number', inputmode: 'decimal', min: c.min, max: c.max, step: c.step });
    inp.value = thrVal(k);
    return el('label', {}, c.label + (c.unit ? ` (${c.unit})` : ''), inp, el('small', { text: `Từ ${c.min} đến ${c.max}` }));
  }));
  $('#thrDialog').showModal();
}
async function submitThr(ev) {
  ev.preventDefault();
  const id = S.thrOpen, all = {}, body = {};
  for (const k of THRESHOLDS[id].keys) {
    const c = cfgDef(k), inp = $('#thr_' + k), v = c.k === 'temp_high' ? Number(inp.value) : Math.round(Number(inp.value));
    if (inp.value === '' || !Number.isFinite(v) || v < c.min || v > c.max) { inp.focus(); return showErr('#thrError', `${c.label}: phải từ ${c.min} đến ${c.max}`); }
    all[k] = v;
    if (v !== thrVal(k)) body[k] = v;
  }
  if (id === 'soil' && all.soil_low > all.soil_high - SOIL_MIN_GAP) return showErr('#thrError', `Mức ngừng tưới phải cao hơn mức tưới ít nhất ${SOIL_MIN_GAP}%`);
  if (id === 'hum' && all.hum_low >= all.hum_high - 5) return showErr('#thrError', 'Mức ẩm phải cao hơn mức khô trên 5%');
  if (!Object.keys(body).length) return $('#thrDialog').close();
  const btn = $('#thrSave');
  setBusy(btn, true);
  try {
    if (id === 'hum') { await saveServerAttrs(body); toast('Đã lưu ngưỡng cảnh báo'); addLog('Lưu ngưỡng độ ẩm không khí', false, 'ok'); }
    else await saveShared(body);
    $('#thrDialog').close();
  } catch (e) {
    showErr('#thrError', e.status === 403 ? 'Tài khoản không có quyền sửa' : `Lưu thất bại: ${e.message}`);
  } finally { setBusy(btn, false); }
}

// ======================= Cấu hình (Shared Attributes) =======================
function isPending(k) {
  const a = S.client['active_' + k]?.v, s = S.shared[k]?.v;
  return a !== undefined && s !== undefined && a !== s;
}
async function saveShared(body) {
  await api(`/api/plugins/telemetry/DEVICE/${S.dev}/attributes/SHARED_SCOPE`, { method: 'POST', body });
  for (const [k, v] of Object.entries(body)) S.shared[k] = { ts: Date.now(), v };
  addLog(`Lưu cấu hình: ${Object.keys(body).map((k) => cfgDef(k).label).join(', ')}`, false, 'ok');
  toast(isOnline() ? 'Đã lưu – thiết bị áp dụng trong giây lát' : 'Đã lưu – thiết bị sẽ áp dụng khi kết nối lại');
  render();
}
function toInput(c, v) { return c.ms ? +(Number(v) / 1000).toFixed(1) : v; }
function fromInput(c, input) {
  if (c.bool) return input.checked;
  const n = Number(input.value);
  return c.ms ? Math.round(n * 1000) : c.k === 'temp_high' ? n : Math.round(n);
}
function buildCfgForm() {
  const form = $('#cfgForm');
  if (form.childElementCount) return;
  for (const c of CFG_KEYS.filter((x) => !x.tile)) { // ngưỡng cảm biến chỉnh ở ô tương ứng
    const id = 'cfg_' + c.k;
    const input = c.bool
      ? el('input', { id, type: 'checkbox', role: 'switch' })
      : el('input', { id, type: 'number', inputmode: 'decimal', min: c.ms ? c.min / 1000 : c.min, max: c.ms ? c.max / 1000 : c.max, step: c.ms ? 0.5 : c.step, required: true });
    input.addEventListener('input', () => { S.dirty.add(c.k); input.closest('.cfg-row').classList.add('changed'); updateCfgButtons(); });
    form.append(el('div', { class: 'cfg-row', 'data-key': c.k },
      el('label', { for: id, text: c.label + (c.unit ? ` (${c.unit})` : '') }),
      c.bool ? el('span', { class: 'switch' }, input, el('span')) : input,
      el('div', { class: 'cfg-meta' })));
  }
  form.append(el('div', { class: 'cfg-actions' },
    el('button', { type: 'button', class: 'btn ghost', id: 'cfgReset', text: 'Hủy thay đổi', onclick: () => { S.dirty.clear(); fillCfgForm(true); } }),
    el('button', { type: 'submit', class: 'btn primary', id: 'cfgSave', text: 'Lưu cấu hình' })));
  form.addEventListener('submit', saveCfg);
  updateCfgButtons();
}
function updateCfgButtons() {
  const n = S.dirty.size;
  $('#cfgSave').disabled = n === 0;
  $('#cfgReset').disabled = n === 0;
  $('#cfgSave').textContent = n ? `Lưu ${n} thay đổi` : 'Lưu cấu hình';
}
function fillCfgForm(force) {
  let pending = 0;
  for (const c of CFG_KEYS) {
    const row = $(`.cfg-row[data-key="${c.k}"]`);
    if (!row) continue;
    const input = $('input', row);
    const active = S.client['active_' + c.k]?.v;
    const shared = S.shared[c.k]?.v;
    const desired = shared !== undefined ? shared : active !== undefined ? active : c.def;
    if (force || !S.dirty.has(c.k)) {
      if (c.bool) input.checked = desired === true;
      else input.value = toInput(c, desired);
      row.classList.remove('changed');
      if (force) S.dirty.delete(c.k);
    }
    const meta = $('.cfg-meta', row);
    const fmt = (v) => (c.bool ? (v ? 'Bật' : 'Tắt') : `${toInput(c, v)}${c.unit ? ' ' + c.unit : ''}`);
    const wait = isPending(c.k);
    if (wait) pending++;
    meta.className = 'cfg-meta' + (wait ? ' pending' : '');
    meta.textContent = active === undefined ? `Phạm vi ${c.bool ? '' : `${fmt(c.min)} – ${fmt(c.max)}`}`
      : wait ? `Thiết bị đang dùng ${fmt(active)} – chờ áp dụng ${fmt(shared)}`
      : `Thiết bị đang dùng: ${fmt(active)}`;
  }
  setText('#cfgStatus', pending ? `${pending} thay đổi chờ thiết bị` : '');
  if (force) {
    if (S.client.active_soil_adc_dry) $('#calDry').value = S.client.active_soil_adc_dry.v;
    if (S.client.active_soil_adc_wet) $('#calWet').value = S.client.active_soil_adc_wet.v;
  }
  updateCfgButtons();
}
async function saveCfg(ev) {
  ev.preventDefault();
  const body = {};
  for (const k of S.dirty) {
    const c = CFG_KEYS.find((x) => x.k === k);
    const input = $('#cfg_' + k);
    const v = fromInput(c, input);
    if (!c.bool && (!Number.isFinite(v) || v < c.min || v > c.max)) {
      input.focus();
      return toast(`${c.label}: phải trong khoảng ${toInput(c, c.min)}–${toInput(c, c.max)}${c.unit ? ' ' + c.unit : ''}`, true);
    }
    body[k] = v;
  }
  const btn = $('#cfgSave');
  setBusy(btn, true);
  try {
    await saveShared(body);
    S.dirty.clear();
    fillCfgForm(true);
  } catch (e) {
    toast(e.status === 403 ? 'Tài khoản không có quyền sửa cấu hình thiết bị' : `Lưu cấu hình thất bại: ${e.message}`, true);
  } finally {
    setBusy(btn, false);
    updateCfgButtons();
  }
}
async function saveCalib(ev) {
  ev.preventDefault();
  const dry = Math.round(Number($('#calDry').value)), wet = Math.round(Number($('#calWet').value));
  if (Math.abs(dry - wet) < 200) return toast(ERR_VI.BAD_CALIB, true);
  const r = await rpc('calibrateSoil', { dry, wet }, ev.submitter);
  if (r) toast(`Đã hiệu chuẩn: khô ${r.dry ?? dry}, ướt ${r.wet ?? wet}`);
}

// ======================= Biểu đồ =======================
const SIX_H = 6 * 3600 * 1000;
function chartParams() { return { key: $('#chartKey').value, range: Number($('#chartRange').value) }; }
async function loadChart() {
  if (!S.dev) return;
  const { key, range } = chartParams();
  const reqId = ++S.chart.reqId;
  const end = Date.now(), start = end - range;
  const base = `/api/plugins/telemetry/DEVICE/${S.dev}/values/timeseries?startTs=${start}&endTs=${end}&orderBy=ASC&useStrictDataTypes=true`;
  try {
    let pts, pump = [];
    if (range <= SIX_H) {
      const r = await api(`${base}&keys=${key},pump_state&agg=NONE&limit=20000`);
      pts = (r[key] || []).map((p) => [p.ts, Number(p.value)]);
      pump = (r.pump_state || []).map((p) => [p.ts, parseVal(p.value) === true]);
      S.chart.agg = false;
    } else {
      const interval = Math.max(60000, Math.round(range / 300));
      const r = await api(`${base}&keys=${key}&agg=AVG&interval=${interval}&limit=1000`);
      pts = (r[key] || []).map((p) => [p.ts, Number(p.value)]);
      S.chart.agg = interval;
    }
    if (reqId !== S.chart.reqId) return;
    pts.sort((a, b) => a[0] - b[0]);
    pump.sort((a, b) => a[0] - b[0]);
    S.chart.pts = pts.filter((p) => Number.isFinite(p[1]));
    S.chart.pump = pump;
    drawChart();
  } catch (e) {
    if (reqId === S.chart.reqId) $('#chart').replaceChildren(el('p', { class: 'muted', text: 'Không tải được biểu đồ: ' + e.message }));
  }
}
function chartLiveAppend() {
  const { key, range } = chartParams();
  if (S.chart.agg) return;
  let changed = false;
  const t = S.tel[key];
  const last = S.chart.pts[S.chart.pts.length - 1];
  if (t && typeof t.v === 'number' && (!last || t.ts > last[0])) { S.chart.pts.push([t.ts, t.v]); changed = true; }
  const ps = S.tel.pump_state;
  const lastP = S.chart.pump[S.chart.pump.length - 1];
  if (ps && (!lastP || ps.ts > lastP[0])) { S.chart.pump.push([ps.ts, ps.v === true]); changed = true; }
  if (!changed) return;
  const min = Date.now() - range;
  while (S.chart.pts.length && S.chart.pts[0][0] < min) S.chart.pts.shift();
  while (S.chart.pump.length > 1 && S.chart.pump[1][0] < min) S.chart.pump.shift();
  throttledDraw();
}
let drawTimer = 0;
function throttledDraw() {
  if (drawTimer) return;
  drawTimer = setTimeout(() => { drawTimer = 0; drawChart(); }, 1000);
}
function niceStep(span, n) {
  const raw = span / n, mag = 10 ** Math.floor(Math.log10(raw)), f = raw / mag;
  return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 5 ? 5 : 10) * mag;
}
function drawChart() {
  const box = $('#chart');
  const { key, range } = chartParams();
  const pts = S.chart.pts;
  if (!pts.length) { box.replaceChildren(el('p', { class: 'muted', text: 'Chưa có dữ liệu trong khoảng thời gian này' })); return; }
  const W = Math.max(280, box.clientWidth), H = box.clientHeight || 230;
  const L = 38, R = 8, T = 8, B = 22;
  const end = Date.now(), start = end - range;
  const pct = key === 'soil_moisture' || key === 'humidity';
  let lo = Math.min(...pts.map((p) => p[1])), hi = Math.max(...pts.map((p) => p[1]));
  if (pct) { lo = 0; hi = 100; }
  else if (key === 'gas_raw') { lo = 0; hi = Math.max(hi, Number(cfg('gas_threshold')) * 1.1); }
  else { const padv = Math.max(1, (hi - lo) * 0.15); lo = Math.floor(lo - padv); hi = Math.ceil(hi + padv); }
  const x = (t) => L + ((t - start) / range) * (W - L - R);
  const y = (v) => T + (1 - (v - lo) / (hi - lo || 1)) * (H - T - B);
  const s = svg('svg', { viewBox: `0 0 ${W} ${H}`, role: 'img', 'aria-label': `Biểu đồ ${$('#chartKey').selectedOptions[0].text}` });

  // vùng bơm chạy
  const pump = S.chart.pump;
  for (let i = 0; i < pump.length; i++) {
    if (!pump[i][1]) continue;
    let j = i;
    while (j + 1 < pump.length && pump[j + 1][1]) j++;
    const t0 = Math.max(start, pump[i][0]);
    const t1 = j + 1 < pump.length ? pump[j + 1][0] : Math.min(end, pump[j][0] + (Number(cfg('telemetry_interval_ms')) || 3000));
    if (t1 > t0) s.append(svg('rect', { class: 'pump', x: x(t0), y: T, width: Math.max(1.5, x(t1) - x(t0)), height: H - T - B }));
    i = j;
  }
  // lưới + trục
  const step = niceStep(hi - lo, 4);
  for (let v = Math.ceil(lo / step) * step; v <= hi + 1e-9; v += step) {
    s.append(svg('line', { class: 'grid-line', x1: L, x2: W - R, y1: y(v), y2: y(v) }));
    const tx = svg('text', { class: 'axis-text', x: L - 6, y: y(v) + 4, 'text-anchor': 'end' });
    tx.textContent = +v.toFixed(1);
    s.append(tx);
  }
  const nT = W < 420 ? 3 : 5;
  for (let i = 0; i <= nT; i++) {
    const t = start + (range * i) / nT;
    const tx = svg('text', { class: 'axis-text', x: x(t), y: H - 6, 'text-anchor': i === 0 ? 'start' : i === nT ? 'end' : 'middle' });
    tx.textContent = fmtTime(t, range > 86400000);
    s.append(tx);
  }
  // đường dữ liệu, ngắt khi mất dữ liệu lâu
  const gap = S.chart.agg ? S.chart.agg * 2.5 : Math.max(60000, (Number(cfg('telemetry_interval_ms')) || 3000) * 4);
  let d = '', area = '', segStart = null, prevT = null, prevX = 0;
  const base = y(lo);
  for (const [t, v] of pts) {
    if (t < start) continue;
    const X = x(t).toFixed(1), Y = y(v).toFixed(1);
    if (prevT === null || t - prevT > gap) {
      if (segStart !== null) area += `L${prevX},${base}L${segStart},${base}Z`;
      d += `M${X},${Y}`; area += `M${X},${base}L${X},${Y}`; segStart = X;
    } else { d += `L${X},${Y}`; area += `L${X},${Y}`; }
    prevT = t; prevX = X;
  }
  if (segStart !== null) area += `L${prevX},${base}L${segStart},${base}Z`;
  s.append(svg('path', { class: 'area', d: area }), svg('path', { class: 'line', d }));
  if (key === 'gas_raw') {
    const ty = y(Number(cfg('gas_threshold')));
    s.append(svg('line', { x1: L, x2: W - R, y1: ty, y2: ty, stroke: 'var(--danger)', 'stroke-dasharray': '4 4' }));
  }
  // con trỏ xem giá trị
  const cursor = svg('g', { visibility: 'hidden' });
  const cl = svg('line', { class: 'grid-line', y1: T, y2: H - B });
  const cd = svg('circle', { class: 'dot', r: 4 });
  const ct = svg('text', { class: 'axis-text', y: T + 12 });
  cursor.append(cl, cd, ct);
  s.append(cursor);
  const unit = { soil_moisture: '%', humidity: '%', temperature: '°C', gas_raw: '' }[key];
  s.addEventListener('pointermove', (e) => {
    const rect = s.getBoundingClientRect();
    const mx = ((e.clientX - rect.left) / rect.width) * W;
    const t = start + ((mx - L) / (W - L - R)) * range;
    let best = null;
    for (const p of pts) if (!best || Math.abs(p[0] - t) < Math.abs(best[0] - t)) best = p;
    if (!best) return;
    const X = x(best[0]), Y = y(best[1]);
    cl.setAttribute('x1', X); cl.setAttribute('x2', X);
    cd.setAttribute('cx', X); cd.setAttribute('cy', Y);
    ct.textContent = `${fmtTime(best[0], range > 86400000)}  ${+best[1].toFixed(1)}${unit}`;
    ct.setAttribute('x', Math.min(X + 6, W - 120));
    cursor.setAttribute('visibility', 'visible');
  });
  s.addEventListener('pointerleave', () => cursor.setAttribute('visibility', 'hidden'));
  box.replaceChildren(s);
}

// ======================= Gắn sự kiện =======================
function bindUi() {
  $('#loginForm').addEventListener('submit', onLogin);
  $('#togglePw').addEventListener('click', () => {
    const p = $('#loginPass');
    const show = p.type === 'password';
    p.type = show ? 'text' : 'password';
    $('#togglePw').textContent = show ? 'Ẩn' : 'Hiện';
  });
  $('#logoutBtn').addEventListener('click', () => logout());
  $('#deviceSelect').addEventListener('change', (e) => selectDevice(e.target.value));
  document.addEventListener('click', (e) => {
    const b = e.target.closest('[data-rpc]');
    if (!b) return;
    rpc(b.dataset.rpc, JSON.parse(b.dataset.params), b);
  });
  $('#cardsReload').addEventListener('click', (e) => loadCards(e.currentTarget));
  $('#cardAdd').addEventListener('click', () => openCard('', true));
  $('#cardForm').addEventListener('submit', submitCard);
  $('#thrForm').addEventListener('submit', submitThr);
  $$('[data-thr]').forEach((b) => b.addEventListener('click', () => openThr(b.dataset.thr)));
  $$('[data-close]').forEach((b) => b.addEventListener('click', () => b.closest('dialog').close()));
  $('#calibForm').addEventListener('submit', saveCalib);
  $$('[data-take]').forEach((b) => b.addEventListener('click', () => {
    const v = tv('soil_raw');
    if (typeof v !== 'number') return toast('Chưa có giá trị soil_raw từ thiết bị', true);
    $('#' + b.dataset.take).value = v;
  }));
  $('#chartKey').addEventListener('change', loadChart);
  $('#chartRange').addEventListener('change', loadChart);
  let rz = 0;
  window.addEventListener('resize', () => { clearTimeout(rz); rz = setTimeout(drawChart, 150); });
  // Cập nhật "x giây trước", trạng thái online
  setInterval(() => { if (S.dev && !$('#appView').hidden) { updateAlerts(); render(); } }, 1000);
  // Biểu đồ dạng trung bình (> 6 giờ) tải lại mỗi 5 phút
  setInterval(() => { if (S.dev && S.chart.agg) loadChart(); }, 300000);
  // Quay lại tab sau khi máy ngủ: làm mới dữ liệu
  document.addEventListener('visibilitychange', async () => {
    if (document.hidden || !S.dev) return;
    try { await loadSnapshot(); onData(null, null); } catch { /* */ }
    if (!S.ws || S.ws.readyState > 1) startWs();
  });
}

(async function main() {
  bindUi();
  S.auth = loadAuth();
  if (!S.auth) return showLogin();
  try {
    await boot();
  } catch (e) {
    if (!S.auth) return;  // logout() đã xử lý
    if (e.status === 0) { showLogin(e.message + ' – bấm Đăng nhập để thử lại.'); return; }  // giữ phiên khi mất mạng tạm thời
    clearAuth(); S.auth = null; showLogin(e.message);
  }
})();
