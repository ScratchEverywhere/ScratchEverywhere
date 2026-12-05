const KEY_MAP = (event) => {
  if (event.key === " ") return "space";
  if (event.key === "Enter") return "enter";
  if (event.key === "ArrowUp") return "up arrow";
  if (event.key === "ArrowDown") return "down arrow";
  if (event.key === "ArrowLeft") return "left arrow";
  if (event.key === "ArrowRight") return "right arrow";
  if (event.key.length === 1 && /[a-z0-9]/i.test(event.key)) return event.key.toLowerCase();
  return null;
};

export class InputManager {
  constructor(send) {
    this.send = send;
    this.keys = new Set();
    this.buttons = new Set();
    this.pointer = { x: 240, y: 180, down: false, button: 0, scroll: 0 };
    this.sticks = { lx: 0, ly: 0, rx: 0, ry: 0 };
    this.dirty = false;
    this.lastSend = 0;
    this.gamepadIndex = null;
    this.canvas = null;
    this.touchId = null;
    this.lastTouch = -Infinity;
  }

  attach(canvas, stageToCanvas) {
    this.canvas = canvas;
    this.stageToCanvas = stageToCanvas;
    window.addEventListener("keydown", (e) => this.onKey(e, true));
    window.addEventListener("keyup", (e) => this.onKey(e, false));
    canvas.addEventListener("mousemove", (e) => this.onPointer(e, false));
    canvas.addEventListener("mousedown", (e) => this.onPointer(e, true));
    canvas.addEventListener("mouseup", (e) => this.onPointerUp(e));
    canvas.addEventListener("mouseleave", () => {
      if (this.isSyntheticMouse()) return;
      this.pointer.down = false;
      this.dirty = true;
    });
    canvas.addEventListener("touchstart", (e) => this.onTouchStart(e), { passive: false });
    canvas.addEventListener("touchmove", (e) => this.onTouchMove(e), { passive: false });
    canvas.addEventListener("touchend", (e) => this.onTouchEnd(e), { passive: false });
    canvas.addEventListener("touchcancel", (e) => this.onTouchEnd(e), { passive: false });
    canvas.addEventListener("wheel", (e) => {
      this.pointer.scroll = e.deltaY > 0 ? 1 : e.deltaY < 0 ? -1 : 0;
      this.dirty = true;
      e.preventDefault();
    }, { passive: false });
    canvas.addEventListener("contextmenu", (e) => e.preventDefault());
    window.addEventListener("gamepadconnected", (e) => { this.gamepadIndex = e.gamepad.index; });
    window.addEventListener("gamepaddisconnected", () => { this.gamepadIndex = null; });
    this.loop();
  }

  onKey(event, down) {
    const key = KEY_MAP(event);
    if (key === null) return;
    if (event.target && event.target.tagName === "INPUT") return;
    event.preventDefault();
    if (down) this.keys.add(key); else this.keys.delete(key);
    this.dirty = true;
  }

  isSyntheticMouse() {
    return this.touchId !== null || performance.now() - this.lastTouch < 500;
  }

  setPointerPosition(clientX, clientY) {
    const rect = this.canvas.getBoundingClientRect();
    const stage = this.stageToCanvas(clientX - rect.left, clientY - rect.top);
    this.pointer.x = stage.x;
    this.pointer.y = stage.y;
    this.dirty = true;
  }

  onPointer(event, down) {
    if (this.isSyntheticMouse()) return;
    this.setPointerPosition(event.clientX, event.clientY);
    if (down) { this.pointer.down = true; this.pointer.button = event.button; }
  }

  onPointerUp(event) {
    if (this.isSyntheticMouse()) return;
    this.pointer.down = false;
    this.dirty = true;
  }

  findTouch(list) {
    for (let i = 0; i < list.length; i += 1) {
      if (list[i].identifier === this.touchId) return list[i];
    }
    return null;
  }

  onTouchStart(event) {
    event.preventDefault();
    this.lastTouch = performance.now();
    if (this.touchId !== null) return;
    const touch = event.changedTouches[0];
    if (!touch) return;
    this.touchId = touch.identifier;
    this.setPointerPosition(touch.clientX, touch.clientY);
    this.pointer.down = true;
    this.pointer.button = 0;
  }

  onTouchMove(event) {
    event.preventDefault();
    this.lastTouch = performance.now();
    if (this.touchId === null) return;
    const touch = this.findTouch(event.touches);
    if (!touch) return;
    this.setPointerPosition(touch.clientX, touch.clientY);
  }

  onTouchEnd(event) {
    event.preventDefault();
    this.lastTouch = performance.now();
    if (this.touchId === null) return;
    const touch = this.findTouch(event.changedTouches);
    if (!touch) return;
    this.touchId = null;
    this.setPointerPosition(touch.clientX, touch.clientY);
    this.pointer.down = false;
  }

  pollGamepad() {
    if (this.gamepadIndex === null) return;
    const pad = navigator.getGamepads?.()[this.gamepadIndex];
    if (!pad) return;
    const buttonNames = ["A", "B", "X", "Y", "LeftShoulder", "RightShoulder", "LeftTrigger", "RightTrigger", "Back", "Start", "LeftStick", "RightStick", "DPadUp", "DPadDown", "DPadLeft", "DPadRight"];
    this.buttons.clear();
    pad.buttons.forEach((b, i) => {
      if (b.pressed && buttonNames[i]) this.buttons.add(buttonNames[i]);
    });
    const axes = pad.axes || [];
    const lx = axes[0] || 0;
    const ly = axes[1] || 0;
    const rx = axes[2] || 0;
    const ry = axes[3] || 0;
    this.sticks = { lx, ly, rx, ry };
    // virtual stick buttons
    const threshold = 0.5;
    if (lx > threshold) this.buttons.add("LeftStickRight");
    if (lx < -threshold) this.buttons.add("LeftStickLeft");
    if (ly > threshold) this.buttons.add("LeftStickDown");
    if (ly < -threshold) this.buttons.add("LeftStickUp");
    if (rx > threshold) this.buttons.add("RightStickRight");
    if (rx < -threshold) this.buttons.add("RightStickLeft");
    if (ry > threshold) this.buttons.add("RightStickDown");
    if (ry < -threshold) this.buttons.add("RightStickUp");
    this.dirty = true;
  }

  loop() {
    this.pollGamepad();
    const now = performance.now();
    if (this.dirty && now - this.lastSend > 33) {
      this.dirty = false;
      this.lastSend = now;
      const scroll = this.pointer.scroll;
      this.pointer.scroll = 0;
      this.send({
        type: "input",
        keys: [...this.keys],
        buttons: [...this.buttons],
        x: Math.round(this.pointer.x),
        y: Math.round(this.pointer.y),
        down: this.pointer.down,
        button: this.pointer.button,
        scroll,
        lx: this.sticks.lx,
        ly: this.sticks.ly,
        rx: this.sticks.rx,
        ry: this.sticks.ry,
      });
    }
    requestAnimationFrame(() => this.loop());
  }
}
