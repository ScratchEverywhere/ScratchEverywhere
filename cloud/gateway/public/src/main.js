import { normalizeGatewayUrl, buildWsUrl, buildAssetUrl, createSession, deleteSession, randomClientId, parseProjectUrlFromQuery } from "./api.js";
import { Renderer } from "./renderer.js";
import { PenLayer } from "./pen.js";
import { AudioPlayer } from "./audio.js";
import { InputManager } from "./input.js";
import { Connection } from "./connection.js";

const ids = [
  "canvas", "menuBtn", "sidebar", "closeSidebar", "projectInput", "useProjectBtn",
  "projectUrlSection", "sessionInfo", "status", "stats", "notice",
  "projectOverlay", "projectInputOverlay", "useProjectBtnOverlay", "closeProjectOverlay",
  "askOverlay", "ask-label", "ask-input", "ask-submit", "ask-cancel", "ask-close-btn",
  "greenflag", "stopall", "resync", "fullscreen", "endSession",
];

const els = Object.fromEntries(ids.map((id) => [
  id.replace(/-/g, "_"),
  document.getElementById(id),
]));

const canvas = els.canvas;
const renderer = new Renderer(canvas);
const pen = new PenLayer((id) => renderer.assets.get(id));
renderer.setPenLayer(pen);

const audio = new AudioPlayer();
const gatewayUrl = normalizeGatewayUrl(location.origin === "null" ? "http://127.0.0.1:5300" : location.origin);

let connection = null;
let sessionId = null;
let sessionInfoData = null;
let lastScene = null;
let inputAttached = false;

let clientId = localStorage.getItem("se-client-id");
if (!clientId) {
  clientId = randomClientId();
  localStorage.setItem("se-client-id", clientId);
}

const input = new InputManager((message) => connection?.send(message));

function setStatus(text) {
  if (els.status) els.status.textContent = text;
}

function setNotice(text) {
  const el = els.notice;
  if (!el) return;
  if (!text) {
    el.classList.add("hidden");
    el.textContent = "";
    return;
  }
  el.textContent = text;
  el.classList.remove("hidden");
  clearTimeout(setNotice._timer);
  setNotice._timer = setTimeout(() => el.classList.add("hidden"), 4000);
}

function stageToCanvas(cx, cy) {
  return {
    x: (cx - renderer.offX) / renderer.scale,
    y: (cy - renderer.offY) / renderer.scale,
  };
}

function applyReady(message) {
  if (message && message.width && message.height) {
    renderer.stageW = message.width;
    renderer.stageH = message.height;
    renderer.resize();
  }
  if (els.sessionInfo) {
    els.sessionInfo.textContent = `stage ${message?.width || "?"}x${message?.height || "?"} @ ${message?.fps || "?"}fps`;
  }
}

function enableControls(enabled) {
  ["greenflag", "stopall", "resync", "fullscreen", "endSession"].forEach((id) => {
    const el = els[id];
    if (el) el.disabled = !enabled;
  });
}

function handleMessage(message) {
  switch (message.type) {
    case "session":
      setStatus(message.state || "running");
      if (message.error) setNotice(message.error);
      break;
    case "ready":
      applyReady(message);
      break;
    case "asset":
      renderer.setAsset(message, buildAssetUrl(gatewayUrl, message, null));
      break;
    case "scene":
      lastScene = message;
      renderer.setScene(message);
      break;
    case "pen":
      pen.apply(message);
      renderer.dirty = true;
      break;
    case "clipboard":
      if (message.text && navigator.clipboard) navigator.clipboard.writeText(message.text).catch(() => undefined);
      setNotice(`Clipboard: ${message.text || ""}`);
      break;
    case "pong":
      break;
    case "error":
      setNotice(message.message || "error");
      if (message.fatal) setStatus("error");
      break;
    case "exit":
      setNotice(`Session exited: ${message.reason || message.code}`);
      break;
    case "log":
      break;
    case "ask":
      showAsk(message);
      break;
    default:
      break;
  }
}

const projectFromQuery = parseProjectUrlFromQuery();
const projectInput = els.projectInput;
const projectInputOverlay = els.projectInputOverlay;
if (projectFromQuery && projectInput) {
  projectInput.value = projectFromQuery;
  // auto boot ?p= projects
  useProject(projectFromQuery, projectInput);
}

const menuBtn = els.menuBtn;
const sidebar = els.sidebar;
const closeSidebar = els.closeSidebar;

menuBtn?.addEventListener("click", () => {
  menuBtn.classList.toggle("active");
  sidebar?.classList.toggle("open");
});
closeSidebar?.addEventListener("click", () => {
  menuBtn?.classList.remove("active");
  sidebar?.classList.remove("open");
});

function hideProjectOverlay() {
  els.projectOverlay?.classList.add("hidden");
}

function hideAsk() {
  els.askOverlay?.classList.add("hidden");
}

