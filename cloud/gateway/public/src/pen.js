export class PenLayer {
  constructor(assetResolver) {
    this.assetResolver = assetResolver;
    this.ops = [];
    this.canvas = document.createElement("canvas");
    this.ctx = this.canvas.getContext("2d");
    this.stageW = 480;
    this.stageH = 360;
    this.scale = 1;
    this.dirty = true;
  }

  setViewport(stageW, stageH, scale) {
    this.stageW = stageW;
    this.stageH = stageH;
    const changed = this.scale !== scale || this.canvas.width !== Math.ceil(stageW * scale) || this.canvas.height !== Math.ceil(stageH * scale);
    this.scale = scale;
    if (changed) {
      this.canvas.width = Math.max(1, Math.ceil(stageW * scale));
      this.canvas.height = Math.max(1, Math.ceil(stageH * scale));
      this.redraw();
    }
  }

  clear() {
    this.ops = [];
    this.redraw();
  }

  apply(message) {
    if (message.reset === true) {
      this.ops = [];
    }
    if (Array.isArray(message.ops)) {
      this.ops.push(...message.ops);
    }
    this.redraw();
  }

  replay(ops) {
    this.ops = ops ? [...ops] : [];
    this.redraw();
  }

  redraw() {
    const ctx = this.ctx;
    const w = this.canvas.width;
    const h = this.canvas.height;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, w, h);
    ctx.setTransform(this.scale, 0, 0, this.scale, 0, 0);
    for (const op of this.ops) this.drawOp(ctx, op);
    this.dirty = false;
  }

  drawOp(ctx, op) {
    if (!op || typeof op !== "object") return;
    if (op.k === "line") {
      const color = op.color || [0, 0, 0, 255];
      ctx.strokeStyle = rgba(color);
      ctx.lineWidth = op.size || 1;
      ctx.lineCap = "round";
      ctx.lineJoin = "round";
      ctx.beginPath();
      ctx.moveTo(op.x1, op.y1);
      ctx.lineTo(op.x2, op.y2);
      ctx.stroke();
    } else if (op.k === "dot") {
      const color = op.color || [0, 0, 0, 255];
      ctx.fillStyle = rgba(color);
      ctx.beginPath();
      ctx.arc(op.x, op.y, (op.size || 1) / 2, 0, Math.PI * 2);
      ctx.fill();
    } else if (op.k === "stamp") {
      const image = this.assetResolver(op.id);
      if (!image || !image.loaded) return;
      ctx.save();
      ctx.translate(op.x, op.y);
      ctx.rotate((op.rot || 0) * Math.PI / 180);
      if (op.flip) ctx.scale(-1, 1);
      ctx.globalAlpha = op.opacity ?? 1;
      const bright = (op.bright || 0) / 100;
      ctx.filter = `brightness(${1 + bright})`;
      ctx.drawImage(image.img, -op.w / 2, -op.h / 2, op.w, op.h);
      ctx.restore();
      ctx.filter = "none";
    }
  }

  getCanvas() { return this.canvas; }
}

function rgba(color) {
  return `rgba(${color[0] | 0}, ${color[1] | 0}, ${color[2] | 0}, ${(color[3] ?? 255) / 255})`;
}
