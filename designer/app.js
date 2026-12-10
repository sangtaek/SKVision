// SKVision designer: a dependency-free single-page app talking to the runtime's REST + SSE API.
'use strict';

// ------------------------------------------------------------------ api
const TOKEN = new URLSearchParams(location.search).get('token');
const withToken = (p) => (TOKEN ? p + (p.includes('?') ? '&' : '?') + 'token=' + encodeURIComponent(TOKEN) : p);
async function api(method, path, body, isRaw) {
  const opt = { method, headers: {} };
  if (TOKEN) opt.headers.Authorization = 'Bearer ' + TOKEN;
  if (body !== undefined) {
    if (isRaw) opt.body = body;
    else { opt.body = JSON.stringify(body); opt.headers['Content-Type'] = 'application/json'; }
  }
  const r = await fetch(path, opt);
  const txt = await r.text();
  let data = null;
  try { data = txt ? JSON.parse(txt) : null; } catch { data = txt; }
  if (!r.ok) { const e = new Error((data && data.error) || r.statusText); e.data = data; throw e; }
  return data;
}

const $ = (id) => document.getElementById(id);
const el = (tag, attrs = {}, ...kids) => {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'class') e.className = v;
    else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else if (v !== undefined && v !== null && v !== false) e.setAttribute(k, v === true ? '' : v);
  }
  for (const k of kids.flat()) if (k !== null && k !== undefined) e.append(k.nodeType ? k : document.createTextNode(String(k)));
  return e;
};
const fmt = (v) => {
  if (v === null || v === undefined) return '—';
  if (typeof v === 'number') return Number.isInteger(v) ? String(v) : v.toFixed(Math.abs(v) >= 100 ? 2 : 3);
  if (typeof v === 'boolean') return v ? 'true' : 'false';
  if (typeof v === 'object') {
    if ('x' in v && 'y' in v && Object.keys(v).length <= 4) return `(${fmt(v.x)}, ${fmt(v.y)}${v.angle !== undefined ? ', ' + fmt(v.angle) + '°' : ''})`;
    if (Array.isArray(v)) return `[${v.length}]`;
    return JSON.stringify(v).slice(0, 60);
  }
  return String(v);
};
const deg = (d) => (d * Math.PI) / 180;

// ---------------------------------------------------------------- state
const S = {
  tools: {}, toolList: [], job: null, sel: null, selBranch: null, result: null,
  img: new Image(), imgW: 0, imgH: 0, view: { s: 1, ox: 0, oy: 0 }, drag: null, train: null, hover: null,
  applyTimer: null, info: {},
};
const FLOW = [
  { type: 'if', label: 'If / else', make: () => ({ type: 'if', condition: 'true', then: [], else: [] }) },
  { type: 'for', label: 'For loop', make: () => ({ type: 'for', var: 'i', from: '0', to: '3', body: [] }) },
  { type: 'while', label: 'While loop', make: () => ({ type: 'while', condition: 'false', maxIterations: 100, body: [] }) },
  { type: 'set', label: 'Set variable', make: () => ({ type: 'set', var: 'x', expr: '0' }) },
  { type: 'fail', label: 'Fail', make: () => ({ type: 'fail', condition: 'true', message: 'failed' }) },
];

// ---------------------------------------------------------- job helpers
function walk(steps, fn, parent = null, key = null) {
  (steps || []).forEach((s, i) => {
    fn(s, steps, i, parent, key);
    if (s.type === 'if') { walk(s.then, fn, s, 'then'); walk(s.else, fn, s, 'else'); }
    if (s.type === 'for' || s.type === 'while') walk(s.body, fn, s, 'body');
  });
}
function findParent(step) {
  let out = null;
  walk(S.job.steps, (s, arr, i) => { if (s === step) out = { arr, i }; });
  return out;
}
function allIds() { const ids = new Set(); walk(S.job.steps, (s) => s.id && ids.add(s.id)); return ids; }
function newId(base) {
  base = base.charAt(0).toLowerCase() + base.slice(1);
  const ids = allIds();
  for (let n = 1; ; n++) { const id = base + n; if (!ids.has(id)) return id; }
}
function stepResult(id) {
  if (!S.result || !S.result.steps) return null;
  let r = null;
  for (const s of S.result.steps) if (s.id === id) r = s;
  return r;
}
function previousFinder(step) {
  let last = null, done = false;
  walk(S.job.steps, (s) => { if (s === step) done = true; if (!done && s.tool === 'FindShape') last = s; });
  return last;
}

// The fixture transform of a step from the last result: {x, y, angle(deg), scale}.
function fixtureOf(step) {
  const f = step.params && step.params.fixture;
  if (typeof f !== 'string') return null;
  const m = f.match(/^=\s*([A-Za-z_]\w*)\.fixture\s*$/);
  if (!m) return null;
  const r = stepResult(m[1]);
  return r && r.outputs && r.outputs.fixture && r.outputs.fixture.type === 'transform' ? r.outputs.fixture : null;
}
const T = {
  apply(f, p) { if (!f) return p; const c = Math.cos(deg(f.angle)) * f.scale, s = Math.sin(deg(f.angle)) * f.scale; return { x: c * p.x - s * p.y + f.x, y: s * p.x + c * p.y + f.y }; },
  inv(f, p) { if (!f) return p; const dx = p.x - f.x, dy = p.y - f.y, c = Math.cos(deg(f.angle)) / f.scale, s = Math.sin(deg(f.angle)) / f.scale; return { x: c * dx + s * dy, y: -s * dx + c * dy }; },
};

