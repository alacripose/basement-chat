'use strict';

const log = document.getElementById('log');
const stateLine = document.getElementById('state');
const form = document.getElementById('composer');
const input = document.getElementById('text');
const send = document.getElementById('send');
const originLine = document.getElementById('origin');
const printLine = document.getElementById('print');
const clear = document.getElementById('clear');
const fileInput = document.getElementById('file');
const attachment = document.getElementById('attachment');
const attachmentImg = document.getElementById('attachment-img');
const attachmentDrop = document.getElementById('attachment-drop');

let busy = false;
let modelName = '';
let pendingImage = '';
const painted = new Set();

// A tool row is the harness acting, not something the model said: it is drawn as one monospace line with
// the operation and its exit state, so a tool loop is visible on the page instead of hidden behind a spinner.
function actLine(text) {
  const line = String(text).split('\n')[0];
  return line.length > 220 ? line.slice(0, 220) + '…' : line;
}

function el(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function render(text) {
  const parts = text.split(/(\*\*[^*]+\*\*|`[^`]+`)/g);
  const fragment = document.createDocumentFragment();
  for (const part of parts) {
    if (part.startsWith('**') && part.endsWith('**')) {
      fragment.appendChild(el('strong', null, part.slice(2, -2)));
    } else if (part.startsWith('`') && part.endsWith('`')) {
      fragment.appendChild(el('code', null, part.slice(1, -1)));
    } else if (part) {
      fragment.appendChild(document.createTextNode(part));
    }
  }
  return fragment;
}

function bubble(role, text, at, model, picture) {
  // Every painted element is a contour surface: the runtime's audit refuses a rectangle by name, and a
  // message a page adds after load is held to the same rule as the ones in the markup.
  const row = el('article', 'msg ' + role + ' surface');
  row.dataset.contour = 'card';
  painted.add(at + '|' + role + '|' + String(text).slice(0, 40));
  if (picture) {
    const shot = el('div', 'shot surface');
    shot.dataset.contour = 'card';
    const img = el('img', null);
    img.src = picture;
    img.alt = 'Picture sent with this message';
    shot.appendChild(img);
    row.appendChild(shot);
  }
  const body = el('div', 'body');
  if (role === 'tool') body.textContent = actLine(text);
  else if (role === 'assistant') body.appendChild(render(text));
  else body.textContent = text;
  row.appendChild(body);
  const stamp = [];
  if (model) stamp.push(model);
  if (at) {
    const time = new Date(at);
    if (!isNaN(time)) stamp.push(time.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }));
  }
  if (stamp.length) row.appendChild(el('time', 'stamp', stamp.join(' · ')));
  log.appendChild(row);
  return row;
}

function systemLine(text, code, kind) {
  const row = el('article', 'msg system surface' + (kind ? ' ' + kind : ''));
  row.dataset.contour = 'card';
  row.appendChild(el('div', 'body', text));
  if (code) row.appendChild(el('span', 'mono code', code));
  log.appendChild(row);
}

// The conversation is its own scroll box (the shell is one viewport tall so the header can never float over
// the reading area on a phone), so the thing that scrolls is the log, not the window.
function scroll() {
  // Instant, not smooth: a smooth scroll that restarts on every 400 ms stream sample never finishes, so the
  // newest line stayed just below the fold while the answer was being written. The second pass runs after the
  // contour frames have laid out, because a surface that grows after this call leaves the tail below the fold.
  log.scrollTop = log.scrollHeight;
  requestAnimationFrame(function () { log.scrollTop = log.scrollHeight; });
}

// The answer as it is being produced. It is a separate node because it is not yet a stored message: it is
// replaced, not kept, the moment the turn ends and the store's own final row is re-read.
let liveNode = null;

function livePaint(text) {
  if (!text) return;
  if (!liveNode) {
    liveNode = el('article', 'msg assistant surface live');
    liveNode.dataset.contour = 'card';
    liveNode.appendChild(el('div', 'body'));
    log.appendChild(liveNode);
  }
  liveNode.querySelector('.body').textContent = text;
  scroll();
}

function liveDrop() {
  if (liveNode) liveNode.remove();
  liveNode = null;
}

function setBusy(value) {
  busy = value;
  send.disabled = value;
  input.disabled = value;
  send.textContent = value ? 'Thinking' : 'Send';
  send.setAttribute('aria-busy', value ? 'true' : 'false');
  const line = document.getElementById('busy');
  if (line) line.hidden = !value;
  // The waiting line takes height from the log (both are flex items in a fixed-height shell), so showing it
  // pushes the last message down by its own height. Without this the newest line slides just out of view the
  // moment a request starts, which is exactly when the person is watching it.
  if (value) scroll();
}

async function readJson(response) {
  const text = await response.text();
  try { return JSON.parse(text); } catch (error) { return { detail: text.slice(0, 400) }; }
}

function downscale(file) {
  return new Promise(function (resolve, reject) {
    const reader = new FileReader();
    reader.onerror = function () { reject(new Error('could not read the picture')); };
    reader.onload = function () {
      const img = new Image();
      img.onerror = function () { reject(new Error('could not decode the picture')); };
      img.onload = function () {
        const limit = 1280;
        const scale = Math.min(1, limit / Math.max(img.width, img.height));
        const canvas = document.createElement('canvas');
        canvas.width = Math.round(img.width * scale);
        canvas.height = Math.round(img.height * scale);
        canvas.getContext('2d').drawImage(img, 0, 0, canvas.width, canvas.height);
        resolve(canvas.toDataURL('image/jpeg', 0.82));
      };
      img.src = String(reader.result);
    };
    reader.readAsDataURL(file);
  });
}

async function identity() {
  const response = await fetch('/identity.json', { cache: 'no-store' });
  if (!response.ok) throw new Error('identity ' + response.status);
  const data = await readJson(response);
  originLine.textContent = data.origin || location.host;
  if (data.fingerprint_sha256) {
    printLine.textContent = data.fingerprint_sha256.slice(0, 16);
    printLine.title = 'Certificate SHA-256: ' + data.fingerprint_sha256;
  }
  return data;
}

async function history() {
  const response = await fetch('/api/history', { cache: 'no-store' });
  if (!response.ok) throw new Error('history ' + response.status);
  const data = await readJson(response);
  log.innerHTML = '';
  liveNode = null;
  painted.clear();
  for (const message of data.messages || []) {
    bubble(message.role, message.content, message.at, message.model);
  }
  scroll();
}

// While a request is open the server is executing tools. This paints each newly stored row as it lands,
// so the page shows the work rather than one spinner for the whole tool loop.
async function tail() {
  const response = await fetch('/api/history', { cache: 'no-store' });
  if (!response.ok) return;
  const data = await readJson(response);
  let added = false;
  for (const message of data.messages || []) {
    const key = message.at + '|' + message.role + '|' + String(message.content || '').slice(0, 40);
    if (painted.has(key)) continue;
    bubble(message.role, message.content, message.at, message.model);
    added = true;
  }
  if (added) scroll();
}

// A turn is the server's durable unit behind one message. The page posts the words once, gets the turn id and
// then follows that row, so the model loop, its tool rounds and the answer no longer live inside one fetch. A
// phone that drops an idle connection (measured 2026-12-08: a turn ran for minutes while the page said "Load
// failed"), a reload, or the harness restarting itself to install its own build no longer costs the answer.

function turnId() {
  const bytes = new Uint8Array(9);
  crypto.getRandomValues(bytes);
  return 't-' + Array.from(bytes).map(function (b) { return b.toString(16).padStart(2, '0'); }).join('');
}

function sleep(ms) {
  return new Promise(function (resolve) { setTimeout(resolve, ms); });
}

async function turnRow(id) {
  const response = await fetch('/api/turn/' + encodeURIComponent(id), { cache: 'no-store' });
  if (response.status === 404) return null;
  if (!response.ok) throw new Error('turn ' + response.status);
  return readJson(response);
}

async function submitTurn(body) {
  let lastError = null;
  for (let attempt = 1; attempt <= 3; attempt++) {
    try {
      const response = await fetch('/api/chat', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body)
      });
      const data = await readJson(response);
      if (!response.ok) {
        const refused = new Error(data.detail || data.error || ('chat ' + response.status));
        refused.code = data.error;
        throw refused;
      }
      return data;
    } catch (error) {
      lastError = error;
      // A dropped response does not mean a dropped turn: the words may be stored and the model already working.
      // Ask the server whether it holds the turn before anything is sent again.
      const held = await turnRow(body.turn).catch(function () { return 'unknown'; });
      if (held && held !== 'unknown') return held;
      stateLine.textContent = 'reconnecting';
      await sleep(1200 * attempt);
    }
  }
  throw lastError;
}

// Following the row is the whole recovery mechanism: the poll may fail for as long as the harness is restarting,
// and the same turn is picked up again when it answers. Nothing is asked of the person in between.
async function followTurn(id) {
  let misses = 0;
  let acknowledged = false;
  for (;;) {
    try {
      const row = await turnRow(id);
      if (!row) return { state: 'absent' };
      acknowledged = true;
      misses = 0;
      if (row.state === 'running') {
        stateLine.textContent = 'working';
        if (row.text) livePaint(row.text);
        await sleep(700);
        continue;
      }
      liveDrop();
      return row;
    } catch (error) {
      misses += 1;
      stateLine.textContent = 'reconnecting';
      if (!acknowledged && misses >= 8) return { state: 'unreachable', error: error.message };
      await sleep(Math.min(6000, 800 * misses));
    }
  }
}

async function sendText(text) {
  if (busy) return;
  const clean = text.trim();
  if (!clean) return;
  const picture = pendingImage;
  bubble('user', clean, null, null, picture);
  input.value = '';
  input.style.height = 'auto';
  pendingImage = '';
  attachment.hidden = true;
  attachmentImg.removeAttribute('src');
  setBusy(true);
  let delivered = false;
  const turn = turnId();
  const watching = setInterval(function () { tail().catch(function () {}); }, 2500);
  try {
    const body = { text: clean, turn: turn };
    if (picture) body.image = picture;
    const accepted = await submitTurn(body);
    const row = accepted.state === 'running' ? await followTurn(turn) : accepted;
    if (row.state === 'done') {
      modelName = row.model || modelName;
      stateLine.textContent = modelName || 'ready';
      bubble('assistant', row.reply, null, row.model);
      delivered = true;
      scroll();
    } else if (row.state === 'failed') {
      systemLine('Refused: ' + (row.error || row.code || 'the turn failed'), row.code, 'refused');
      if (row.code === 'model-key-absent') stateLine.textContent = 'no model key';
      else stateLine.textContent = modelName || 'ready';
    } else {
      // The server never held this turn, so nothing was stored: the words go back in the box.
      if (!input.value.trim()) input.value = clean;
      systemLine('The server did not receive that message (' + (row.error || 'turn absent') + '); send again.');
      stateLine.textContent = 'connection lost';
    }
  } catch (error) {
    if (!input.value.trim()) input.value = clean;
    systemLine('The request did not get an answer: ' + error.message + '. Your words are kept — send again.');
    stateLine.textContent = 'connection lost';
  } finally {
    clearInterval(watching);
    liveDrop();
    if (delivered) await history().catch(function () {});
    setBusy(false);
    input.focus();
  }
}

// A page that arrives while a turn is running (a reload, a second device, a harness that restarted mid-answer)
// joins that turn instead of asking for the message again.
async function resumeTurn() {
  let row = null;
  try { row = await fetch('/api/turn', { cache: 'no-store' }).then(readJson); } catch (error) { return; }
  if (!row || row.state !== 'running' || !row.turn) return;
  setBusy(true);
  const answer = await followTurn(row.turn);
  if (answer.state === 'done') {
    modelName = answer.model || modelName;
    stateLine.textContent = modelName || 'ready';
    bubble('assistant', answer.reply, null, answer.model);
    await history().catch(function () {});
  } else if (answer.state === 'failed') {
    systemLine('Refused: ' + (answer.error || answer.code || 'the turn failed'), answer.code, 'refused');
  }
  setBusy(false);
}

form.addEventListener('submit', function (event) {
  event.preventDefault();
  sendText(input.value);
});

input.addEventListener('keydown', function (event) {
  if (event.key === 'Enter' && !event.shiftKey) {
    event.preventDefault();
    sendText(input.value);
  }
});

input.addEventListener('input', function () {
  input.style.height = 'auto';
  input.style.height = Math.min(input.scrollHeight, 160) + 'px';
});

fileInput.addEventListener('change', async function () {
  const chosen = fileInput.files && fileInput.files[0];
  if (!chosen) return;
  try {
    pendingImage = await downscale(chosen);
    attachmentImg.src = pendingImage;
    attachment.hidden = false;
    input.focus();
  } catch (error) {
    systemLine('The picture could not be attached: ' + error.message);
  }
  fileInput.value = '';
});

attachmentDrop.addEventListener('click', function () {
  pendingImage = '';
  attachment.hidden = true;
  attachmentImg.removeAttribute('src');
});

clear.addEventListener('click', async function () {
  if (!confirm('Clear the whole conversation?')) return;
  const response = await fetch('/api/clear', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ confirm: 'clear' })
  });
  if (response.ok) { await history(); stateLine.textContent = modelName || 'ready'; }
});

// Every boot call is bounded: a fetch that never answers left the header saying "connecting" with
// nothing to act on, which reads as a dead app rather than a refused one.
function soon(promise, ms, what) {
  return Promise.race([promise, new Promise(function (_, reject) {
    setTimeout(function () { reject(new Error(what + " did not answer in " + ms + "ms")); }, ms);
  })]);
}

async function boot() {
  if (location.protocol !== 'https:') {
    stateLine.textContent = 'connection refused';
    systemLine('This page only works over https. Nothing was sent.', 'origin-not-https');
    setBusy(true);
    return;
  }
  try {
    stateLine.textContent = 'reading identity';
    await soon(identity(), 8000, 'identity');
    stateLine.textContent = 'reading health';
    const health = await soon(fetch('/health', { cache: 'no-store' }).then(readJson), 8000, 'health');
    modelName = health.model || '';
    stateLine.textContent = 'reading history';
    await soon(history(), 8000, 'history');
    // The label names the model the token asks for. A missing key is only ever stated after the server refuses
    // a send for that reason: a health flag read once at boot is not evidence, and painting "no model key" from
    // it told the owner his key was gone while every request was working.
    stateLine.textContent = modelName || 'model unknown';
    // A missing key is a state of the header, not a sentence in the log: printing it here would put a second
    // refusal on the page for the first send, which is the same action it is reporting.
    resumeTurn();
  } catch (error) {
    stateLine.textContent = 'offline: ' + error.message;
    systemLine('Could not reach the server: ' + error.message);
  }
  if ('serviceWorker' in navigator) {
    navigator.serviceWorker.register('/sw.js').catch(function () {});
  }
}

boot();
