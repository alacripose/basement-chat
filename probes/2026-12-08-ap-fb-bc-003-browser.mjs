// AP-FB-BC-003 browser proof, run inside the host's own Firefox (Gecko) over the Marionette protocol.
//
// It loads the served shell, makes one real gesture so the page may open Web Audio, sends one real message, and
// reads the page's own audit trail (`window.__basement`) for the chimes and state words it produced. It also
// reads the event rows the page painted. Nothing is simulated: if Firefox does not run Web Audio, the chime
// status is whatever the page reported (blocked/unavailable), and this script fails by name.
//
// Usage: node 2026-12-08-ap-fb-bc-003-browser.mjs <url> <prompt> <out-json> [port]
import net from 'node:net';
import fs from 'node:fs';

const [url, prompt, outFile, portArg] = process.argv.slice(2);
if (!url || !prompt || !outFile) {
  console.error('usage: node browser.mjs <url> <prompt> <out-json> [marionette-port]');
  process.exit(2);
}
const PORT = Number(portArg || 2828);

class Marionette {
  constructor(port) {
    this.port = port;
    this.next = 0;
    this.pending = new Map();
    this.buf = Buffer.alloc(0);
    this.ready = new Promise((resolve) => { this.onHandshake = resolve; });
  }

  connect() {
    return new Promise((resolve, reject) => {
      this.sock = net.createConnection(this.port, '127.0.0.1', resolve);
      this.sock.on('error', reject);
      this.sock.on('data', (chunk) => this.absorb(chunk));
    });
  }

  absorb(chunk) {
    this.buf = Buffer.concat([this.buf, chunk]);
    for (;;) {
      const colon = this.buf.indexOf(0x3a);
      if (colon < 0) return;
      const length = parseInt(this.buf.subarray(0, colon).toString(), 10);
      if (!Number.isFinite(length)) { this.buf = Buffer.alloc(0); return; }
      if (this.buf.length < colon + 1 + length) return;
      const text = this.buf.subarray(colon + 1, colon + 1 + length).toString();
      this.buf = this.buf.subarray(colon + 1 + length);
      let message;
      try { message = JSON.parse(text); } catch (error) { continue; }
      if (Array.isArray(message) && message.length === 2 && message[0] === 0) {
        this.onHandshake(message[1]);
        continue;
      }
      // Gecko sends the handshake as a bare object, not as a protocol message: {"applicationType":…}.
      if (message && !Array.isArray(message) && message.applicationType) {
        this.onHandshake(message);
        continue;
      }
      if (Array.isArray(message) && message.length === 4 && message[0] === 1) {
        const [, id, error, result] = message;
        const waiting = this.pending.get(id);
        if (!waiting) continue;
        this.pending.delete(id);
        if (error) waiting.reject(new Error(error.message || error.error || JSON.stringify(error)));
        else waiting.resolve(result);
      }
    }
  }

  send(name, params) {
    const id = ++this.next;
    const body = JSON.stringify([0, id, name, params || {}]);
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this.sock.write(Buffer.byteLength(body) + ':' + body);
      setTimeout(() => {
        if (this.pending.has(id)) {
          this.pending.delete(id);
          reject(new Error(name + ' timed out'));
        }
      }, 120000);
    });
  }
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
let resultRef = null;