// ---------------------------------------------------------------- init
async function init() {
  S.info = await api('GET', '/api/info');
  const tools = await api('GET', '/api/tools');
  S.toolList = tools;
  for (const t of tools) S.tools[t.name] = t;
  renderToolbox();
  S.job = await api('GET', '/api/job');
  await refreshJobFiles();
  renderAll();
  S.img.onload = () => { const first = !S.imgW; S.imgW = S.img.naturalWidth; S.imgH = S.img.naturalHeight; if (first || S.fitNext) { fit(); S.fitNext = false; } draw(); };
  try { S.result = await api('GET', '/api/result/last'); } catch { S.result = null; }
  loadImage();
  if (S.result) showResult(S.result);
  connectEvents();
  renderCameraForm();
  refreshStatus();
  setInterval(() => { if ($('tabPlc').classList.contains('active')) refreshPlc(); }, 500);
}

function loadImage(runId) { S.img.src = withToken(runId ? `/api/image/${runId}.png` : `/api/image/last.png?t=${Date.now()}`); }

function connectEvents() {
  const es = new EventSource(withToken('/api/events'));
  es.addEventListener('result', (e) => {
    const r = JSON.parse(e.data);
    S.result = r;
    showResult(r);
    loadImage();
    if (!r.live) refreshHistory();
  });
  es.addEventListener('status', () => refreshStatus());
  es.addEventListener('error', (e) => { if (e.data) setVerdict('error', JSON.parse(e.data).message); });
}

// ---------------------------------------------------------------- toolbox
function renderToolbox() {
  const box = $('toolbox');
  box.innerHTML = '';
  const cats = {};
  for (const t of S.toolList) (cats[t.category] = cats[t.category] || []).push(t);
  for (const c of ['Locate', 'Measure', 'Inspect', 'Image', 'Logic']) {
    if (!cats[c]) continue;
    box.append(el('div', { class: 'cat' }, c));
    for (const t of cats[c]) box.append(el('button', { class: 'toolitem', title: t.description, onclick: () => addTool(t.name) }, t.name));
  }
  const fb = $('flowbox');
  for (const f of FLOW) fb.append(el('button', { class: 'toolitem', onclick: () => insertStep(Object.assign({ id: newId(f.type) }, f.make())) }, f.label));
}

function addTool(name) {
  const d = S.tools[name];
  const params = {};
  const cx = S.imgW ? Math.round(S.imgW / 2) : 200, cy = S.imgH ? Math.round(S.imgH / 2) : 200;
  for (const p of d.params) {
    if (p.name === 'image') continue;
    if (p.type === 'rect' && p.default) params[p.name] = { cx, cy, length: 80, width: 24, angle: 0 };
    else if (p.type === 'segment') params[p.name] = { x1: cx - 80, y1: cy, x2: cx + 80, y2: cy };
    else if (p.type === 'circle') params[p.name] = { x: cx, y: cy, radius: 50 };
    else if (p.type === 'model') params[p.name] = Object.keys(S.job.models || {})[0] || 'part';
    else if (p.default !== null && p.default !== undefined && p.type !== 'fixture') params[p.name] = p.default;
  }
  if (d.params.some((p) => p.name === 'fixture')) {
    const f = previousFinder(S.sel || {});
    const any = f || (() => { let l = null; walk(S.job.steps, (s) => { if (s.tool === 'FindShape') l = s; }); return l; })();
    if (any) params.fixture = `=${any.id}.fixture`;
  }
  insertStep({ id: newId(name), tool: name, params });
}

function insertStep(step) {
  if (S.selBranch) S.selBranch.step[S.selBranch.key].push(step);
  else if (S.sel && (S.sel.type === 'for' || S.sel.type === 'while')) S.sel.body.push(step);
  else if (S.sel && S.sel.type === 'if') S.sel.then.push(step);
  else if (S.sel) { const p = findParent(S.sel); p.arr.splice(p.i + 1, 0, step); }
  else S.job.steps.push(step);
  S.sel = step;
  S.selBranch = null;
  jobChanged();
}

// ------------------------------------------------------------------ tree
function renderTree() {
  const tree = $('tree');
  tree.innerHTML = '';
  const build = (steps, container) => {
    for (const s of steps) {
      const r = s.id ? stepResult(s.id) : null;
      const dot = el('span', { class: 'dot' + (r ? (r.pass === false ? ' fail' : ' pass') : '') });
      let label;
      if (s.type === 'if') label = [el('span', { class: 'kw' }, 'if'), ' ', s.condition];
      else if (s.type === 'for') label = [el('span', { class: 'kw' }, 'for'), ` ${s.var} = ${s.from ?? 0} .. ${s.to}`];
      else if (s.type === 'while') label = [el('span', { class: 'kw' }, 'while'), ' ', s.condition];
      else if (s.type === 'set') label = [el('span', { class: 'kw' }, 'set'), ` ${s.var} = ${s.expr}`];
      else if (s.type === 'fail') label = [el('span', { class: 'kw' }, 'fail'), s.condition ? ' if ' + s.condition : ''];
      else label = [s.id];
      const node = el('div', { class: 'node' + (S.sel === s ? ' sel' : '') + (s.enabled === false ? ' disabled' : ''), onclick: (e) => { e.stopPropagation(); S.sel = s; S.selBranch = null; renderTree(); renderProps(); draw(); } },
        dot, el('span', {}, label), el('span', { class: 'kind' }, s.tool || ''));
      container.append(node);
      const branch = (key, title) => {
        const lab = el('div', { class: 'branch' + (S.selBranch && S.selBranch.step === s && S.selBranch.key === key ? ' sel' : ''), title: 'Click, then add a tool to put it here', onclick: (e) => { e.stopPropagation(); S.sel = null; S.selBranch = { step: s, key }; renderTree(); renderProps(); } }, title);
        const kids = el('div', { class: 'children' });
        container.append(lab, kids);
        build(s[key] || [], kids);
      };
      if (s.type === 'if') { branch('then', 'then'); branch('else', 'else'); }
      if (s.type === 'for' || s.type === 'while') branch('body', 'do');
    }
  };
  build(S.job.steps, tree);
  if (!S.job.steps.length) tree.append(el('p', { class: 'hint' }, 'Empty job. Add a FindShape tool from the toolbox to start.'));
}

