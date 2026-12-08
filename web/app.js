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
  const watching = setInterval(function () { tail().catch(function () {}); }, 2500);
  // Faster than the act poll, because this is the sentence the person is waiting to read. It stops with the
  // turn: a stale sample must never outlive the message it was a preview of.
  const streaming = setInterval(function () {
    fetch('/api/live', { cache: 'no-store' }).then(readJson).then(function (data) {
      if (data && data.open && data.text) livePaint(data.text);
    }).catch(function () {});
  }, 400);
  try {
    const body = { text: clean };
    if (picture) body.image = picture;
    const response = await fetch('/api/chat', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body)
    });
    const data = await readJson(response);
    if (!response.ok) {
      // One action, one line. The reason the server gave leads, so a refused send is never a bare code.
      systemLine('Refused: ' + (data.detail || data.error || response.status), data.error, 'refused');
      return;
    }
    if (data.model) {
      modelName = data.model;
      stateLine.textContent = data.model;
    }
    bubble('assistant', data.reply, data.at, data.model);
    delivered = true;
    scroll();
  } catch (error) {
    systemLine('The request failed: ' + error.message);
  } finally {
    clearInterval(watching);
    clearInterval(streaming);
    liveDrop();
    // Only a delivered turn is re-read: a refused send keeps the bubble the person just typed, because
    // the server stores nothing for it and a reload would erase the words they wrote.
    if (delivered) await history().catch(function () {});
    setBusy(false);
    input.focus();
  }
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
    stateLine.textContent = health.key ? (modelName || 'no model configured') : 'no model key';
    // A missing key is a state of the header, not a sentence in the log: printing it here would put a second
    // refusal on the page for the first send, which is the same action it is reporting.
  } catch (error) {
    stateLine.textContent = 'offline: ' + error.message;
    systemLine('Could not reach the server: ' + error.message);
  }
  if ('serviceWorker' in navigator) {
    navigator.serviceWorker.register('/sw.js').catch(function () {});
  }
}

// ---------------------------------------------------------------- code mode
// The page acts on the machine through /api/act, which is the same executor the model uses. Every call is
// stored as a tool row, so an act started here appears in the activity list beside the model's own acts.
const codePanel = document.getElementById('code');
const codePath = document.getElementById('code-path');
const codeText = document.getElementById('code-text');
const codeCommand = document.getElementById('code-command');
const codeOut = document.getElementById('code-out');

async function pageAct(tool, args) {
  const response = await fetch('/api/act', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ tool: tool, arguments: JSON.stringify(args) })
  });
  const data = await readJson(response);
  if (!response.ok) throw new Error(data.detail || data.error || ('act ' + response.status));
  return data;
}

async function actAndShow(tool, args, label) {
  codeOut.textContent = label + ' ...';
  try {
    const data = await pageAct(tool, args);
    codeOut.textContent = data.output || '(no output)';
    await tail();
  } catch (error) {
    codeOut.textContent = label + ' refused: ' + error.message;
  }
}

document.getElementById('code-toggle').addEventListener('click', function () {
  codePanel.hidden = !codePanel.hidden;
  if (!codePanel.hidden) codePath.focus();
});

document.getElementById('code-read').addEventListener('click', async function () {
  const path = codePath.value.trim();
  if (!path) { codeOut.textContent = 'name a file first'; return; }
  try {
    const data = await pageAct('read_file', { path: path });
    codeText.value = data.output;
    codeOut.textContent = 'read ' + path;
    await tail();
  } catch (error) {
    codeOut.textContent = 'read refused: ' + error.message;
  }
});

document.getElementById('code-save').addEventListener('click', function () {
  const path = codePath.value.trim();
  if (!path) { codeOut.textContent = 'name a file first'; return; }
  actAndShow('write_file', { path: path, content: codeText.value }, 'save ' + path);
});

document.getElementById('code-run').addEventListener('click', function () {
  const command = codeCommand.value.trim();
  if (!command) { codeOut.textContent = 'name a command first'; return; }
  actAndShow('sh', { command: command }, 'run');
});

codeCommand.addEventListener('keydown', function (event) {
  if (event.key === 'Enter') { event.preventDefault(); document.getElementById('code-run').click(); }
});

boot();
