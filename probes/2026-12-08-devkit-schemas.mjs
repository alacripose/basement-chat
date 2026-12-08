// Read the orchestration-devkit MCP surface's actual tool schemas over the signed loopback stream.
// `.mcp.json` is the declaration; this prints what the running binary answers, so the session that follows
// calls the surface it actually has instead of the one a document claims.
import fs from 'node:fs';
import net from 'node:net';

const HOST = '127.0.0.1';
const PORT = 8742;
const OUT = 'probes/mcp-r2';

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
function readLine() {
  if (buffered.length) return Promise.resolve(buffered.shift());
  return new Promise((resolve) => { waiter = resolve; });
}

const requests = [
  { stream: true, client: 'freebuff', method: 'initialize', params: { protocolVersion: '2024-11-05', capabilities: {}, clientInfo: { name: 'freebuff', version: '1' } } },
  { stream: true, client: 'freebuff', method: 'tools/list', params: {} },
];

const frames = [];
for (const request of requests) {
  socket.write(JSON.stringify(request) + '\n');
  frames.push(await readLine());
}
socket.end();

fs.writeFileSync(`${OUT}/schemas-frames.jsonl`, frames.join('\n') + '\n');

const list = JSON.parse(frames[1]).body;
const tools = (list.tools || []).map((tool) => ({
  name: tool.name,
  description: tool.description,
  inputSchema: tool.inputSchema,
}));
fs.writeFileSync(`${OUT}/schemas.json`, JSON.stringify({ at: new Date().toISOString(), tools }, null, 2) + '\n');
console.log(JSON.stringify(tools.map((tool) => ({ name: tool.name, properties: Object.keys(tool.inputSchema?.properties || {}) })), null, 2));