function moveSel(d) {
  if (!S.sel) return;
  const p = findParent(S.sel);
  const j = p.i + d;
  if (j < 0 || j >= p.arr.length) return;
  [p.arr[p.i], p.arr[j]] = [p.arr[j], p.arr[p.i]];
  jobChanged();
}

// ------------------------------------------------------------ properties
function valueToText(v) { return v === null || v === undefined ? '' : typeof v === 'object' ? JSON.stringify(v) : String(v); }
function textToValue(t, type) {
  t = t.trim();
  if (t === '') return null;
  if (t.startsWith('=')) return t;
  if (['number', 'int'].includes(type)) { const n = Number(t); return Number.isFinite(n) ? n : '=' + t; }
  if (['any', 'fixture', 'image', 'line', 'expr'].includes(type)) return t.startsWith('=') ? t : '=' + t;
  return t;
}

function field(label, input, desc) {
  return el('div', { class: 'field' }, el('label', {}, label), input, desc ? el('div', { class: 'desc' }, desc) : null);
}
function textInput(value, onchange, cls) {
  const i = el('input', { value: valueToText(value), class: (typeof value === 'string' && value.startsWith('=')) ? 'expr ' + (cls || '') : cls || '', spellcheck: 'false' });
  i.addEventListener('change', () => onchange(i.value));
  return i;
}

function renderProps() {
  const box = $('props');
  box.innerHTML = '';
  const s = S.sel;
  $('propsTitle').textContent = s ? `Properties: ${s.id || s.type}` : 'Properties';
  if (!s) {
    box.append(el('p', { class: 'hint' }, S.selBranch ? `Adding to the "${S.selBranch.key}" branch.` : 'Select a step in the job tree.'));
    return;
  }
  const set = (obj, k) => (txt) => { obj[k] = txt; jobChanged(); };
  if (s.id !== undefined || !s.type || s.type === 'tool') {
    box.append(field('Id', textInput(s.id, (v) => { s.id = v.trim(); jobChanged(); }), 'Outputs are available as ' + (s.id || 'id') + '.<name>'));
  }
  if (s.type === 'if') box.append(field('Condition', textInput(s.condition, set(s, 'condition'), 'expr'), 'e.g. find.found && find.score > 0.8'));
  if (s.type === 'while') {
    box.append(field('Condition', textInput(s.condition, set(s, 'condition'), 'expr')));
    box.append(field('Max iterations', textInput(s.maxIterations, (v) => { s.maxIterations = Number(v) || 100; jobChanged(); })));
  }
  if (s.type === 'for') {
    box.append(field('Variable', textInput(s.var, set(s, 'var'))));
    box.append(field('From', textInput(s.from, set(s, 'from'), 'expr')));
    box.append(field('To (exclusive)', textInput(s.to, set(s, 'to'), 'expr'), 'e.g. find.count'));
  }
  if (s.type === 'set') {
    box.append(field('Variable', textInput(s.var, set(s, 'var'))));
    box.append(field('Expression', textInput(s.expr, set(s, 'expr'), 'expr'), 'e.g. append(widths, cal.width)'));
  }
  if (s.type === 'fail') {
    box.append(field('Condition', textInput(s.condition, set(s, 'condition'), 'expr')));
    box.append(field('Message', textInput(s.message, set(s, 'message'))));
  }
  if (!s.tool) return;
  const d = S.tools[s.tool];
  if (!d) { box.append(el('p', { class: 'problems' }, 'Unknown tool ' + s.tool)); return; }
  box.append(el('p', { class: 'hint', style: 'margin:4px 0' }, d.description));
  s.params = s.params || {};
  for (const p of d.params) {
    if (p.name === 'image' && s.params.image === undefined) {
      box.append(field('image', textInput('=image', (v) => { s.params.image = textToValue(v, 'image'); jobChanged(); }, 'expr')));
      continue;
    }
    const v = s.params[p.name];
    const change = (txt) => { const nv = textToValue(txt, p.type); if (nv === null) delete s.params[p.name]; else s.params[p.name] = nv; jobChanged(); };
    let input;
    if (p.type === 'enum' && !(typeof v === 'string' && v.startsWith('='))) {
      input = el('select', { onchange: (e) => { s.params[p.name] = e.target.value; jobChanged(); } }, p.options.map((o) => el('option', { value: o, selected: (v ?? p.default) === o }, o)));
    } else if (p.type === 'bool') {
      input = el('input', { type: 'checkbox', checked: !!(v ?? p.default), onchange: (e) => { s.params[p.name] = e.target.checked; jobChanged(); } });
    } else if (['rect', 'segment', 'circle', 'box'].includes(p.type) && v && typeof v === 'object') {
      input = el('div', { class: 'sub' }, Object.keys(v).map((k) => el('label', {}, el('span', {}, k), textInput(v[k], (t) => { v[k] = textToValue(t, 'number') ?? 0; jobChanged(); }))));
      if (p.default === null) input.append(el('button', { onclick: () => { delete s.params[p.name]; jobChanged(); } }, 'remove'));
    } else if (['rect', 'box'].includes(p.type) && v === undefined && p.default === null) {
      const cx = Math.round(S.imgW / 2 || 200), cy = Math.round(S.imgH / 2 || 200);
      input = el('button', { onclick: () => { s.params[p.name] = p.type === 'box' ? { x: cx - 100, y: cy - 100, width: 200, height: 200 } : { cx, cy, length: 120, width: 80, angle: 0 }; jobChanged(); } }, '+ add region');
    } else {
      input = textInput(v ?? (p.default === null ? '' : p.default), change, v === undefined ? 'muted' : '');
    }
    const lab = p.name + (p.type === 'fixture' ? ' (fixture)' : '');
    const f = field(lab, input, p.description);
    if (p.type === 'model') f.append(el('button', { style: 'margin-top:4px', onclick: () => startTrain(s) }, 'Train model from image…'));
    box.append(f);
  }
  box.append(field('Pass condition', textInput(s.pass || '', (t) => { if (t.trim()) s.pass = t.trim(); else delete s.pass; jobChanged(); }, 'expr'),
    'Empty = pass when found. e.g. abs(' + s.id + '.width - 12) <= 0.5'));
  const r = stepResult(s.id);
  if (r && r.outputs) {
    const t = el('table', { class: 'grid' }, el('tr', {}, el('th', {}, 'Output'), el('th', {}, 'Value')));
    for (const [k, v] of Object.entries(r.outputs)) if (!Array.isArray(v) || v.length < 6) t.append(el('tr', {}, el('td', {}, `${s.id}.${k}`), el('td', {}, fmt(v))));
    if (r.error) t.append(el('tr', {}, el('td', {}, 'error'), el('td', { class: 'ng' }, r.error)));
    box.append(el('h3', {}, 'Last result'), t);
  }
}

