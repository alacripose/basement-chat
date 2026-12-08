// What a browser actually fetches, computes and animates on the served pages.
//
// Nothing here greps HTML. It drives the Chromium that is already installed on this machine over the Chrome
// DevTools Protocol (Node's built-in WebSocket, so no package is added), loads the real served origin with
// certificate errors ignored, and prints:
//   - the status of contour-boot.js, contour.js, contour.json and controls.css;
//   - console errors and failed requests;
//   - the computed style and data-contour-bound attribute of every contour control, measured once with the
//     boot module blocked (pre-boot) and once normally (post-boot);
//   - the transition events and the sampled transform when the control is hovered and clicked.
//
// Usage: node deploy/browser-proof.mjs https://192.168.0.15:8443
import { spawn } from "node:child_process";
import { mkdirSync, writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import path from "node:path";

const ORIGIN = process.argv[2] || "https://192.168.0.15:8443";
const PORT = 9333;
const HOST = process.env.LOCALAPPDATA
  ? path.join(process.env.LOCALAPPDATA, "ms-playwright", "chromium-1243", "chrome-win64", "chrome.exe")
  : "";
const here = path.dirname(fileURLToPath(import.meta.url));
const PROFILE = path.join(here, "..", "runlogs", "browser-profile");
mkdirSync(PROFILE, { recursive: true });

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const chrome = spawn(HOST || "chrome", [
  "--headless=new",
  `--remote-debugging-port=${PORT}`,
  "--ignore-certificate-errors",
  `--user-data-dir=${PROFILE}`,
  "--no-first-run",
  "--no-default-browser-check",
  "--disable-gpu",
  "--window-size=420,900",
  "about:blank",
], { stdio: "ignore" });

async function version() {
  for (let attempt = 0; attempt < 60; ++attempt) {
    try {
      const response = await fetch(`http://127.0.0.1:${PORT}/json/version`);
      if (response.ok) return await response.json();
    } catch {}
    await sleep(250);
  }
  throw new Error("chrome-never-answered-on-cdp");
}

class Cdp {
  constructor(url) {
    this.socket = new WebSocket(url);
    this.id = 0;
    this.pending = new Map();
    this.handlers = new Map();
    this.socket.addEventListener("message", (event) => {
      const message = JSON.parse(event.data);
      if (message.id !== undefined) {
        const entry = this.pending.get(message.id);
        if (!entry) return;
        this.pending.delete(message.id);
        if (message.error) entry.reject(new Error(JSON.stringify(message.error)));
        else entry.resolve(message.result);
        return;
      }
      for (const handler of this.handlers.get(message.method) || []) handler(message.params);
    });
  }
  open() {
    return new Promise((resolve, reject) => {
      this.socket.addEventListener("open", resolve, { once: true });
      this.socket.addEventListener("error", reject, { once: true });
    });
  }
  send(method, params = {}) {
    const id = ++this.id;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this.socket.send(JSON.stringify({ id, method, params }));
      setTimeout(() => {
        if (this.pending.has(id)) {
          this.pending.delete(id);
          reject(new Error(`cdp-timeout: ${method}`));
        }
      }, 30000);
    });
  }
  on(method, handler) {
    if (!this.handlers.has(method)) this.handlers.set(method, []);
    this.handlers.get(method).push(handler);
  }
  async evaluate(expression) {
    const answer = await this.send("Runtime.evaluate", {
      expression,
      awaitPromise: true,
      returnByValue: true,
    });
    if (answer.exceptionDetails) {
      const detail = answer.exceptionDetails.exception;
      throw new Error(
        (detail && (detail.description || detail.value)) || answer.exceptionDetails.text,
      );
    }
    return answer.result.value;
  }
}

