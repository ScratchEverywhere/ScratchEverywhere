export class AudioPlayer {
  constructor() {
    this.ctx = null;
    this.master = null;
    this.muted = false;
    this.volume = 1.0;
    this.nextTime = 0;
    this.started = false;
    this.stats = { buffered: 0, dropped: 0, received: 0 };
  }

  async resume() {
    if (!this.ctx) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      this.ctx = new Ctx();
      this.master = this.ctx.createGain();
      this.master.gain.value = this.muted ? 0 : this.volume;
      this.master.connect(this.ctx.destination);
    }
    if (this.ctx.state === "suspended") await this.ctx.resume();
    this.started = true;
  }

  setVolume(value) {
    this.volume = Math.max(0, Math.min(1, value / 100));
    if (this.master) this.master.gain.value = this.muted ? 0 : this.volume;
  }

  setMuted(muted) {
    this.muted = muted;
    if (this.master) this.master.gain.value = muted ? 0 : this.volume;
  }

  push(payload) {
    this.stats.received++;
    if (!this.ctx || !this.started || this.ctx.state !== "running") return;

    const view = new DataView(payload);
    if (payload.byteLength < 8) return;
    const rate = view.getUint32(0, true);
    const channels = view.getUint16(4, true);
    if (rate <= 0 || channels <= 0) return;
    const bytes = payload.byteLength - 8;
    const frames = Math.floor(bytes / (2 * channels));
    if (frames === 0) return;

    const buffer = this.ctx.createBuffer(channels, frames, rate);
    for (let c = 0; c < channels; c++) {
      const channel = buffer.getChannelData(c);
      for (let i = 0; i < frames; i++) {
        const offset = 8 + ((i * channels + c) * 2);
        channel[i] = view.getInt16(offset, true) / 32768;
      }
    }

    const now = this.ctx.currentTime;
    if (!this.nextTime || this.nextTime < now + 0.02) {
      this.nextTime = now + 0.12;
      this.stats.dropped++;
    }
    if (this.nextTime > now + 0.6) {
      // too far ahead: resync to keep latency bounded
      this.nextTime = now + 0.12;
    }

    const source = this.ctx.createBufferSource();
    source.buffer = buffer;
    source.connect(this.master);
    source.start(this.nextTime);
    source.onended = () => { /* keep GC alive until end */ };
    this.nextTime += buffer.duration;
    this.stats.buffered = Math.max(0, this.nextTime - now);
  }

  stop() {
    try { this.ctx?.close(); } catch { /* ignore */ }
    this.ctx = null;
    this.master = null;
    this.started = false;
  }
}