// ------------------------------------------------------------ job sync
function renderAll() {
  $('jobName').value = S.job.name || '';
  renderTree();
  renderProps();
  renderOutputs();
  $('varsEditor').value = JSON.stringify(S.job.variables || {}, null, 2);
  draw();
}
function jobChanged() {
  renderTree();
  renderProps();
  draw();
  clearTimeout(S.applyTimer);
  S.applyTimer = setTimeout(applyJob, 350);
}
async function applyJob(runAfter = true) {
  clearTimeout(S.applyTimer);
  $('problems').textContent = '';
  try {
    await api('PUT', '/api/job', S.job);
    if (runAfter) await api('POST', '/api/run').catch(() => {});
    return true;
  } catch (e) {
    $('problems').textContent = (e.data && e.data.problems ? e.data.problems.join('\n') : e.message);
    return false;
  }
}

function renderOutputs() {
  const t = $('outputsTable');
  t.innerHTML = '';
  t.append(el('tr', {}, el('th', {}, '#'), el('th', {}, 'Name'), el('th', {}, 'Expression'), el('th', {}, 'Value'), el('th', {})));
  S.job.outputs = S.job.outputs || [];
  S.job.outputs.forEach((o, i) => {
    const val = S.result && S.result.outputs && S.result.outputs[i] ? fmt(S.result.outputs[i].value) : '';
    t.append(el('tr', {}, el('td', {}, i), el('td', {}, textInput(o.name, (v) => { o.name = v; jobChanged(); })),
      el('td', {}, textInput(o.expr, (v) => { o.expr = v; jobChanged(); }, 'expr')), el('td', {}, val),
      el('td', {}, el('button', { onclick: () => { S.job.outputs.splice(i, 1); renderOutputs(); jobChanged(); } }, '✕'))));
  });
}

// --------------------------------------------------------------- results
function setVerdict(kind, text) {
  const v = $('verdict');
  v.className = 'verdict ' + kind;
  v.textContent = text;
}
function showResult(r) {
  if (!r || r.runId === undefined) return;
  setVerdict(r.error ? 'error' : r.pass ? 'pass' : 'fail', r.error ? 'ERROR' : r.pass ? 'PASS' : 'FAIL');
  $('timing').textContent = `${r.timeMs.toFixed(1)} ms · run ${r.runId}${r.live ? ' · live' : ''}`;
  const outs = el('table', { class: 'grid' }, el('tr', {}, el('th', {}, 'Output'), el('th', {}, 'Value')));
  for (const o of r.outputs || []) outs.append(el('tr', {}, el('td', {}, o.name), el('td', {}, fmt(o.value))));
  const steps = el('table', { class: 'grid' }, el('tr', {}, el('th', {}, 'Step'), el('th', {}, 'Result'), el('th', {}, 'ms'), el('th', {}, 'Details')));
  for (const s of r.steps || []) {
    let res, det = '';
    if (s.tool) {
      res = el('span', { class: s.pass ? 'ok' : 'ng' }, s.pass ? 'pass' : 'fail');
      det = s.error ? s.error : Object.entries(s.outputs || {}).filter(([k, v]) => !['pass', 'found'].includes(k) && typeof v !== 'object').slice(0, 4).map(([k, v]) => `${k}=${fmt(v)}`).join('  ');
    } else res = el('span', { class: 'kw' }, s.type + (s.value !== undefined ? ` → ${s.value}` : s.iterations !== undefined ? ` ×${s.iterations}` : ''));
    if (s.type === 'fail') det = s.message;
    steps.append(el('tr', { class: S.sel && S.sel.id === s.id ? 'sel' : '' }, el('td', {}, s.id + (s.iteration ? ` [${s.iteration}]` : '')), el('td', {}, res), el('td', {}, s.ms !== undefined ? s.ms.toFixed(2) : ''), el('td', {}, det)));
  }
  const box = $('results');
  box.innerHTML = '';
  if (r.errorMessage) box.append(el('p', { class: r.error ? 'err' : 'ng' }, r.errorMessage));
  box.append(el('div', { class: 'cols' }, el('div', {}, outs), el('div', {}, steps)));
  renderTree();
  renderOutputs();
  if (S.sel && S.sel.tool) renderProps();
  draw();
}

