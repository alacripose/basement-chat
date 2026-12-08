// AP-FB-BC-003 browser proof in Chromium (CDP), the engine this host can actually run.
//
// Firefox was tried first and refused the served certificate: it is CA:TRUE and used as the server certificate,
// and acceptInsecureCerts does not bypass MOZILLA_PKIX_ERROR_CA_CERT_USED_AS_END_ENTITY. That is recorded in
// probes/ap-fb-bc-003/browser-firefox.json. Chromium can ignore certificate errors for this test only.
//
// The page is loaded, given one real click, and then a real message is sent through its own form. The proof reads
// the page's own audit (`window.__basement`) for every chime and state word, so the result is what the browser
// did, not what the script assumed.
import fs from 'node:fs';

const [url, prompt, outFile] = process.argv.slice(2);
if (!url || !prompt || !outFile) {
  console.error('usage: node browser-chromium.mjs <url> <prompt> <out-json>');
  process.exit(2);
}
const PORT = 9222;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

async function targets() {
  for (let i = 0; i < 30; i++) {
    try {
      const response = await fetch(`http://127.0.0.1:${PORT}/json/list`);
      const list = await response.json();
      if (list.length) return list;
    } catch (error) { /* not up yet */ }
    await sleep(500);
  }
  throw new Error('Chromium devtools did not answer on port ' + PORT);
}

class CDP {
  constructor(wsUrl) {
    this.ws = new WebSocket(wsUrl);
    this.id = 0;
    this.pending = new Map();
    this.ready = new Promise((resolve, reject) => {
      this.ws.addEventListener('open', () => resolve());
      this.ws.addEventListener('error', (event) => reject(new Error('websocket: ' + (event.message || 'error'))));
    });
    this.ws.addEventListener('message', (event) => {
      let message;
      try { message = JSON.parse(event.data); } catch (error) { return; }
      if (!message.id) return;
      const waiting = this.pending.get(message.id);
      if (!waiting) return;
      this.pending.delete(message.id);
      if (message.error) waiting.reject(new Error(message.error.message || JSON.stringify(message.error)));
      else waiting.resolve(message.result);
    });
  }

  send(method, params) {
    const id = ++this.id;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params: params || {} }));
      setTimeout(() => {
        if (this.pending.has(id)) { this.pending.delete(id); reject(new Error(method + ' timed out')); }
      }, 120000);
    });
  }

  async eval(expression) {
    const result = await this.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
    if (result.exceptionDetails) throw new Error('page script: ' + (result.exceptionDetails.text || 'exception'));
    return result.result ? result.result.value : undefined;
  }
}

async function main() {
  const list = await targets();
  const page = list.find((t) => t.type === 'page') || list[0];
  const client = new CDP(page.webSocketDebuggerUrl);
  await client.ready;
  await client.send('Page.enable');
  await client.send('Runtime.enable');

  const result = { url, engine: 'chromium', target: page.url, steps: [], problems: [] };
  const step = (name, value) => { result.steps.push({ step: name, value }); return value; };

  await client.send('Page.navigate', { url });
  step('navigate', url);

  let state = '';
  for (let i = 0; i < 40; i++) {
    await sleep(500);
    state = await client.eval('document.getElementById("state") ? document.getElementById("state").textContent : "(no state)"');
    if (state && !/loading|reading/i.test(state)) break;
  }
  step('boot_state', state);

  // One real input event, then the message through the page's own form.
  await client.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: 180, y: 260, button: 'left', clickCount: 1 });
  await client.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: 180, y: 260, button: 'left', clickCount: 1 });
  step('gesture', 'real mouse click');
  await sleep(400);
  step('audio_state_after_gesture', await client.eval('(window.__basement && window.__basement.audioState) || "not opened"'));

  await client.eval([
    '(() => {',
    '  const input = document.getElementById("text");',
    '  input.value = ' + JSON.stringify(prompt) + ';',
    '  input.dispatchEvent(new Event("input", { bubbles: true }));',
    '  document.getElementById("composer").requestSubmit();',
    '  return true;',
    '})()'
  ].join('\n'));
  step('sent', prompt.slice(0, 120));

  let trail = null;
  let label = '';
  let rows = 0;
  let busyLeft = true;
  for (let i = 0; i < 300; i++) {
    await sleep(2000);
    const probe = await client.eval([
      '({',
      '  busy: document.getElementById("send") ? document.getElementById("send").textContent !== "Send" : true,',
      '  state: document.getElementById("state") ? document.getElementById("state").textContent : "",',
      '  rows: document.querySelectorAll("#log .msg.tool").length,',
      '  trail: window.__basement || null',
      '})'
    ].join('\n'));
    label = probe.state;
    rows = probe.rows;
    trail = probe.trail;
    busyLeft = probe.busy;
    console.log('poll ' + i + ' busy=' + probe.busy + ' state=' + JSON.stringify(probe.state) +
      ' rows=' + probe.rows + ' chimes=' + ((probe.trail && probe.trail.chimes) || []).length);
    if (!probe.busy && i > 2) break;
  }
  step('final_state', label);
  step('busy_left_on', busyLeft);
  step('tool_rows_painted', rows);
  step('audit', trail);
  step('page_text', await client.eval('document.getElementById("log").innerText.slice(-2500)'));
  step('audio_state_final', await client.eval('(window.__basement && window.__basement.audioState) || "not opened"'));

  const chimes = (trail && trail.chimes) || [];
  const invokes = chimes.filter((c) => c.phase === 'invoke');
  const settleFails = chimes.filter((c) => c.phase === 'settle' && c.kind === 'fail');
  const notPlayed = chimes.filter((c) => c.status !== 'played');
  const words = ((trail && trail.states) || []).map((s) => s.word);

  if (invokes.length < 3) result.problems.push('fewer than three invocation chimes: ' + invokes.length);
  if (notPlayed.length) result.problems.push('chimes not played: ' + JSON.stringify(notPlayed));
  if (new Set(invokes.map((c) => c.id)).size !== invokes.length) result.problems.push('a call was chimed twice');
  if (!settleFails.length) result.problems.push('no fail chime for a failed call');
  if (!words.some((w) => /executing a tool/.test(w))) result.problems.push('never showed "executing a tool": ' + JSON.stringify(words));
  if (!words.some((w) => /generating/.test(w))) result.problems.push('never showed "generating": ' + JSON.stringify(words));
  if (rows < 3) result.problems.push('fewer than three tool rows painted: ' + rows);
  if (busyLeft) result.problems.push('the page never left the busy state');

  result.summary = { chimes: chimes.length, invocations: invokes.length, fail_chimes: settleFails.length, words, rows };
  fs.writeFileSync(outFile, JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result.summary));
  process.exit(result.problems.length === 0 ? 0 : 1);
}

main().catch((error) => {
  console.error('browser proof failed: ' + error.message);
  try { fs.writeFileSync(outFile, JSON.stringify({ error: error.message }, null, 2)); } catch (e) {}
  process.exit(1);
});