const INFO = `(() => {
  const of = (element) => {
    if (!element) return null;
    const style = getComputedStyle(element);
    return {
      tag: element.tagName.toLowerCase(),
      id: element.id || null,
      text: (element.textContent || "").trim().slice(0, 40),
      contour: element.getAttribute("data-contour"),
      bound: element.getAttribute("data-contour-bound"),
      clipVar: (element.style.getPropertyValue("--clip") || "").slice(0, 46),
      inkX: element.style.getPropertyValue("--ink-x"),
      frame: Boolean(element.querySelector(":scope > .contour-frame")),
      material: Boolean(element.querySelector(":scope > .contour-material")),
      clipPath: (style.clipPath || "none").slice(0, 60),
      transform: style.transform,
      background: style.backgroundColor,
      borderColor: style.borderColor,
      transition: style.transitionProperty,
    };
  };
  return {
    send: of(document.getElementById("send")),
    clear: of(document.getElementById("clear")),
    download: of(document.querySelector("a[download]")),
    back: of(document.querySelector("header a")),
    boundCount: document.querySelectorAll("[data-contour-bound]").length,
    contourNodes: document.querySelectorAll("[data-contour]").length,
  };
})()`;

async function measure(cdp, url, { blockBoot }) {
  const replies = [];
  const failures = [];
  const errors = [];
  if (blockBoot) {
    await cdp.send("Fetch.enable", { patterns: [{ urlPattern: "*contour-boot.js*", requestStage: "Request" }] });
    cdp.on("Fetch.requestPaused", async (params) => {
      // Only the boot module is blocked here. This listener outlives the measurement, and a later pause for
      // the chat route must not be failed by it.
      if (!params.request.url.includes("contour-boot.js")) return;
      try {
        await cdp.send("Fetch.failRequest", { requestId: params.requestId, errorReason: "BlockedByClient" });
      } catch {}
    });
  }
  cdp.on("Network.responseReceived", (params) => {
    replies.push({ url: params.response.url, status: params.response.status });
  });
  cdp.on("Network.loadingFailed", (params) => {
    failures.push({ error: params.errorText, blocked: Boolean(params.blockedReason), type: params.type });
  });
  cdp.on("Runtime.exceptionThrown", (params) => {
    errors.push({ kind: "exception", text: params.exceptionDetails.text });
  });
  cdp.on("Runtime.consoleAPICalled", (params) => {
    if (params.type === "error") {
      errors.push({ kind: "console", text: (params.args || []).map((a) => a.value).join(" ").slice(0, 200) });
    }
  });

  await cdp.send("Page.navigate", { url });
  await sleep(1800);
  const info = await cdp.evaluate(INFO);
  // The page's own contour audit: `held` means nothing on it paints without a contour.
  const audit = await cdp.evaluate("document.body.dataset.contourAudit || 'not-run'");
  if (blockBoot) await cdp.send("Fetch.disable");
  return { info, audit, replies, failures: failures.filter((f) => !f.blocked), errors };
}

// The window is sized at launch (--window-size=420,900) instead of emulated: a device-metrics override was
// dropped by the first navigation, leaving a 420 px phone laid out in a 1680 px viewport. That stretched the
// composer, made the Send box 4200x2700 px, and meant no pointer could ever land on it.
async function metrics() {}