async function refreshHistory() {
  const h = await api('GET', '/api/history');
  const t = $('history');
  t.innerHTML = '';
  t.append(el('tr', {}, el('th', {}, 'Run'), el('th', {}, 'Result'), el('th', {}, 'Part'), el('th', {}, 'ms'), el('th', {}, 'Outputs')));
  for (const r of h) {
    t.append(el('tr', { style: 'cursor:pointer', onclick: () => { loadImage(r.runId); } },
      el('td', {}, r.runId), el('td', { class: r.error ? 'err' : r.pass ? 'ok' : 'ng' }, r.error ? 'error' : r.pass ? 'pass' : 'fail'),
      el('td', {}, r.partId || ''), el('td', {}, r.timeMs.toFixed(1)), el('td', {}, (r.outputs || []).map((o) => `${o.name}=${fmt(o.value)}`).join('  '))));
  }
}

// ------------------------------------------------------------- PLC / camera
async function refreshPlc() {
  const p = await api('GET', '/api/plc');
  const box = $('plcStatus');
  box.innerHTML = '';
  for (const k of ['online', 'ready', 'busy', 'done', 'pass', 'fail', 'error']) {
    const name = k[0].toUpperCase() + k.slice(1);
    box.append(el('span', { class: 'bit ' + name + (p.status[k] ? ' on' : '') }, name));
  }
  box.append(el('div', { style: 'width:100%' }, `ErrorCode ${p.status.errorCode} · TriggerCount ${p.status.triggerCount} · ActiveJob ${p.status.activeJob} · Part "${p.status.partId}"`));
  const t = $('plcResults');
  t.innerHTML = '';
  t.append(el('tr', {}, el('th', {}, '#'), el('th', {}, 'Name'), el('th', {}, 'Value')));
  p.results.forEach((r, i) => t.append(el('tr', {}, el('td', {}, i), el('td', {}, r.name), el('td', {}, fmt(r.value)))));
}
async function plcPulse(key) {
  const base = { jobNumber: Number($('plcJob').value) || 0, partId: $('plcPart').value };
  await api('POST', '/api/plc/control', Object.assign({}, base, { [key]: true }));
  setTimeout(() => api('POST', '/api/plc/control', Object.assign({}, base, { [key]: false })).then(refreshPlc), 150);
}

async function renderCameraForm() {
  const c = await api('GET', '/api/camera');
  const f = $('cameraForm');
  f.innerHTML = '';
  const sel = (k, opts) => el('select', { id: 'cam_' + k }, opts.map((o) => el('option', { value: o, selected: c[k] === o }, o)));
  const inp = (k) => el('input', { id: 'cam_' + k, value: c[k] });
  f.append(el('div', { class: 'plcgrid' },
    el('div', {}, field('Camera type', sel('type', S.info.cameraTypes || ['sim'])), field('Source', inp('source'), 'Folder path, or Basler serial number (empty = first camera)'),
      field('Trigger', sel('trigger', ['software', 'hardware', 'freerun']), 'hardware = exposure starts on the trigger line; freerun = live')),
    el('div', {}, field('Trigger line', inp('triggerLine')), field('Trigger activation', sel('triggerActivation', ['RisingEdge', 'FallingEdge'])),
      field('Exposure (µs)', inp('exposureUs')), field('Gain', inp('gain'))),
    el('div', {}, field('Simulator: hardware pulse interval (ms)', inp('simTriggerIntervalMs')), field('Simulator: defect rate 0..1', inp('simDefectRate')), el('div', { id: 'camStatus', class: 'hint' }))));
}
async function applyCamera() {
  const g = (k) => $('cam_' + k).value;
  const body = { type: g('type'), source: g('source'), trigger: g('trigger'), triggerLine: g('triggerLine'), triggerActivation: g('triggerActivation'),
    exposureUs: Number(g('exposureUs')), gain: Number(g('gain')), simTriggerIntervalMs: Number(g('simTriggerIntervalMs')), simDefectRate: Number(g('simDefectRate')) };
  try { await api('PUT', '/api/camera', body); $('camMsg').textContent = 'Applied.'; $('camMsg').className = 'msg'; setTimeout(refreshStatus, 400); }
  catch (e) { $('camMsg').textContent = e.message; $('camMsg').className = 'msg err'; }
}
async function refreshStatus() {
  const s = await api('GET', '/api/status');
  $('online').checked = s.online;
  const cs = $('camStatus');
  if (cs) cs.textContent = s.cameraError ? 'Camera error: ' + s.cameraError : s.cameraDescription;
}
async function refreshJobFiles() {
  const files = await api('GET', '/api/jobs');
  $('jobFiles').innerHTML = '';
  for (const f of files) $('jobFiles').append(el('option', { value: f }, f));
}

// ---------------------------------------------------------------- viewer
const canvas = $('canvas');
const ctx = canvas.getContext('2d');
function fit() {
  const r = canvas.getBoundingClientRect();
  if (!S.imgW) return;
  const s = Math.min(r.width / S.imgW, r.height / S.imgH) * 0.98;
  S.view = { s, ox: (r.width - S.imgW * s) / 2, oy: (r.height - S.imgH * s) / 2 };
}
const toImg = (sx, sy) => ({ x: (sx - S.view.ox) / S.view.s - 0.5, y: (sy - S.view.oy) / S.view.s - 0.5 });
const toScr = (p) => ({ x: (p.x + 0.5) * S.view.s + S.view.ox, y: (p.y + 0.5) * S.view.s + S.view.oy });

function resizeCanvas() {
  const r = canvas.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
  canvas.width = Math.round(r.width * dpr);
  canvas.height = Math.round(r.height * dpr);
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
}