function showAsk(message) {
  if (els.ask_label) els.ask_label.textContent = message.hint || "Answer:";
  if (els.ask_input) els.ask_input.value = "";
  els.askOverlay?.classList.remove("hidden");
  els.ask_input?.focus();
  const submit = () => {
    const text = els.ask_input?.value || "";
    connection?.send({ type: "answer", id: message.id, text });
    hideAsk();
  };
  const cancel = () => hideAsk();
  if (els.ask_submit) els.ask_submit.onclick = submit;
  if (els.ask_cancel) els.ask_cancel.onclick = cancel;
  if (els.ask_close_btn) els.ask_close_btn.onclick = cancel;
  if (els.ask_input) els.ask_input.onkeydown = (e) => { if (e.key === "Enter") submit(); };
}

async function useProject(projectUrlRaw, inputEl) {
  const url = (projectUrlRaw || "").trim();
  if (!url) { setNotice("Project URL is required"); return; }

  let projectUrl = url;
  if (/^file:/i.test(projectUrl)) {
    // keep file URLs verbatim so the gateway can read local projects
  } else if (/^https?:\/\//i.test(projectUrl)) {
    projectUrl = normalizeGatewayUrl(projectUrl);
  } else {
    projectUrl = `https://scratchbox.dev/api/project/${projectUrl}/download`;
    if (inputEl) inputEl.value = projectUrl;
  }

  localStorage.setItem("se-project", projectUrl);

  setStatus("creating session");
  setNotice("");

  try {
    const session = await createSession(gatewayUrl, null, {
      clientId,
      projectUrl,
      restart: false,
    });
    sessionId = session.id;
    sessionInfoData = session;
    setStatus("connecting");
    if (session.info) applyReady(session.info);

    connection = new Connection({
      gateway: gatewayUrl,
      token: null,
      sessionId,
      clientId,
      onMessage: handleMessage,
      onAudio: (payload) => audio.push(payload),
      onState: (state) => setStatus(state),
      onError: (err) => setNotice(err),
    });
    connection.connect();

    enableControls(true);
    if (!inputAttached) {
      input.attach(canvas, stageToCanvas);
      inputAttached = true;
    }
    audio.resume().catch(() => undefined);
    hideProjectOverlay();
  } catch (error) {
    setStatus("error");
    setNotice(error.message);
  }
}

els.useProjectBtn?.addEventListener("click", () => useProject(els.projectInput?.value, els.projectInput));
els.useProjectBtnOverlay?.addEventListener("click", () => useProject(els.projectInputOverlay?.value, els.projectInputOverlay));
els.closeProjectOverlay?.addEventListener("click", hideProjectOverlay);

els.projectInput?.addEventListener("keydown", (e) => {
  if (e.key === "Enter") useProject(els.projectInput?.value, els.projectInput);
});
els.projectInputOverlay?.addEventListener("keydown", (e) => {
  if (e.key === "Enter") useProject(els.projectInputOverlay?.value, els.projectInputOverlay);
});

function handleDisconnect() {
  if (connection) connection.close();
  connection = null;
  enableControls(false);
  setStatus("disconnected");
  if (els.projectInput) els.projectInput.value = "";
}

function handleEndSession() {
  if (!sessionId) return;
  const endingId = sessionId;
  handleDisconnect();
  deleteSession(gatewayUrl, null, endingId).catch(() => undefined);
  sessionId = null;
  sessionInfoData = null;
  lastScene = null;
  renderer.scene = null;
  pen.clear();
  renderer.dirty = true;
  setStatus("idle");
}

els.greenflag?.addEventListener("click", () => connection?.send({ type: "control", action: "greenflag" }));
els.stopall?.addEventListener("click", () => connection?.send({ type: "control", action: "stopall" }));
els.resync?.addEventListener("click", () => connection?.send({ type: "control", action: "resync" }));
els.fullscreen?.addEventListener("click", () => {
  if (document.fullscreenElement) document.exitFullscreen();
  else canvas.requestFullscreen?.();
});
els.endSession?.addEventListener("click", handleEndSession);

function handleKeyDown(e) {
  if (e.key === " " && !e.target?.matches?.("input")) {
    e.preventDefault();
    connection?.send({ type: "control", action: "greenflag" });
  }
  if (e.key === "Escape") {
    handleEndSession();
  }
}
window.addEventListener("keydown", handleKeyDown);

// Show project overlay if no project in query
if (!projectFromQuery) {
  els.projectOverlay?.classList.remove("hidden");
}

enableControls(false);

// Render loop
function frame() {
  if (renderer.dirty) renderer.draw();
  if (els.stats) els.stats.textContent = `seq ${renderer.stats.lastSeq} · ${renderer.stats.frames} frames`;
  requestAnimationFrame(frame);
}
requestAnimationFrame(frame);

// keep audio context alive on first interaction
document.addEventListener("pointerdown", () => audio.resume().catch(() => undefined), { once: true });
window.addEventListener("pagehide", () => {
  if (sessionId) handleDisconnect();
});