async function motion(cdp, selector, { click = true } = {}) {
  // A control below the fold never receives the pointer, so a hover that never happened would read as a
  // surface with no motion. Scroll it into view first, then measure where it actually is.
  const page = await cdp.evaluate(`(() => {
    const node = document.querySelector(${JSON.stringify(selector)});
    if (node) node.scrollIntoView({ block: "center", inline: "center" });
    return { href: location.href, title: document.title, found: Boolean(node),
             view: { iw: innerWidth, ih: innerHeight, dpr: devicePixelRatio,
                     vvScale: visualViewport ? visualViewport.scale : null,
                     client: document.documentElement.clientWidth,
                     scrollW: document.documentElement.scrollWidth },
             ids: Array.from(document.querySelectorAll("[id]")).map((n) => n.id).slice(0, 12) };
  })()`);
  await sleep(120);
  if (!page.found) return { refusal: `no element for ${selector}`, page };
  const box = await cdp.evaluate(`(() => {
    const node = document.querySelector(${JSON.stringify(selector)});
    const rect = node.getBoundingClientRect();
    const x = rect.left + rect.width / 2;
    const y = rect.top + rect.height / 2;
    const top = document.elementFromPoint(x, y);
    return { x, y, w: rect.width, h: rect.height,
             viewport: { w: innerWidth, h: innerHeight, scrollY },
             top: top ? (top.id || top.className || top.tagName) : null,
             topIsControl: top ? (top === node || node.contains(top)) : false };
  })()`);
  if (!box) return { refusal: `no box for ${selector}`, page };
  await cdp.evaluate(`(() => {
    window.__motion = [];
    const node = document.querySelector(${JSON.stringify(selector)});
    const before = getComputedStyle(node).transform;
    window.__motionBefore = { transform: before, background: getComputedStyle(node).backgroundColor };
    for (const kind of ["transitionrun", "transitionend", "transitioncancel", "animationstart"]) {
      node.addEventListener(kind, (event) => window.__motion.push({ kind, property: event.propertyName, at: Math.round(performance.now()) }));
    }
    return true;
  })()`);
  const style = () => `(() => {
    const node = document.querySelector(${JSON.stringify(selector)});
    const s = getComputedStyle(node);
    return { transform: s.transform, background: s.backgroundColor, borderColor: s.borderColor };
  })()`;

  await cdp.send("Input.dispatchMouseEvent", { type: "mouseMoved", x: box.x, y: box.y });
  await sleep(40);
  const hovering = await cdp.evaluate(
    `document.querySelector(${JSON.stringify(selector)}).matches(":hover")`,
  );
  const duringHover = await cdp.evaluate(style());
  await sleep(240);
  const afterHover = await cdp.evaluate(style());
  let duringPress = null;
  if (click) {
    await cdp.send("Input.dispatchMouseEvent", { type: "mousePressed", x: box.x, y: box.y, button: "left", clickCount: 1 });
    await sleep(60);
    duringPress = await cdp.evaluate(style());
    await cdp.send("Input.dispatchMouseEvent", { type: "mouseReleased", x: box.x, y: box.y, button: "left", clickCount: 1 });
    await sleep(120);
  } else {
    duringPress = duringHover;
  }
  const events = await cdp.evaluate("window.__motion");
  const before = await cdp.evaluate("window.__motionBefore");
  await cdp.send("Input.dispatchMouseEvent", { type: "mouseMoved", x: 5, y: 5 });
  await sleep(200);
  const after = await cdp.evaluate(style());
  return { selector, box, hovering, before, duringHover, afterHover, duringPress, after, events };
}