const COLORS = { region: '#4cc9f0', edge: '#ffd43b', contour: null, origin: null, result: null, blob: '#f5a524' };
function strokeFor(item, selected) {
  const pass = item.pass !== false;
  const base = COLORS[item.role] || (pass ? '#2fbf71' : '#e5484d');
  return { color: base, alpha: selected ? 1 : 0.55, width: selected ? 2 : 1.25 };
}
function rectCorners(cx, cy, len, wid, angDeg) {
  const a = deg(angDeg), u = { x: Math.cos(a) * len / 2, y: Math.sin(a) * len / 2 }, v = { x: -Math.sin(a) * wid / 2, y: Math.cos(a) * wid / 2 };
  return [[-1, -1], [1, -1], [1, 1], [-1, 1]].map(([i, j]) => ({ x: cx + i * u.x + j * v.x, y: cy + i * u.y + j * v.y }));
}
function drawItem(g, selected) {
  const st = strokeFor(g, selected);
  ctx.globalAlpha = st.alpha;
  ctx.strokeStyle = ctx.fillStyle = st.color;
  ctx.lineWidth = st.width;
  ctx.setLineDash(g.role === 'region' ? [4, 3] : []);
  ctx.beginPath();
  if (g.t === 'points') {
    const r = Math.max(1, Math.min(2.5, S.view.s * 0.8));
    for (const [x, y] of g.pts) { const p = toScr({ x, y }); ctx.moveTo(p.x + r, p.y); ctx.arc(p.x, p.y, r, 0, 2 * Math.PI); }
    ctx.fill();
  } else if (g.t === 'line') {
    const a = toScr({ x: g.x1, y: g.y1 }), b = toScr({ x: g.x2, y: g.y2 });
    ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke();
  } else if (g.t === 'circle') {
    const c = toScr(g);
    ctx.arc(c.x, c.y, g.r * S.view.s, 0, 2 * Math.PI); ctx.stroke();
  } else if (g.t === 'rect') {
    const cs = rectCorners(g.cx, g.cy, g.length, g.width, g.angle).map(toScr);
    ctx.moveTo(cs[0].x, cs[0].y); cs.slice(1).forEach((p) => ctx.lineTo(p.x, p.y)); ctx.closePath(); ctx.stroke();
  } else if (g.t === 'cross') {
    const a = deg(g.angle), c = toScr(g), s = g.size * S.view.s / 2;
    for (const t of [a, a + Math.PI / 2]) { ctx.moveTo(c.x - Math.cos(t) * s, c.y - Math.sin(t) * s); ctx.lineTo(c.x + Math.cos(t) * s, c.y + Math.sin(t) * s); }
    ctx.stroke();
  }
  ctx.setLineDash([]);
  ctx.globalAlpha = 1;
}

// Editable shapes of the selected step: [{param, kind, get(), handles[]}] in image coordinates.
function editables() {
  const s = S.sel;
  if (!s || !s.tool || !s.params) return [];
  const d = S.tools[s.tool];
  if (!d) return [];
  const fx = fixtureOf(s);
  const out = [];
  for (const p of d.params) {
    const v = s.params[p.name];
    if (!v || typeof v !== 'object') continue;
    if (Object.values(v).some((x) => typeof x !== 'number')) continue;  // expressions: not draggable
    const fa = fx ? fx.angle : 0, fs = fx ? fx.scale : 1;
    if (p.type === 'rect') {
      const c = T.apply(fx, { x: v.cx, y: v.cy }), a = deg(v.angle + fa);
      const u = { x: Math.cos(a), y: Math.sin(a) }, w = { x: -Math.sin(a), y: Math.cos(a) };
      out.push({ v, kind: 'rect', fx, shape: { cx: c.x, cy: c.y, length: v.length * fs, width: v.width * fs, angle: v.angle + fa },
        handles: [{ id: 'move', ...c }, { id: 'len', x: c.x + u.x * v.length * fs / 2, y: c.y + u.y * v.length * fs / 2 }, { id: 'wid', x: c.x + w.x * v.width * fs / 2, y: c.y + w.y * v.width * fs / 2 }] });
    } else if (p.type === 'segment') {
      const a = T.apply(fx, { x: v.x1, y: v.y1 }), b = T.apply(fx, { x: v.x2, y: v.y2 });
      out.push({ v, kind: 'segment', fx, a, b, handles: [{ id: 'p1', ...a }, { id: 'p2', ...b }, { id: 'move', x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 }] });
    } else if (p.type === 'circle') {
      const c = T.apply(fx, { x: v.x, y: v.y });
      out.push({ v, kind: 'circle', fx, c, r: v.radius * fs, handles: [{ id: 'move', ...c }, { id: 'rad', x: c.x + v.radius * fs, y: c.y }] });
    } else if (p.type === 'box') {
      out.push({ v, kind: 'box', fx: null, handles: [{ id: 'move', x: v.x + v.width / 2, y: v.y + v.height / 2 }, { id: 'corner', x: v.x + v.width, y: v.y + v.height }] });
    }
  }
  return out;
}

