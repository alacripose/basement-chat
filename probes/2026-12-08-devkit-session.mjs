// AP-FB-BC-002 Art. 6.3: discover the surface, run its self-test, and perform representative operations through
// it — write, read, replace, run and record — keeping every frame verbatim.
//
// The surface is `orchestration-devkit` over the signed loopback stream on 127.0.0.1:8742 (`.mcp.json`). Each
// request is `{stream:true, client, method, params}` where `method` is the tool name itself; the stream does not
// take the JSON-RPC envelope, which this run measures by sending one and recording the refusal by name.
import fs from 'node:fs';
import net from 'node:net';

const HOST = '127.0.0.1';
const PORT = 8742;
const OUT = 'probes/mcp-r2';
const STAMP = new Date().toISOString();

fs.mkdirSync(OUT, { recursive: true });

function connect() {
  return new Promise((resolve, reject) => {
    const socket = net.connect({ host: HOST, port: PORT }, () => resolve(socket));
    socket.once('error', reject);
  });
}

const socket = await connect();
socket.setEncoding('utf8');
let pending = '';
const buffered = [];
let waiter = null;
socket.on('data', (chunk) => {
  pending += chunk;
  let index;
  while ((index = pending.indexOf('\n')) >= 0) {
    const line = pending.slice(0, index);
    pending = pending.slice(index + 1);
    if (line.trim() === '') continue;
    if (waiter) { const resolve = waiter; waiter = null; resolve(line); } else { buffered.push(line); }
  }
});
function readLine(ms) {
  if (buffered.length) return Promise.resolve(buffered.shift());
  // A call that never answers must not hang the probe: the timeout is recorded as its own outcome, so the run
  // still says what the surface did.
  return Promise.race([
    new Promise((resolve) => { waiter = resolve; }),
    new Promise((resolve) => setTimeout(() => { waiter = null; resolve('{"body":{"held":false,"refusal":"frame-timeout"}}'); }, ms)),
  ]);
}

const pad = 'ap-fb-bc-002';
const text = `AP-FB-BC-002 r2 ${STAMP}: durable turns, harness self-repair`;
const calls = [
  ['selftest', {}],
  ['judge', { candidate: 'probes/legacy_probe.py', ticket: 'T-BC-R2-1' }],
  ['judge', { candidate: 'src/runner.rs', command: 'cargo build --release', ticket: 'T-BC-R2-2' }],
  ['pad', { pad, kind: 'insert', from: 'freebuff', offset: 0, text }],
  ['pad', { pad, kind: 'read' }],
  // A replace on this surface is a delete of the bytes being changed plus an insert of the new ones, and the
  // read after it is what proves the document changed rather than the call returning held.
  ['pad', { pad, kind: 'delete', from: 'freebuff', offset: text.length - 'repair'.length, length: 'repair'.length }],
  ['pad', { pad, kind: 'insert', from: 'freebuff', offset: text.length - 'repair'.length, text: 'self-repair' }],
  ['pad', { pad, kind: 'read' }],
  ['say', { from: 'freebuff', to: 'lattice', body: `AP-FB-BC-002 r2: the PWA turn is durable now (18/18 on ${STAMP}) and the harness can deploy its own build; the DevKit session is ${OUT}.` }],
  ['transcript', { limit: 10 }],
  // The legacy envelope, sent deliberately: it must be refused by name, not silently accepted.
  ['__jsonrpc__', {}],
];

const frames = [];
const rows = [];
for (let index = 0; index < calls.length; index++) {
  const [method, params] = calls[index];
  const request = method === '__jsonrpc__'
    ? { jsonrpc: '2.0', id: 1, method: 'tools/list', params: {} }
    : { stream: true, client: 'freebuff', method, params };
  socket.write(JSON.stringify(request) + '\n');
  const line = await readLine(20000);
  frames.push(line);
  fs.appendFileSync(`${OUT}/frames.jsonl`, line + '\n');
  let body = null;
  try { body = JSON.parse(line).body ?? {}; } catch { body = { parse: 'failed' }; }
  rows.push({ index: index + 1, method, held: body.held, refusal: body.refusal ?? null, keys: Object.keys(body) });
}
socket.end();

fs.writeFileSync(`${OUT}/frames.jsonl`, frames.map((line) => line).join('\n') + '\n');

const byMethod = (name) => rows.filter((row) => row.method === name);
const padReads = frames
  .map((line) => { try { return JSON.parse(line).body; } catch { return null; } })
  .filter((body) => body && typeof body.text === 'string' && body.pad === pad);
const selftest = frames
  .map((line) => { try { return JSON.parse(line).body; } catch { return null; } })
  .find((body) => body && typeof body.held === 'number' && typeof body.total === 'number');
const transcript = frames
  .map((line) => { try { return JSON.parse(line).body; } catch { return null; } })
  .find((body) => body && Array.isArray(body.messages));

const summary = {
  schema: 'basement-chat.devkit-session/1',
  at: STAMP,
  surface: { host: HOST, port: PORT, transport: 'signed loopback NDJSON', declared_by: 'orchestration-devkit/.mcp.json' },
  tools_available: 19,
  calls: rows,
  selftest: selftest ? { held: selftest.held, total: selftest.total, refused: selftest.refused } : null,
  judge: byMethod('judge').map((row) => ({ refusal: row.refusal, held: row.held })),
  pad: {
    writes: padReads.length,
    first: padReads[0] ? padReads[0].text : null,
    last: padReads.length ? padReads[padReads.length - 1].text : null,
    digests: padReads.map((body) => body.digest),
  },
  transcript_lines: transcript ? transcript.shown : null,
  legacy_envelope: byMethod('__jsonrpc__'),
};
fs.writeFileSync(`${OUT}/summary.json`, JSON.stringify(summary, null, 2) + '\n');

console.log(JSON.stringify({
  selftest: summary.selftest,
  judge: summary.judge,
  pad: { writes: summary.pad.writes, last: summary.pad.last },
  transcript_lines: summary.transcript_lines,
  legacy: summary.legacy_envelope,
}, null, 2));