const run = async () => {
  const info = await version();
  const target = await (await fetch(`http://127.0.0.1:${PORT}/json/new?about:blank`, { method: "PUT" })).json();
  const cdp = new Cdp(target.webSocketDebuggerUrl);
  await cdp.open();
  await cdp.send("Page.enable");
  await cdp.send("Network.enable");
  // The chat page is a PWA: its service worker answers the navigation. A navigation replayed by a worker drops
  // the emulated viewport (the page reported 1680x3600 instead of 420x900 and the composer stretched to fill
  // it), so the measurement bypasses the worker and loads the served bytes directly.
  try {
    await cdp.send("Network.setBypassServiceWorker", { bypass: true });
  } catch {}
  await cdp.send("Runtime.enable");
  await cdp.send("Log.enable");
  await metrics(cdp);

  // A chat send would otherwise reach the real provider and spend the owner's credits; a canned reply keeps the
  // measurement about the button rather than about the model.
  const canned = (body) => (params) => cdp.send("Fetch.fulfillRequest", {
    requestId: params.requestId,
    responseCode: 200,
    responseHeaders: [{ name: "content-type", value: "application/json" }],
    body: Buffer.from(JSON.stringify(body)).toString("base64"),
  }).catch(() => {});
  cdp.on("Fetch.requestPaused", (params) => {
    if (params.request.url.includes("/api/history")) {
      // Two bubbles and an inline code span, so the screenshot shows what a reader sees rather than an empty log.
      canned({
        messages: [
          { role: "user", content: "Is the contour actually on the page, or still rectangles?", at: "2026-12-08T09:00:00Z" },
          { role: "assistant", content: "Every painted surface is a nine-slice: the header, the field, the buttons and these bubbles. A painted element with no contour is refused by name, not styled.", at: "2026-12-08T09:00:02Z" },
          { role: "user", content: "And `inline code`?", at: "2026-12-08T09:01:00Z" },
        ],
      })(params);
      return;
    }
    if (!params.request.url.includes("/api/chat")) return;
    canned({ reply: "probe" })(params);
  });
  const dialogs = [];
  cdp.on("Page.javascriptDialogOpening", async (params) => {
    // Clear asks before discarding the log; a dialog blocks the renderer and the next pointer event hangs.
    // It is answered with "no": the proof measures the button and the question, and must not delete rows
    // that belong to the owner's history.
    dialogs.push({ type: params.type, message: params.message.slice(0, 80), decision: "dismissed" });
    try {
      await cdp.send("Page.handleJavaScriptDialog", { accept: false });
    } catch {}
  });

  const report = { origin: ORIGIN, browser: info.Browser, pages: {} };
  report.viewport = await cdp.evaluate("({ w: innerWidth, h: innerHeight })");
  // `--live` asks one question only: what happens to a message typed on the served page. The asset and
  // motion legs run against the working service and are skipped here, so a deliberately bad key cannot
  // stall them.
  const LIVE_ONLY = process.argv.includes("--live");
  for (const page of LIVE_ONLY ? [] : ["/", "/install"]) {
    const url = ORIGIN + page;
    const pre = await measure(cdp, url, { blockBoot: true });
    await sleep(300);
    const post = await measure(cdp, url, { blockBoot: false });
    const assets = ["contour-boot.js", "contour.js", "contour.json", "controls.css"].map((name) => {
      const hit = post.replies.filter((reply) => reply.url.endsWith(name)).pop();
      return { asset: name, status: hit ? hit.status : "not-requested" };
    });
    await cdp.send("Fetch.enable", {
      patterns: [
        { urlPattern: "*/api/chat*", requestStage: "Request" },
        { urlPattern: "*/api/history*", requestStage: "Request" },
      ],
    });
    report.dialogs = dialogs;
    // The page as the owner sees it, after the contour runtime has run and with the canned history in it: a
    // rectangle in this picture is a rectangle on the served page.
    await cdp.send("Page.navigate", { url });
    await sleep(1600);
    const seen = await cdp.evaluate("({ audit: document.body.dataset.contourAudit || 'not-run', bound: document.querySelectorAll('[data-contour-bound]').length })");
    const shot = await cdp.send("Page.captureScreenshot", { format: "png" });
    const shotPath = path.join(here, "..", "runlogs", page === "/" ? "page-chat.png" : "page-install.png");
    writeFileSync(shotPath, Buffer.from(shot.data, "base64"));
    report.seen = { ...(report.seen || {}), [page]: { ...seen, screenshot: shotPath } };

    if (page === "/") {
      // The waiting line is the one thing that moves while a reply is in flight. This leg shows it on the
      // served page rather than asserting that the markup exists.
      const busy = await cdp.evaluate(`(() => {
        const line = document.getElementById('busy');
        if (!line) return { present: false };
        line.hidden = false;
        const square = line.querySelector('.busy-square');
        const style = square ? getComputedStyle(square) : null;
        return { present: true, hidden: line.hidden, text: line.textContent.trim(),
                 animation: style ? style.animationName : null,
                 duration: style ? style.animationDuration : null,
                 width: square ? square.getBoundingClientRect().width : null };
      })()`);
      const busyShot = path.join(here, "..", "runlogs", "page-chat-busy.png");
      const busyCapture = await cdp.send("Page.captureScreenshot", { format: "png" });
      writeFileSync(busyShot, Buffer.from(busyCapture.data, "base64"));
      report.busy = { ...busy, screenshot: busyShot };
      await cdp.evaluate("(() => { const line = document.getElementById('busy'); if (line) line.hidden = true; })()");
    }

    const selector = page === "/" ? "#send" : "a[download]";
    const second = page === "/" ? "#clear" : "header a";
    const guard = async (fn) => {
      try {
        return await fn();
      } catch (error) {
        return { refused: String((error && error.message) || error) };
      }
    };
    report.pages[page] = {
      assets,
      consoleErrors: post.errors,
      failedRequests: post.failures,
      preBoot: pre.info,
      postBoot: post.info,
      audit: post.audit,
      motion: await guard(async () => {
        await metrics(cdp);
        await cdp.send("Page.navigate", { url });
        await sleep(900);
        return motion(cdp, selector);
      }),
      // A fresh load for the second control: the first click can navigate (the download does), and a
      // measurement taken on the next page would describe a button that is not there.
      secondControl: await guard(async () => {
        await metrics(cdp);
        await cdp.send("Page.navigate", { url });
        await sleep(900);
        // Hover only for a link whose click leaves the page (the certificate download does), so the
        // measurement is of that control and not of whatever loaded after it.
        return motion(cdp, second, { click: page === "/" });
      }),
    };
  }
  // `--live` types a real message on the served page and lets it reach the real upstream: no interception,
  // no canned answer. The reply, the refusal or the timeout is what the report carries.
  if (process.argv.includes("--live")) {
    try { await cdp.send("Fetch.disable"); } catch {}
    // The service worker can answer a navigation with a stale document, and then app.js never hydrates and the
    // page sits in "loading" with a dead Send button. The live leg reads the served page, not the cache.
    try { await cdp.send("Network.setBypassServiceWorker", { bypass: true }); } catch {}
    await cdp.send("Page.navigate", { url: ORIGIN + "/" });
    let composer = null;
    for (let wait = 0; wait < 20; wait += 1) {
      await sleep(500);
      composer = await cdp.evaluate("({ url: location.href, hasComposer: !!document.getElementById('text'), hydrated: !!document.getElementById('send') && !document.getElementById('send').disabled, head: document.body ? document.body.innerHTML.slice(0, 160) : 'no-body' })");
      if (composer.hasComposer && composer.hydrated) break;
    }
    if (!composer || !composer.hasComposer) {
      report.live = { composerMissing: true, ...(composer || {}) };
      console.log(JSON.stringify(report, null, 2));
      return;
    }
    const before = await cdp.evaluate("document.querySelectorAll('.msg.assistant').length");
    const chatsBefore = await cdp.evaluate("fetch('/health', { cache: 'no-store' }).then((r) => r.json()).then((h) => h.chats)");
    await cdp.evaluate("document.getElementById('text').focus()");
    await cdp.send("Input.insertText", { text: "Reply with the single word held." });
    await cdp.evaluate("document.getElementById('composer').requestSubmit()");
    let busySeen = false;
    let answer = null;
    for (let wait = 0; wait < 90; wait += 1) {
      await sleep(500);
      const now = await cdp.evaluate(`(() => {
        const busyLine = document.getElementById('busy');
        const system = [...document.querySelectorAll('.msg.system')].map((n) => n.textContent.trim());
        return { busy: busyLine ? !busyLine.hidden : false,
                 assistant: document.querySelectorAll('.msg.assistant').length,
                 system, last: (document.querySelector('.msg.assistant:last-of-type .body') || {}).textContent || null };
      })()`);
      if (now.busy) busySeen = true;
      if (now.assistant > before || now.system.length) { answer = now; break; }
    }
    const chatsAfter = await cdp.evaluate("fetch('/health', { cache: 'no-store' }).then((r) => r.json()).then((h) => h.chats)");
    // The page's own resource timeline is the network capture: one entry per request it actually made.
    const posts = await cdp.evaluate("performance.getEntriesByType('resource').filter((e) => e.name.endsWith('/api/chat')).length");
    // The newest line is the one under judgement (a reply or a refusal), so the picture is taken with the log
    // scrolled to its end rather than wherever the viewport happened to sit.
    await cdp.evaluate("window.scrollTo(0, document.body.scrollHeight)");
    await sleep(300);
    const liveShot = path.join(here, "..", "runlogs", "page-chat-live.png");
    const capture = await cdp.send("Page.captureScreenshot", { format: "png" });
    writeFileSync(liveShot, Buffer.from(capture.data, "base64"));
    report.live = { ...(answer || { timedOut: true }), busySeen, posts, chatsBefore, chatsAfter, screenshot: liveShot };
  }
  console.log(JSON.stringify(report, null, 2));
};

run()
  .catch((error) => {
    console.log(JSON.stringify({
      refused: String((error && error.message) || error),
      stack: String((error && error.stack) || "").split("\n").slice(0, 6),
    }, null, 2));
    process.exitCode = 1;
  })
  .finally(async () => {
    await sleep(200);
    chrome.kill();
  });