function draw() {
  resizeCanvas();
  const r = canvas.getBoundingClientRect();
  ctx.clearRect(0, 0, r.width, r.height);
  if (S.imgW) {
    ctx.imageSmoothingEnabled = S.view.s < 1;
    ctx.drawImage(S.img, S.view.ox, S.view.oy, S.imgW * S.view.s, S.imgH * S.view.s);
  }
  const selId = S.sel && S.sel.id;
  const gs = (S.result && S.result.graphics) || [];
  const showAll = $('showAll').checked;
  for (const g of gs) if (showAll || g.step === selId) drawItem(g, g.step === selId || !selId);
  // Editable regions of the selected step.
  for (const e of editables()) {
    ctx.strokeStyle = '#fff';
    ctx.lineWidth = 1.5;
    ctx.setLineDash([6, 4]);
    ctx.beginPath();
    if (e.kind === 'rect') { const cs = rectCorners(e.shape.cx, e.shape.cy, e.shape.length, e.shape.width, e.shape.angle).map(toScr); ctx.moveTo(cs[0].x, cs[0].y); cs.slice(1).forEach((p) => ctx.lineTo(p.x, p.y)); ctx.closePath(); }
    if (e.kind === 'segment') { const a = toScr(e.a), b = toScr(e.b); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); }
    if (e.kind === 'circle') { const c = toScr(e.c); ctx.arc(c.x, c.y, e.r * S.view.s, 0, 2 * Math.PI); }
    if (e.kind === 'box') { const a = toScr({ x: e.v.x, y: e.v.y }); ctx.rect(a.x, a.y, e.v.width * S.view.s, e.v.height * S.view.s); }
    ctx.stroke();
    ctx.setLineDash([]);
    for (const h of e.handles) {
      const p = toScr(h);
      ctx.fillStyle = h.id === 'move' ? '#fff' : '#3b8eea';
      ctx.fillRect(p.x - 4, p.y - 4, 8, 8);
    }
  }
  if (S.train && S.train.b) {
    const a = toScr(S.train.a), b = toScr(S.train.b);
    ctx.strokeStyle = '#f5a524'; ctx.lineWidth = 2; ctx.strokeRect(a.x, a.y, b.x - a.x, b.y - a.y);
  }
}

function hitHandle(sx, sy) {
  for (const e of editables()) for (const h of e.handles) { const p = toScr(h); if (Math.abs(p.x - sx) <= 6 && Math.abs(p.y - sy) <= 6) return { e, h }; }
  return null;
}
const r1 = (x) => Math.round(x * 10) / 10;
function dragTo(e, h, p, start) {
  const v = e.v;
  const q = T.inv(e.fx, p);  // pointer in teach coordinates
  if (e.kind === 'rect') {
    if (h.id === 'move') { v.cx = r1(q.x - start.dx); v.cy = r1(q.y - start.dy); }
    else if (h.id === 'len') { const dx = q.x - v.cx, dy = q.y - v.cy; v.length = r1(Math.max(4, 2 * Math.hypot(dx, dy))); v.angle = r1((Math.atan2(dy, dx) * 180) / Math.PI); }
    else if (h.id === 'wid') { const a = deg(v.angle), d = (q.x - v.cx) * -Math.sin(a) + (q.y - v.cy) * Math.cos(a); v.width = r1(Math.max(2, 2 * Math.abs(d))); }
  } else if (e.kind === 'segment') {
    if (h.id === 'p1') { v.x1 = r1(q.x); v.y1 = r1(q.y); }
    else if (h.id === 'p2') { v.x2 = r1(q.x); v.y2 = r1(q.y); }
    else { const mx = (v.x1 + v.x2) / 2, my = (v.y1 + v.y2) / 2, dx = q.x - start.dx - mx, dy = q.y - start.dy - my; v.x1 = r1(v.x1 + dx); v.x2 = r1(v.x2 + dx); v.y1 = r1(v.y1 + dy); v.y2 = r1(v.y2 + dy); }
  } else if (e.kind === 'circle') {
    if (h.id === 'move') { v.x = r1(q.x - start.dx); v.y = r1(q.y - start.dy); }
    else v.radius = r1(Math.max(2, Math.hypot(q.x - v.x, q.y - v.y)));
  } else if (e.kind === 'box') {
    if (h.id === 'move') { v.x = Math.round(p.x - v.width / 2); v.y = Math.round(p.y - v.height / 2); }
    else { v.width = Math.max(8, Math.round(p.x - v.x)); v.height = Math.max(8, Math.round(p.y - v.y)); }
  }
}

canvas.addEventListener('mousedown', (ev) => {
  const r = canvas.getBoundingClientRect(), sx = ev.clientX - r.left, sy = ev.clientY - r.top;
  if (S.train) { S.train.a = toImg(sx, sy); S.train.b = null; S.drag = { kind: 'train' }; return; }
  const hit = ev.button === 0 ? hitHandle(sx, sy) : null;
  if (hit) {
    const q = T.inv(hit.e.fx, toImg(sx, sy)), v = hit.e.v;
    let dx = 0, dy = 0;
    if (hit.e.kind === 'rect') { dx = q.x - v.cx; dy = q.y - v.cy; }
    if (hit.e.kind === 'circle') { dx = q.x - v.x; dy = q.y - v.y; }
    if (hit.e.kind === 'segment') { dx = q.x - (v.x1 + v.x2) / 2; dy = q.y - (v.y1 + v.y2) / 2; }
    S.drag = { kind: 'handle', e: hit.e, h: hit.h, start: { dx, dy } };
  } else S.drag = { kind: 'pan', sx, sy, ox: S.view.ox, oy: S.view.oy };
});
window.addEventListener('mousemove', (ev) => {
  const r = canvas.getBoundingClientRect(), sx = ev.clientX - r.left, sy = ev.clientY - r.top;
  const p = toImg(sx, sy);
  if (S.imgW && sx >= 0 && sy >= 0 && sx < r.width && sy < r.height) $('viewerInfo').textContent = `x ${p.x.toFixed(1)}  y ${p.y.toFixed(1)}  ·  ${S.imgW}×${S.imgH}  ·  zoom ${(S.view.s * 100).toFixed(0)}%`;
  if (!S.drag) return;
  if (S.drag.kind === 'pan') { S.view.ox = S.drag.ox + sx - S.drag.sx; S.view.oy = S.drag.oy + sy - S.drag.sy; draw(); }
  else if (S.drag.kind === 'handle') { dragTo(S.drag.e, S.drag.h, p, S.drag.start); draw(); }
  else if (S.drag.kind === 'train') { S.train.b = p; draw(); }
});
window.addEventListener('mouseup', () => {
  const d = S.drag;
  S.drag = null;
  if (!d) return;
  if (d.kind === 'handle') { renderProps(); jobChanged(); }
  if (d.kind === 'train' && S.train && S.train.b) finishTrain();
});
canvas.addEventListener('wheel', (ev) => {
  ev.preventDefault();
  const r = canvas.getBoundingClientRect(), sx = ev.clientX - r.left, sy = ev.clientY - r.top;
  const k = Math.exp(-ev.deltaY * 0.0015), ns = Math.min(40, Math.max(0.05, S.view.s * k));
  S.view.ox = sx - ((sx - S.view.ox) * ns) / S.view.s;
  S.view.oy = sy - ((sy - S.view.oy) * ns) / S.view.s;
  S.view.s = ns;
  draw();
}, { passive: false });
canvas.addEventListener('contextmenu', (e) => e.preventDefault());

