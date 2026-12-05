export class Connection {
  constructor({ gateway, token, sessionId, clientId, onMessage, onAudio, onState, onError }) {
    this.gateway = gateway;
    this.token = token;
    this.sessionId = sessionId;
    this.clientId = clientId;
    this.onMessage = onMessage;
    this.onAudio = onAudio;
    this.onState = onState;
    this.onError = onError;
    this.ws = null;
    this.closedByUser = false;
    this.reconnectTimer = null;
    this.reconnectDelay = 500;
  }

  connect() {
    this.closedByUser = false;
    this.openSocket();
  }

  openSocket() {
    const url = new URL("/ws", this.gateway);
    url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
    url.searchParams.set("session", this.sessionId);
    if (this.clientId) url.searchParams.set("client", this.clientId);
    if (this.token) url.searchParams.set("token", this.token);
    this.onState("connecting");
    const ws = new WebSocket(url.toString());
    ws.binaryType = "arraybuffer";
    this.ws = ws;

    ws.onopen = () => {
      this.reconnectDelay = 500;
      this.onState("connected");
    };
    ws.onmessage = (event) => {
      if (typeof event.data === "string") {
        try {
          this.onMessage(JSON.parse(event.data));
        } catch (error) {
          this.onError(`bad JSON: ${error.message}`);
        }
      } else {
        this.onAudio(event.data);
      }
    };
    ws.onclose = (event) => {
      if (this.closedByUser) { this.onState("disconnected"); return; }
      this.onState(`reconnecting (code ${event.code})`);
      this.scheduleReconnect();
    };
    ws.onerror = () => {
      this.onError("WebSocket error");
    };
  }

  scheduleReconnect() {
    if (this.reconnectTimer) return;
    const delay = this.reconnectDelay;
    this.reconnectDelay = Math.min(5000, this.reconnectDelay * 2);
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = null;
      this.openSocket();
    }, delay);
  }

  send(message) {
    if (this.ws && this.ws.readyState === WebSocket.OPEN) {
      this.ws.send(JSON.stringify(message));
    }
  }

  close() {
    this.closedByUser = true;
    if (this.reconnectTimer) { clearTimeout(this.reconnectTimer); this.reconnectTimer = null; }
    if (this.ws) { try { this.ws.close(); } catch { /* ignore */ } }
    this.ws = null;
  }
}