async function main() {
  let client = null;
  for (let attempt = 0; attempt < 25; attempt++) {
    client = new Marionette(PORT);
    try { await client.connect(); break; } catch (error) { client = null; await sleep(1000); }
  }
  if (!client) throw new Error('Marionette did not open on port ' + PORT);
  await client.ready;

  // Marionette takes the capabilities flat; a W3C alwaysMatch wrapper is ignored and the self-signed certificate
  // is then refused (observed 2026-12-08: "insecure certificate").
  const session = await client.send('WebDriver:NewSession', {
    capabilities: { acceptInsecureCerts: true, pageLoadStrategy: 'eager' }
  });
  const result = { url, session: session && session.sessionId, capabilities: session && session.capabilities,
                   steps: [], problems: [] };
  resultRef = result;
  console.log('session capabilities: ' + JSON.stringify(session && session.capabilities));
  const step = (name, value) => { result.steps.push({ step: name, value }); return value; };

  await client.send('WebDriver:Navigate', { url });
  step('navigate', url);

  // Boot is done when the header stops saying loading/reading.
  let state = '';
  for (let i = 0; i < 40; i++) {
    state = await client.send('WebDriver:ExecuteScript', {
      script: 'return document.getElementById("state") ? document.getElementById("state").textContent : "(no state)";',
      args: []
    }).then((r) => r.value);
    if (state && !/loading|reading/i.test(state)) break;
    await sleep(500);
  }
  step('boot_state', state);

  // One real pointer gesture: the page opens its AudioContext on pointerdown.
  await client.send('WebDriver:PerformActions', {
    actions: [{
      type: 'pointer', id: 'finger', parameters: { pointerType: 'mouse' },
      actions: [
        { type: 'pointerMove', x: 180, y: 260, duration: 0 },
        { type: 'pointerDown', button: 0 },
        { type: 'pointerUp', button: 0 }
      ]
    }]
  });
  step('gesture', 'pointer click on the page');
  await sleep(400);

  const audioState = await client.send('WebDriver:ExecuteScript', {
    script: 'return (window.__basement && window.__basement.audioState) || "not exposed";',
    args: []
  }).then((r) => r.value);
  step('audio_state', audioState);

  // Send the message through the page's own form, exactly as a person would.
  await client.send('WebDriver:ExecuteScript', {
    script: [
      'const input = document.getElementById("text");',
      'input.value = arguments[0];',
      'input.dispatchEvent(new Event("input", { bubbles: true }));',
      'document.getElementById("composer").requestSubmit();',
      'return true;'
    ].join('\n'),
    args: [prompt]
  });
  step('sent', prompt.slice(0, 120));

  // Follow the page until the turn is over. The page sets the send button back to "Send".
  let trail = null;
  let label = '';
  let rows = 0;
  for (let i = 0; i < 360; i++) {
    await sleep(2000);
    const probe = await client.send('WebDriver:ExecuteScript', {
      script: [
        'const b = document.getElementById("send");',
        'const s = document.getElementById("state");',
        'return {',
        '  busy: b ? b.textContent !== "Send" : true,',
        '  state: s ? s.textContent : "",',
        '  rows: document.querySelectorAll("#log .msg.tool").length,',
        '  trail: window.__basement || null',
        '};'
      ].join('\n'),
      args: []
    }).then((r) => r.value);
    label = probe.state;
    rows = probe.rows;
    trail = probe.trail;
    console.log('poll ' + i + ' busy=' + probe.busy + ' state=' + JSON.stringify(probe.state) +
      ' rows=' + probe.rows + ' chimes=' + ((probe.trail && probe.trail.chimes) || []).length);
    if (!probe.busy && i > 2) break;
  }
  step('final_state', label);
  step('tool_rows_painted', rows);
  step('audit', trail);
  step('page_text', await client.send('WebDriver:ExecuteScript', {
    script: 'return document.getElementById("log").innerText.slice(-2500);',
    args: []
  }).then((r) => r.value));

  const chimes = (trail && trail.chimes) || [];
  const played = chimes.filter((c) => c.status === 'played');
  const invokes = chimes.filter((c) => c.phase === 'invoke');
  if (invokes.length < 3) result.problems.push('fewer than three invocation chimes: ' + invokes.length);
  if (played.length !== chimes.length) {
    result.problems.push('some chimes did not play: ' + JSON.stringify(chimes.filter((c) => c.status !== 'played')));
  }
  if (new Set(invokes.map((c) => c.id)).size !== invokes.length) {
    result.problems.push('an invocation chime was reported twice for one call');
  }
  const words = ((trail && trail.states) || []).map((s) => s.word);
  if (!words.some((w) => /generating|executing a tool/.test(w))) {
    result.problems.push('the state word never moved through generating/executing a tool: ' + JSON.stringify(words));
  }
  result.summary = {
    chimes: chimes.length, invocations: invokes.length, played: played.length,
    words, tool_rows_painted: rows
  };

  fs.writeFileSync(outFile, JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result.summary));
  await client.send('WebDriver:DeleteSession').catch(() => {});
  client.sock.end();
  process.exit(result.problems.length === 0 ? 0 : 1);
}

main().catch((error) => {
  console.error('browser proof failed: ' + error.message);
  try {
    fs.writeFileSync(outFile, JSON.stringify({
      error: error.message,
      capabilities: resultRef && resultRef.capabilities,
      steps: resultRef && resultRef.steps
    }, null, 2));
  } catch (e) {}
  process.exit(1);
});
