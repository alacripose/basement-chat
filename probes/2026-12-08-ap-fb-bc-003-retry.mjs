// Re-run one failed turn under its own id, after the harness stopped inventing a refusal for it.
//
// Turn t-79747567be7e1dad9a ended on 2026-12-08 with "the provider returned six empty answers in a row" and,
// on other turns, "the free route admits warm requests and rejects cold ones". Neither sentence came from the
// provider. This probe sends the same stored words under the same turn id and follows the row.
//
// Usage: node 2026-12-08-ap-fb-bc-003-retry.mjs <turn-id> [out-json]
import https from 'node:https';
import fs from 'node:fs';
import { execFileSync } from 'node:child_process';

const turn = process.argv[2];
const outFile = process.argv[3] || '';
if (!turn) { console.error('usage: node retry.mjs <turn-id> [out-json]'); process.exit(2); }

const DB = '/srv/basement-chat/data/chat.db';
const BASE = { host: '127.0.0.1', port: 8443, rejectUnauthorized: false };

function call(method, path, body) {
  return new Promise((resolve, reject) => {
    const payload = body === undefined ? null : JSON.stringify(body);
    const request = https.request({
      ...BASE, method, path,
      headers: payload ? { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(payload) } : {}
    }, (response) => {
      const chunks = [];
      response.on('data', (chunk) => chunks.push(chunk));
      response.on('end', () => {
        const text = Buffer.concat(chunks).toString();
        let parsed;
        try { parsed = JSON.parse(text); } catch (error) { parsed = { raw: text.slice(0, 500) }; }
        parsed.status = response.statusCode;
        resolve(parsed);
      });
    });
    request.on('error', reject);
    if (payload) request.write(payload);
    request.end();
  });
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const text = execFileSync('sqlite3', [DB, `select text from turns where id='${turn}'`]).toString().trim();
if (!text) { console.error('turn has no stored words'); process.exit(2); }

const accepted = await call('POST', '/api/chat', { text, turn });
console.log('accepted: ' + JSON.stringify(accepted));

let row = null;
for (let i = 0; i < 100; i++) {
  await sleep(3000);
  row = await call('GET', '/api/turn/' + encodeURIComponent(turn));
  if (row.state !== 'running') break;
}
const events = await call('GET', '/api/events?turn=' + encodeURIComponent(turn) + '&limit=100');
const summary = {
  turn,
  first_state: accepted.state,
  final_state: row && row.state,
  code: row && row.code,
  error: row && row.error,
  attempts: row && row.attempts,
  reply_head: row && row.reply ? row.reply.slice(0, 300) : '',
  events: (events.events || []).map((e) => ({ seq: e.seq, tool: e.tool, status: e.status,
                                              audio: e.audio, audio_end_kind: e.audio_end_kind }))
};
console.log(JSON.stringify(summary, null, 2));
if (outFile) fs.writeFileSync(outFile, JSON.stringify(summary, null, 2));
process.exit(row && row.state === 'done' ? 0 : 1);
