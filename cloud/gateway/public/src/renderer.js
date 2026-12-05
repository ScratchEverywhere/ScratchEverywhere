const rgba = (c) => `rgba(${c[0] | 0}, ${c[1] | 0}, ${c[2] | 0}, ${(c[3] ?? 255) / 255})`;

export class Renderer {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext("2d", { alpha: false });
    this.stageW = 480;
    this.stageH = 360;
    this.scene = null;
    this.assets = new Map();
    this.pen = null;
    this.scale = 1;
    this.offX = 0;
    this.offY = 0;
    this.dpr = Math.max(1, window.devicePixelRatio || 1);
    this.dirty = true;
    this.stats = { frames: 0, lastSeq: 0 };
    this.onImageLoad = () => { this.dirty = true; };
    const doResize = () => this.resize();
    window.addEventListener("resize", doResize);
    window.addEventListener("orientationchange", doResize);
    document.addEventListener("fullscreenchange", doResize);
    if (typeof ResizeObserver !== "undefined") {
      try {
        this._resizeObserver = new ResizeObserver(doResize);
        this._resizeObserver.observe(this.canvas.parentElement || this.canvas);
      } catch { /* ignore */ }
    }
    requestAnimationFrame(doResize);
  }

  setPenLayer(pen) { this.pen = pen; }

  setAsset(asset, url) {
    const entry = { id: asset.id, asset, url, loaded: false, img: null, failed: false };
    const img = new Image();
    img.onload = () => { entry.loaded = true; entry.img = img; this.onImageLoad(); };
    img.onerror = () => { entry.failed = true; this.onImageLoad(); };
    img.src = url;
    this.assets.set(asset.id, entry);
    this.dirty = true;
  }

  setScene(scene) {
    this.stageW = scene.w || this.stageW;
    this.stageH = scene.h || this.stageH;
    this.scene = scene;
    this.stats.lastSeq = scene.seq ?? this.stats.lastSeq;
    this.resize();
    this.dirty = true;
  }

  resize() {
    const container = this.canvas.parentElement;
    const rect = (container && container.getBoundingClientRect().width > 0)
      ? container.getBoundingClientRect()
      : this.canvas.getBoundingClientRect();
    const cssW = Math.max(1, rect.width || window.innerWidth);
    const cssH = Math.max(1, rect.height || window.innerHeight);
    this.dpr = Math.max(1, window.devicePixelRatio || 1);
    this.canvas.width = Math.round(cssW * this.dpr);
    this.canvas.height = Math.round(cssH * this.dpr);
    this.scale = Math.min(this.canvas.width / this.stageW, this.canvas.height / this.stageH);
    this.offX = (this.canvas.width - this.stageW * this.scale) / 2;
    this.offY = (this.canvas.height - this.stageH * this.scale) / 2;
    if (this.pen) this.pen.setViewport(this.stageW, this.stageH, this.scale);
    this.dirty = true;
  }

  draw() {
    const ctx = this.ctx;
    const canvas = this.canvas;
    if (!this.scene) {
      ctx.fillStyle = "#000";
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      return;
    }

    ctx.save();
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.fillStyle = "#000";
    ctx.fillRect(0, 0, canvas.width, canvas.height);
    ctx.translate(this.offX, this.offY);
    ctx.scale(this.scale, this.scale);

    const scene = this.scene;
    // background
    ctx.fillStyle = rgba([...scene.bg, 255]);
    ctx.fillRect(0, 0, scene.w, scene.h);

    const items = scene.items || [];
    let penDrawn = false;
    for (const item of items) {
      if (item.t === "pen") {
        this.drawPen(ctx, scene);
        penDrawn = true;
        continue;
      }
      this.drawItem(ctx, item);
    }
    if (!penDrawn) {
      this.drawPen(ctx, scene);
    }

    this.stats.frames++;
    this.dirty = false;
    ctx.restore();
  }

  drawPen(ctx, scene) {
    if (!this.pen) return;
    const penCanvas = this.pen.getCanvas();
    ctx.save();
    ctx.setTransform(1, 0, 0, 1, this.offX, this.offY);
    ctx.drawImage(penCanvas, 0, 0);
    ctx.restore();
  }

  drawItem(ctx, item) {
    if (item.t === "img") this.drawImg(ctx, item);
    else if (item.t === "rect") this.drawRect(ctx, item);
    else if (item.t === "text") this.drawText(ctx, item);
  }

  drawImg(ctx, item) {
    const entry = this.assets.get(item.id);
    if (!entry || !entry.loaded) return;
    const img = entry.img;
    const cx = item.x;
    const cy = item.y;
    const w = item.w;
    const h = item.h;
    const rot = (item.rot || 0) * Math.PI / 180;
    const centered = item.centered !== false;

    ctx.save();
    ctx.translate(cx, cy);
    ctx.rotate(rot);
    if (item.flip) ctx.scale(-1, 1);
    ctx.globalAlpha = item.opacity ?? 1;
    const filters = [];
    const bright = item.bright || 0;
    if (bright !== 0) filters.push(`brightness(${1 + bright / 100})`);
    const color = item.color || 0;
    if (color) filters.push(`hue-rotate(${color * 1.8}deg)`);
    ctx.filter = filters.length ? filters.join(" ") : "none";

    const dw = w;
    const dh = h;
    let dx = -dw / 2;
    let dy = -dh / 2;
    if (!centered) { dx = 0; dy = 0; }

    if (item.uv) {
      const [u0, v0, u1, v1] = item.uv;
      const sx = u0 * img.width;
      const sy = v0 * img.height;
      const sw = (u1 - u0) * img.width;
      const sh = (v1 - v0) * img.height;
      ctx.drawImage(img, sx, sy, sw, sh, dx, dy, dw, dh);
    } else {
      ctx.drawImage(img, dx, dy, dw, dh);
    }

    ctx.restore();
    ctx.filter = "none";
    ctx.globalAlpha = 1;
  }

  drawRect(ctx, item) {
    const color = item.color || [255, 255, 255, 255];
    ctx.save();
    ctx.fillStyle = rgba(color);
    const r = item.radius || 0;
    if (r > 0) {
      roundRect(ctx, item.x, item.y, item.w, item.h, r);
      ctx.fill();
    } else {
      ctx.fillRect(item.x, item.y, item.w, item.h);
    }
    ctx.restore();
  }

  drawText(ctx, item) {
    const size = item.size || 12;
    const color = item.color || [0, 0, 0, 255];
    ctx.save();
    ctx.fillStyle = rgba(color);
    ctx.font = `${size}px system-ui, sans-serif`;
    ctx.textAlign = item.align === "center" ? "center" : "left";
    ctx.textBaseline = "top";
    const lines = String(item.text || "").split("\n");
    let y = item.y;
    for (const line of lines) {
      ctx.fillText(line, item.x, y);
      y += size * 1.25;
    }
    ctx.restore();
  }
}

function roundRect(ctx, x, y, w, h, r) {
  const rr = Math.min(r, w / 2, h / 2);
  ctx.beginPath();
  ctx.moveTo(x + rr, y);
  ctx.arcTo(x + w, y, x + w, y + h, rr);
  ctx.arcTo(x + w, y + h, x, y + h, rr);
  ctx.arcTo(x, y + h, x, y, rr);
  ctx.arcTo(x, y, x + w, y, rr);
  ctx.closePath();
}