// ---------------------------------------------------------------- training
function startTrain(step) {
  S.train = { step };
  $('trainBanner').hidden = false;
}
async function finishTrain() {
  const { a, b, step } = S.train;
  S.train = null;
  $('trainBanner').hidden = true;
  const roi = { cx: (a.x + b.x) / 2, cy: (a.y + b.y) / 2, length: Math.abs(b.x - a.x), width: Math.abs(b.y - a.y), angle: 0 };
  if (roi.length < 10 || roi.width < 10) { draw(); return; }
  const name = (step.params && typeof step.params.model === 'string' && !step.params.model.startsWith('=')) ? step.params.model : 'part';
  try {
    await applyJob(false);
    const r = await api('POST', '/api/model/train', { name, roi, params: { contrast: 20 } });
    const fresh = await api('GET', '/api/job');
    S.job.models = fresh.models;
    step.params.model = name;
    $('problems').textContent = '';
    await applyJob(true);
    setVerdict('idle', `trained ${r.points} pts`);
  } catch (e) {
    $('problems').textContent = 'Training failed: ' + e.message;
  }
  draw();
}

// ----------------------------------------------------------------- wiring
$('btnTrigger').onclick = () => api('POST', '/api/trigger', {}).catch((e) => setVerdict('error', e.message));
$('btnRun').onclick = () => applyJob(true);
$('fileImage').onchange = async (e) => {
  const f = e.target.files[0];
  if (!f) return;
  S.fitNext = true;
  await applyJob(false);
  await api('POST', '/api/image', await f.arrayBuffer(), true).catch((er) => setVerdict('error', er.message));
  e.target.value = '';
};
$('btnSave').onclick = async () => {
  const cur = $('jobFiles').value || '1_job.json';
  const name = prompt('Save job as (in the jobs folder). Name it <n>_<name>.json so the PLC can select it with job number n:', cur);
  if (!name) return;
  if (!(await applyJob(false))) return;
  await api('POST', '/api/job/save', { file: name }).catch((er) => alert(er.message));
  await refreshJobFiles();
  $('jobFiles').value = name;
};
$('btnLoad').onclick = async () => {
  const f = $('jobFiles').value;
  if (!f) return;
  S.job = await api('POST', '/api/job/load', { file: f });
  S.sel = null;
  renderAll();
  api('POST', '/api/run').catch(() => {});
};
$('jobName').onchange = () => { S.job.name = $('jobName').value; jobChanged(); };
$('online').onchange = () => api('POST', '/api/online', { online: $('online').checked });
$('stepUp').onclick = () => moveSel(-1);
$('stepDown').onclick = () => moveSel(1);
$('stepToggle').onclick = () => { if (S.sel) { S.sel.enabled = S.sel.enabled === false; jobChanged(); } };
$('stepDelete').onclick = () => { if (!S.sel) return; const p = findParent(S.sel); p.arr.splice(p.i, 1); S.sel = null; jobChanged(); };
$('btnFit').onclick = () => { fit(); draw(); };
$('showAll').onchange = draw;
$('trainCancel').onclick = () => { S.train = null; $('trainBanner').hidden = true; draw(); };
$('addOutput').onclick = () => { S.job.outputs.push({ name: 'out' + S.job.outputs.length, expr: '0' }); renderOutputs(); jobChanged(); };
$('applyVars').onclick = () => {
  try { S.job.variables = JSON.parse($('varsEditor').value); $('varsMsg').textContent = 'Applied.'; $('varsMsg').className = 'msg'; jobChanged(); }
  catch (e) { $('varsMsg').textContent = e.message; $('varsMsg').className = 'msg err'; }
};
$('applyCamera').onclick = applyCamera;
$('plcTrig').onclick = () => plcPulse('trigger');
$('plcAck').onclick = () => plcPulse('resultAck');
$('plcClr').onclick = () => plcPulse('clearError');
document.querySelectorAll('.tabs button').forEach((b) => b.addEventListener('click', () => {
  b.parentElement.querySelectorAll('button').forEach((x) => x.classList.toggle('active', x === b));
  document.querySelectorAll('#bottom .tab').forEach((t) => t.classList.toggle('active', t.id === b.dataset.tab));
  if (b.dataset.tab === 'tabPlc') refreshPlc();
  if (b.dataset.tab === 'tabHistory') refreshHistory();
  if (b.dataset.tab === 'tabCamera') refreshStatus();
}));
window.addEventListener('keydown', (e) => {
  if (e.key === 'F5') { e.preventDefault(); $('btnTrigger').click(); }
  if (e.key === 'F6') { e.preventDefault(); $('btnRun').click(); }
  if (e.key === 'Escape' && S.train) $('trainCancel').click();
  if (e.key === 'Delete' && !['INPUT', 'TEXTAREA', 'SELECT'].includes(document.activeElement.tagName)) $('stepDelete').click();
});
window.addEventListener('resize', () => draw());

init().catch((e) => { document.body.prepend(el('div', { class: 'problems' }, 'Cannot reach the SKVision runtime: ' + e.message)); });
