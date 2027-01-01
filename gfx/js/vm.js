(function () {
	"use strict";

	const g = globalThis;
	const host = g.__se;
	const native = host.vm;
	const Scratch = g.Scratch;

	class Emitter {
		constructor() {
			Object.defineProperty(this, "_events", { value: new Map() });
		}
		on(event, listener) {
			const list = this._events.get(event) || [];
			list.push({ listener, once: false });
			this._events.set(event, list);
			return this;
		}
		once(event, listener) {
			const list = this._events.get(event) || [];
			list.push({ listener, once: true });
			this._events.set(event, list);
			return this;
		}
		off(event, listener) {
			const list = this._events.get(event);
			if (list) {
				this._events.set(
					event,
					list.filter((entry) => entry.listener !== listener),
				);
			}
			return this;
		}
		removeAllListeners(event) {
			if (event === undefined) this._events.clear();
			else this._events.delete(event);
			return this;
		}
		emit(event, ...args) {
			const list = this._events.get(event);
			if (!list || list.length === 0) return false;
			for (const entry of list.slice()) {
				if (entry.once) this.off(event, entry.listener);
				try {
					entry.listener.apply(this, args);
				} catch (error) {
					console.error(error);
				}
			}
			return true;
		}
		listenerCount(event) {
			return (this._events.get(event) || []).length;
		}
	}
	Emitter.prototype.addListener = Emitter.prototype.on;
	Emitter.prototype.removeListener = Emitter.prototype.off;

	const targetCache = new Map();
	let targetsFrame = -1;
	const invalidateTargets = () => {
		targetsFrame = -1;
	};
	let frame = 0;
	let targetInfos = [];

	const refreshTargets = () => {
		if (targetsFrame === frame) return;
		targetsFrame = frame;
		targetInfos = JSON.parse(native.targets());
		const alive = new Set(targetInfos.map((info) => info.id));
		for (const id of Array.from(targetCache.keys())) {
			if (!alive.has(id)) targetCache.delete(id);
		}
	};
	const getTarget = (id) => {
		refreshTargets();
		let target = targetCache.get(id);
		if (!target) {
			const info = targetInfos.find((entry) => entry.id === id);
			if (!info) return undefined;
			target = new Target(id, info);
			targetCache.set(id, target);
		}
		return target;
	};

	class Variable {
		constructor(target, info) {
			this.id = info.id;
			this.name = info.name;
			this.type = info.type;
			Object.defineProperty(this, "_target", { value: target });
		}
		get value() {
			if (this.type === "broadcast_msg") return this.name;
			const value = native.varGet(this._target.id, this.id, this.type);
			return this.type === "list" ? JSON.parse(value) : value;
		}
		set value(value) {
			if (this.type === "broadcast_msg") return;
			native.varSet(
				this._target.id,
				this.id,
				this.type,
				this.type === "list" ? JSON.stringify(value) : value,
			);
		}
	}

	const EFFECTS = [
		"color",
		"fisheye",
		"whirl",
		"pixelate",
		"mosaic",
		"brightness",
		"ghost",
	];

	class Target {
		constructor(id, info) {
			Object.defineProperty(this, "id", { value: id, enumerable: true });
			Object.defineProperty(this, "_info", {
				value: info,
				writable: true,
			});
			const effects = {};
			for (const effect of EFFECTS) {
				Object.defineProperty(effects, effect, {
					enumerable: true,
					get: () => native.get(id, "effects." + effect),
					set: (value) => native.set(id, "effects." + effect, value),
				});
			}
			Object.defineProperty(this, "effects", {
				value: effects,
				enumerable: true,
			});
		}
		get isStage() {
			return this._info.isStage;
		}
		get isOriginal() {
			return !this._info.isClone;
		}
		get drawableID() {
			return this.id;
		}
		get renderer() {
			return runtime.renderer;
		}
		get runtime() {
			return runtime;
		}
		get dragging() {
			return false;
		}
		emit() {}
		get sprite() {
			const target = this;
			return {
				get name() {
					return target.getName();
				},
				get costumes() {
					return target.getCostumes();
				},
				get clones() {
					const original = target._info.isClone
						? getTarget(target._info.original)
						: target;
					return [original, ...original.clones];
				},
				get sounds() {
					return target.getSounds();
				},
			};
		}
		getName() {
			return native.get(this.id, "name");
		}
		get clones() {
			refreshTargets();
			const original = this._info.isClone ? this._info.original : this.id;
			return targetInfos.filter((info) =>
				info.isClone && info.original === original
			)
				.sort((a, b) => a.spawn - b.spawn).map((info) =>
					getTarget(info.id)
				);
		}
		setXY(x, y) {
			native.setXY(this.id, Number(x), Number(y));
		}
		setDirection(direction) {
			native.set(this.id, "direction", direction);
			touchOverrides(this, "direction");
		}
		setSize(size) {
			native.set(this.id, "size", size);
			touchOverrides(this, "size");
		}
		setVisible(visible) {
			native.set(this.id, "visible", visible);
		}
		setCostume(index) {
			native.set(this.id, "currentCostume", index);
			touchOverrides(this, "currentCostume");
		}
		setRotationStyle(style) {
			native.set(this.id, "rotationStyle", style);
			touchOverrides(this, "rotationStyle");
		}
		isTouchingSprite(spriteName) {
			const other = runtime.getSpriteTargetByName(spriteName);
			return other ? native.touchingTarget(this.id, other.id) : false;
		}
		getCostumes() {
			return JSON.parse(native.costumes(this.id));
		}
		getCurrentCostume() {
			return this.getCostumes()[this.currentCostume];
		}
		getCostumeIndexByName(name) {
			return this.getCostumes().findIndex((costume) =>
				costume.name === String(name)
			);
		}
		getSounds() {
			return JSON.parse(native.sounds(this.id));
		}
		getLayerOrder() {
			return 0;
		}
		get variables() {
			const variables = {};
			for (const info of JSON.parse(native.variables(this.id))) {
				variables[info.id] = new Variable(this, info);
			}
			return variables;
		}
		lookupVariableById(id) {
			const own = this.variables[id];
			if (own) return own;
			const stage = runtime.getTargetForStage();
			return stage && stage !== this ? stage.variables[id] : undefined;
		}
		lookupVariableByNameAndType(name, type = "", skipStage = false) {
			const find = (target) =>
				Object.values(target.variables).find((variable) =>
					variable.name === name && variable.type === type
				);
			const own = find(this);
			if (own || skipStage) return own;
			const stage = runtime.getTargetForStage();
			return stage && stage !== this ? find(stage) : undefined;
		}
		lookupBroadcastMsg(id, name) {
			return this.lookupVariableByNameAndType(name, "broadcast_msg");
		}
		makeClone() {
			const id = native.makeClone(this.id);
			if (id < 0) return null;
			invalidateTargets();
			return getTarget(id);
		}
		goBehindOther() {}
		goToFront() {}
		goToBack() {}
		isSprite() {
			return !this._info.isStage;
		}
		dispose() {
			if (this._info.isStage) return;
			native.deleteTarget(this.id);
			invalidateTargets();
		}
		deleteMonitor() {}
	}
	for (
		const property of [
			"x",
			"y",
			"direction",
			"size",
			"visible",
			"draggable",
			"currentCostume",
			"rotationStyle",
			"volume",
		]
	) {
		Object.defineProperty(Target.prototype, property, {
			enumerable: true,
			get() {
				return native.get(this.id, property);
			},
			set(value) {
				native.set(this.id, property, value);
				touchOverrides(this, property);
			},
		});
	}

	for (const property of ["width", "height"]) {
		Object.defineProperty(Target.prototype, property, {
			enumerable: true,
			get() {
				return native.get(this.id, property);
			},
		});
	}

	// These are mostly for dedicated support for extensions like Stretch that would typically not be supported
	const overridable = {
		_getRenderedDirectionAndScale: {
			triggers: ["direction", "size", "rotationStyle", "currentCostume"],
			default() {
				const size = this.size;
				const style = this.rotationStyle;
				let direction = this.direction;
				let scale = [size, size];
				if (style === "don't rotate") {
					direction = 90;
				} else if (style === "left-right") {
					direction = 90;
					scale = [(this.direction < 0 ? -1 : 1) * size, size];
				}
				return { direction, scale };
			},
			apply(target, replacement) {
				const base = overridable._getRenderedDirectionAndScale.default
					.call(target);
				let result;
				try {
					result = replacement.call(target);
				} catch (error) {
					console.error(error);
					return;
				}
				const ratio = (changed, original) => {
					const value = Math.abs(changed / original);
					return Number.isFinite(value) ? value * 100 : 100;
				};
				const scale = (result && result.scale) || base.scale;
				native.set(
					target.id,
					"stretchX",
					ratio(scale[0], base.scale[0]),
				);
				native.set(
					target.id,
					"stretchY",
					ratio(scale[1], base.scale[1]),
				);
			},
		},
	};

	let prototypeOverridden = false;
	const applyOverride = (target, name) => {
		const spec = overridable[name];
		const replacement = target[name];
		const active = replacement !== spec.default;
		if (
			!active &&
			!(target._appliedOverrides && target._appliedOverrides[name])
		) return;
		if (!target._appliedOverrides) {
			Object.defineProperty(target, "_appliedOverrides", {
				value: {},
				writable: true,
			});
		}
		target._appliedOverrides[name] = active;
		spec.apply(target, replacement);
	};
	const touchOverrides = (target, property) => {
		if (!prototypeOverridden && !target._appliedOverrides) return;
		for (const name of Object.keys(overridable)) {
			if (overridable[name].triggers.includes(property)) {
				applyOverride(target, name);
			}
		}
	};
	for (const name of Object.keys(overridable)) {
		const spec = overridable[name];
		Object.defineProperty(Target.prototype, name, {
			configurable: true,
			get() {
				return (this._replaced && this._replaced[name]) ||
					spec.prototypeReplacement || spec.default;
			},
			set(replacement) {
				if (this === Target.prototype) {
					spec.prototypeReplacement = replacement;
					prototypeOverridden = true;
					for (const target of runtime.targets) {
						applyOverride(target, name);
					}
					return;
				}
				if (!this._replaced) {
					Object.defineProperty(this, "_replaced", { value: {} });
				}
				this._replaced[name] = replacement;
				applyOverride(this, name);
			},
		});
	}

	const md5Hex = (bytes) => {
		const K = new Int32Array(64);
		for (let i = 0; i < 64; i++) {
			K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 4294967296) | 0;
		}
		const S = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21];
		const length = bytes.length;
		const padded = new Uint8Array(((length + 8) >> 6 << 6) + 64);
		padded.set(bytes);
		padded[length] = 0x80;
		const view = new DataView(padded.buffer);
		view.setUint32(padded.length - 8, (length << 3) >>> 0, true);
		view.setUint32(padded.length - 4, Math.floor(length / 536870912), true);
		let a0 = 0x67452301,
			b0 = 0xefcdab89 | 0,
			c0 = 0x98badcfe | 0,
			d0 = 0x10325476;
		for (let offset = 0; offset < padded.length; offset += 64) {
			let a = a0, b = b0, c = c0, d = d0;
			for (let i = 0; i < 64; i++) {
				let f, g;
				if (i < 16) {
					f = (b & c) | (~b & d);
					g = i;
				} else if (i < 32) {
					f = (d & b) | (~d & c);
					g = (5 * i + 1) & 15;
				} else if (i < 48) {
					f = b ^ c ^ d;
					g = (3 * i + 5) & 15;
				} else {
					f = c ^ (b | ~d);
					g = (7 * i) & 15;
				}
				const rotated =
					(a + f + K[i] + view.getInt32(offset + g * 4, true)) | 0;
				const shift = S[(i >> 4) * 4 + (i & 3)];
				a = d;
				d = c;
				c = b;
				b = (b + ((rotated << shift) | (rotated >>> (32 - shift)))) | 0;
			}
			a0 = (a0 + a) | 0;
			b0 = (b0 + b) | 0;
			c0 = (c0 + c) | 0;
			d0 = (d0 + d) | 0;
		}
		const out = new DataView(new ArrayBuffer(16));
		out.setInt32(0, a0, true);
		out.setInt32(4, b0, true);
		out.setInt32(8, c0, true);
		out.setInt32(12, d0, true);
		return Array.from(
			new Uint8Array(out.buffer),
			(byte) => byte.toString(16).padStart(2, "0"),
		).join("");
	};

	const AssetType = {
		ImageBitmap: {
			contentType: "image/png",
			name: "ImageBitmap",
			runtimeFormat: "png",
			immutable: true,
		},
		ImageVector: {
			contentType: "image/svg+xml",
			name: "ImageVector",
			runtimeFormat: "svg",
			immutable: true,
		},
		Project: {
			contentType: "application/json",
			name: "Project",
			runtimeFormat: "json",
			immutable: false,
		},
		Sound: {
			contentType: "audio/x-wav",
			name: "Sound",
			runtimeFormat: "wav",
			immutable: true,
		},
		Sprite: {
			contentType: "application/json",
			name: "Sprite",
			runtimeFormat: "json",
			immutable: true,
		},
	};
	const DataFormat = {
		JPG: "jpg",
		JSON: "json",
		MP3: "mp3",
		PNG: "png",
		SB2: "sb2",
		SB3: "sb3",
		SVG: "svg",
		WAV: "wav",
		GIF: "gif",
		BMP: "bmp",
		WEBP: "webp",
		OGG: "ogg",
		TTF: "ttf",
		OTF: "otf",
		WOFF: "woff",
		WOFF2: "woff2",
	};

	class Asset {
		constructor(assetType, assetId, dataFormat, data, generateId) {
			this.assetType = assetType;
			this.assetId = assetId;
			this.dataFormat = dataFormat || assetType.runtimeFormat;
			this.data = null;
			if (data) this.setData(data, dataFormat, generateId);
		}
		setData(data, dataFormat, generateId) {
			if (dataFormat && !this.dataFormat) this.dataFormat = dataFormat;
			this.data = data instanceof Uint8Array
				? data
				: new Uint8Array(data);
			if (generateId) this.assetId = md5Hex(this.data);
		}
	}

	const storage = {
		Asset,
		AssetType,
		DataFormat,
		createAsset(assetType, dataFormat, data, assetId, generateId) {
			if (!dataFormat) {
				throw new Error("Tried to create asset without a dataFormat");
			}
			if (!assetId && !generateId) {
				throw new Error("Tried to create asset without an assetId");
			}
			const asset = new Asset(assetType, assetId, dataFormat);
			asset.setData(data, dataFormat, generateId);
			return asset;
		},
	};

	const runtime = new Emitter();
	const stageInfo = () => JSON.parse(native.stage());
	const stores = new Map();
	const openStore = (name) => {
		let store = stores.get(name);
		if (!store) {
			const data = JSON.parse(host.projectStorageLoad(name));
			const saved = new Map(
				Object.entries(data).map((
					[key, value],
				) => [key, JSON.stringify(value)]),
			);
			store = { data, saved };
			stores.set(name, store);
		}
		return store;
	};

	const keyboard = {
		getKeyIsDown: (key) => native.keyDown(String(key)),
	};
	const mouse = {
		getScratchX: () => JSON.parse(native.mouse()).x,
		getScratchY: () => JSON.parse(native.mouse()).y,
		getIsDown: () => JSON.parse(native.mouse()).down,
	};

	const engineOptions = () => JSON.parse(native.options());
	const runtimeOptions = {};
	Object.defineProperties(runtimeOptions, {
		fencing: { enumerable: true, get: () => engineOptions().fencing },
		miscLimits: { enumerable: true, get: () => engineOptions().miscLimits },
		maxClones: {
			enumerable: true,
			get() {
				const value = engineOptions().maxClones;
				return value < 0 ? Infinity : value;
			},
		},
	});
	const userData = {
		_username: "",
		postData(data) {
			if (data && typeof data.username === "string") {
				this._username = data.username;
				native.setUsername(data.username);
			}
		},
	};
	const setOption = (name, value) =>
		native.setOption(
			name,
			value === true ? 1 : value === false ? 0 : value,
		);

	Object.defineProperties(runtime, {
		targets: {
			enumerable: true,
			get() {
				refreshTargets();
				return targetInfos.map((info) => getTarget(info.id));
			},
		},
		turboMode: { enumerable: true, get: () => engineOptions().turbo },
		runtimeOptions: { enumerable: true, get: () => runtimeOptions },
		stageWidth: { enumerable: true, get: () => stageInfo().width },
		stageHeight: { enumerable: true, get: () => stageInfo().height },
		_cloneCounter: {
			enumerable: true,
			get: () => JSON.parse(native.cloneCounter()).count,
		},
		currentStepTime: {
			enumerable: true,
			get: () => 1000 / (stageInfo().fps || 30),
		},
	});
	Object.assign(runtime, {
		isPackaged: true,
		storage,
		ioDevices: { keyboard, mouse, userData },
		getTargetForStage() {
			refreshTargets();
			const info = targetInfos.find((entry) => entry.isStage);
			return info ? getTarget(info.id) : undefined;
		},
		getTargetById(id) {
			if (typeof id === "string" && /^\d+$/.test(id)) id = Number(id);
			return typeof id === "number" ? getTarget(id) : undefined;
		},
		getSpriteTargetByName(name) {
			refreshTargets();
			const info = targetInfos.find((entry) =>
				!entry.isStage && !entry.isClone && entry.name === String(name)
			);
			return info ? getTarget(info.id) : undefined;
		},
		addTarget() {},
		stopForTarget(target) {
			if (target) native.stopTarget(target.id);
		},
		disposeTarget(target) {
			if (target && !target._info.isStage) {
				native.deleteTarget(target.id);
				invalidateTargets();
			}
		},
		clonesAvailable() {
			const counter = JSON.parse(native.cloneCounter());
			return counter.count < counter.max;
		},
		changeCloneCounter() {},
		ext_scratch3_control: {
			_createClone(requestedTarget, target) {
				const cloneTarget = requestedTarget === "_myself_"
					? target
					: runtime.getSpriteTargetByName(requestedTarget);
				if (!cloneTarget) return;
				const clone = cloneTarget.makeClone();
				if (clone) {
					runtime.addTarget(clone);
					clone.goBehindOther(cloneTarget);
				}
			},
		},
		getEditingTarget() {
			return runtime.getTargetForStage();
		},
		requestRedraw() {
			native.requestRedraw();
		},
		startHats(opcode, matchFields, target) {
			const started = JSON.parse(
				native.startHats(
					String(opcode),
					JSON.stringify(matchFields || {}),
					target ? target.id : -1,
				),
			);
			return started === null
				? undefined
				: started.map((id) => host.threadFor(id));
		},
	});

	const storeOf = (target) => {
		if (!target._store) {
			const name = native.storageName(target.id);
			Object.defineProperty(target, "_store", {
				value: name ? openStore(name) : { data: {} },
			});
		}
		return target._store;
	};
	for (
		const [object, store] of [
			[runtime, () => openStore("")],
			[Target.prototype, storeOf],
		]
	) {
		Object.defineProperty(object, "extensionStorage", {
			enumerable: true,
			get() {
				return store(this).data;
			},
			set(value) {
				store(this).data = value;
			},
		});
	}

	const threadsById = new Map();

	class Thread {
		constructor(id) {
			Object.defineProperty(this, "id", { value: id });
			Object.defineProperty(this, "_context", {
				value: null,
				writable: true,
			});
			this.stackClick = false;
			this.isCompiled = false;
			this.status = 0;
		}
		getId() {
			return String(this.id);
		}
		get target() {
			const context = this._context;
			return context && context.targetId >= 0
				? getTarget(context.targetId)
				: undefined;
		}
		peekStack() {
			return this._context ? String(this._context.blockId) : null;
		}
		peekStackFrame() {
			return {
				executionContext: this._context
					? host.frameFor(this._context.key)
					: {},
				warpMode: false,
				isLoop: false,
			};
		}
		stopThisScript() {
			if (this._context) this._context.util._stopScript = true;
		}
	}

	host.threadFor = (id) => {
		if (!id) return new Thread(0);
		let thread = threadsById.get(id);
		if (!thread) {
			thread = new Thread(id);
			threadsById.set(id, thread);
		}
		return thread;
	};
	host.sweepThreads = (liveJson) => {
		if (threadsById.size === 0) return 0;
		const live = new Set(JSON.parse(liveJson));
		for (const id of Array.from(threadsById.keys())) {
			if (!live.has(id)) threadsById.delete(id);
		}
		return threadsById.size;
	};

	const vm = new Emitter();
	Object.assign(vm, {
		runtime,
		exports: { RenderedTarget: Target },
		extensionManager: {
			isExtensionLoaded: (id) =>
				(host.loadedExtensionIds || []).includes(id),
			refreshBlocks() {},
			getExtensionURLs: () => ({}),
			loadExtensionURL() {
				return Promise.reject(
					new Error(
						"Loading extensions from an extension is not supported.",
					),
				);
			},
		},
		deleteSprite(targetId) {
			const target = runtime.getTargetById(targetId);
			if (!target) return Promise.resolve(undefined);
			if (target.isStage) {
				throw new Error("Cannot delete non-sprite targets.");
			}
			native.deleteTarget(target.id);
			invalidateTargets();
			return Promise.resolve(() =>
				Promise.reject(
					new Error("Restoring a deleted sprite is not supported."),
				)
			);
		},
		renameSprite(targetId, newName) {
			const target = runtime.getTargetById(targetId);
			if (!target) throw new Error("No target with the given id.");
			if (target.isStage) throw new Error("Cannot rename the stage.");
			const taken = new Set(
				runtime.targets.filter((other) =>
					!other.isStage && other.isOriginal && other.id !== target.id
				).map((other) => other.getName()),
			);
			let name = String(newName);
			for (let n = 2; taken.has(name); n++) name = String(newName) + n;
			native.rename(target.id, name);
			invalidateTargets();
		},
		addCostume(md5ext, costumeObject, optTargetId) {
			const target = optTargetId === undefined
				? runtime.getEditingTarget()
				: runtime.getTargetById(optTargetId);
			if (!target) {
				return Promise.reject(
					new Error("No target with the given id."),
				);
			}
			const asset = costumeObject && costumeObject.asset;
			if (!asset || !asset.data) {
				return Promise.reject(
					new Error(
						"addCostume() needs costumeObject.asset with its data.",
					),
				);
			}
			const dataFormat = String(
				costumeObject.dataFormat || asset.dataFormat ||
					String(md5ext).split(".").pop(),
			).toLowerCase();
			const assetId = String(
				costumeObject.assetId || asset.assetId || md5Hex(asset.data),
			);
			const name = native.addCostume(
				target.id,
				String(
					costumeObject.name === undefined
						? "costume"
						: costumeObject.name,
				),
				assetId,
				`${assetId}.${dataFormat}`,
				dataFormat,
				asset.data,
				costumeObject.rotationCenterX === undefined
					? -6767.6767
					: Number(costumeObject.rotationCenterX),
				costumeObject.rotationCenterY === undefined
					? -6767.6767
					: Number(costumeObject.rotationCenterY),
				Number(costumeObject.bitmapResolution) || 1,
			);
			return name
				? Promise.resolve()
				: Promise.reject(new Error("The costume could not be added."));
		},
		addSound(soundObject, optTargetId) {
			const target = optTargetId === undefined
				? runtime.getEditingTarget()
				: runtime.getTargetById(optTargetId);
			if (!target) {
				return Promise.reject(
					new Error("No target with the given id."),
				);
			}
			const asset = soundObject && soundObject.asset;
			if (!asset || !asset.data) {
				return Promise.reject(
					new Error(
						"addSound() needs soundObject.asset with its data.",
					),
				);
			}
			const dataFormat = String(
				soundObject.dataFormat || soundObject.format ||
					asset.dataFormat ||
					String(soundObject.md5 || "").split(".").pop() || "wav",
			).toLowerCase();
			const assetId = String(
				soundObject.assetId || asset.assetId || md5Hex(asset.data),
			);
			const name = native.addSound(
				target.id,
				String(
					soundObject.name === undefined ? "sound" : soundObject.name,
				),
				assetId,
				`${assetId}.${dataFormat}`,
				dataFormat,
				asset.data,
			);
			return name
				? Promise.resolve()
				: Promise.reject(new Error("The sound could not be added."));
		},
		addSprite(input) {
			let argument;
			if (input instanceof ArrayBuffer || ArrayBuffer.isView(input)) {
				argument = input instanceof ArrayBuffer
					? new Uint8Array(input)
					: new Uint8Array(
						input.buffer,
						input.byteOffset,
						input.byteLength,
					);
			} else if (typeof input === "string") argument = input;
			else if (input && typeof input === "object") {
				argument = JSON.stringify(input);
			} else {return Promise.reject(
					new Error(
						"addSprite() needs a sprite3 file or the sprite's JSON.",
					),
				);}
			const result = JSON.parse(native.addSprite(argument));
			invalidateTargets();
			return result.error
				? Promise.reject(new Error(result.error))
				: Promise.resolve();
		},
		greenFlag() {
			native.greenFlag();
		},
		stopAll() {
			console.warn("vm.stopAll() is not supported yet.");
		},
		getLocale:
			() => (typeof host.locale === "function" ? host.locale() : "en"),
	});
	Object.defineProperty(vm, "editingTarget", {
		enumerable: true,
		get: () => runtime.getEditingTarget(),
	});

	runtime.extensionManager = vm.extensionManager;
	Object.defineProperty(runtime, "interpolationEnabled", {
		enumerable: true,
		get: () => engineOptions().interpolation,
	});
	runtime.setInterpolation = (enabled) => {
		enabled = !!enabled;
		if (enabled === engineOptions().interpolation) return;
		setOption("interpolation", enabled);
		host.vmEmit("INTERPOLATION_CHANGED", enabled);
	};
	runtime.frameLoop = {
		get framerate() {
			return stageInfo().fps;
		},
		setFramerate(fps) {
			const before = stageInfo().fps;
			setOption("fps", Number(fps) || 0);
			if (stageInfo().fps !== before) {
				host.vmEmit("FRAMERATE_CHANGED", fps);
			}
		},
		stepCallback() {},
	};
	runtime.setRuntimeOptions = (options) => {
		const before = {
			fencing: runtimeOptions.fencing,
			miscLimits: runtimeOptions.miscLimits,
			maxClones: runtimeOptions.maxClones,
		};
		if ("fencing" in options) setOption("fencing", !!options.fencing);
		if ("miscLimits" in options) {
			setOption("miscLimits", !!options.miscLimits);
		}
		if ("maxClones" in options) {
			const limit = Number(options.maxClones);
			setOption("maxClones", Number.isFinite(limit) ? limit : -1);
		}
		const after = {
			fencing: runtimeOptions.fencing,
			miscLimits: runtimeOptions.miscLimits,
			maxClones: runtimeOptions.maxClones,
		};
		if (JSON.stringify(before) !== JSON.stringify(after)) {
			host.vmEmit("RUNTIME_OPTIONS_CHANGED", after);
		}
	};
	runtime.requestTargetsUpdate = () => {};
	runtime.setStageSize = (width, height) => {
		const before = stageInfo();
		native.setStageSize(width, height);
		const after = stageInfo();
		if (before.width !== after.width || before.height !== after.height) {
			invalidateTargets();
			host.vmEmit("STAGE_SIZE_CHANGED", after.width, after.height);
		}
	};

	const renderer = new Emitter();
	Object.defineProperties(renderer, {
		useHighQualityRender: {
			enumerable: true,
			get: () => engineOptions().hqpen,
		},
	});
	renderer.setUseHighQualityRender = (enabled) => {
		const before = engineOptions().hqpen;
		setOption("hqpen", !!enabled);
		if (engineOptions().hqpen !== before) {
			renderer.emit("UseHighQualityRenderChanged", !!enabled);
		}
	};
	const costumeCache = new Map();
	const costumeOf = (id) => {
		const target = getTarget(id);
		if (!target) return null;
		const key = id + ":" + target.currentCostume;
		let entry = costumeCache.get(id);
		if (entry && entry.key === key) return entry.value;
		const infoText = native.costumeInfo(id);
		let value = null;
		if (infoText) {
			const info = JSON.parse(infoText);
			const mask = new Uint8Array(native.costumeMask(id));
			value = { info, mask };
		}
		costumeCache.set(id, { key, value });
		return value;
	};
	const skinFor = (id) => ({
		get size() {
			const costume = costumeOf(id);
			return costume ? [costume.info.w, costume.info.h] : [0, 0];
		},
		get rotationCenter() {
			const costume = costumeOf(id);
			return costume ? [costume.info.rcx, costume.info.rcy] : [0, 0];
		},
		updateSilhouette() {},
		isTouchingLinear([u, v]) {
			const costume = costumeOf(id);
			if (!costume || u < 0 || u > 1 || v < 0 || v > 1) return false;
			const { mw, mh } = costume.info;
			return costume
				.mask[
					Math.floor(v * (mh - 1)) * mw + Math.floor(u * (mw - 1))
				] === 1;
		},
	});
	const drawables = new Map();
	const drawableFor = (id) => {
		let drawable = drawables.get(id);
		if (!drawable) {
			const skin = skinFor(id);
			drawable = {
				id,
				skin,
				enabledEffects: 0,
				_convexHullPoints: [],
				get scale() {
					const size = native.get(id, "size");
					return [
						(size * native.get(id, "stretchX")) / 100,
						(size * native.get(id, "stretchY")) / 100,
					];
				},
				needsConvexHullPoints: () => true,
				setConvexHullPoints(points) {
					this._convexHullPoints = points;
				},
			};
			drawables.set(id, drawable);
		}
		return drawable;
	};
	renderer._allDrawables = new Proxy([], {
		get: (
			list,
			key,
		) => (/^\d+$/.test(String(key)) && getTarget(Number(key))
			? drawableFor(Number(key))
			: list[key]),
	});
	renderer._getConvexHullPointsForDrawable = (id) => {
		const costume = costumeOf(id);
		if (!costume) return [];
		const { w, h, mw, mh } = costume.info;
		const points = [];
		for (let y = 0; y < mh; y++) {
			let left = -1;
			let right = -1;
			for (let x = 0; x < mw; x++) {
				if (costume.mask[y * mw + x] === 1) {
					if (left < 0) left = x;
					right = x;
				}
			}
			if (left < 0) continue;
			const top = (y * h) / mh;
			const bottom = ((y + 1) * h) / mh;
			points.push([(left * w) / mw, top], [(left * w) / mw, bottom]);
			points.push([((right + 1) * w) / mw, top], [
				((right + 1) * w) / mw,
				bottom,
			]);
		}
		points.sort((a, b) => a[0] - b[0] || a[1] - b[1]);
		const cross = (o, a, b) =>
			(a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
		const build = (list) => {
			const chain = [];
			for (const point of list) {
				while (
					chain.length >= 2 &&
					cross(
							chain[chain.length - 2],
							chain[chain.length - 1],
							point,
						) <= 0
				) chain.pop();
				chain.push(point);
			}
			chain.pop();
			return chain;
		};
		if (points.length < 3) return points;
		const ring = build(points).concat(build(points.slice().reverse()));
		ring.push(ring[0]);
		return ring;
	};
	renderer.updateDrawableProperties = (id, properties) => {
		const target = getTarget(id);
		if (!target) return;
		if (properties.position) {
			target.setXY(properties.position[0], properties.position[1]);
		}
		if (typeof properties.direction === "number") {
			target.setDirection(properties.direction);
		}
	};
	vm.renderer = renderer;
	runtime.renderer = renderer;
	Scratch.renderer = renderer;
	vm.setTurboMode = (enabled) => {
		const before = engineOptions().turbo;
		setOption("turbo", !!enabled);
		if (before !== !!enabled) {
			host.vmEmit(enabled ? "TURBO_MODE_ON" : "TURBO_MODE_OFF");
		}
	};
	vm.setInterpolation = (enabled) => runtime.setInterpolation(enabled);
	vm.setRuntimeOptions = (options) => runtime.setRuntimeOptions(options);
	vm.setFramerate = (fps) => runtime.frameLoop.setFramerate(fps);
	vm.setStageSize = (width, height) => runtime.setStageSize(width, height);
	vm.postIOData = (device, data) => {
		const target = runtime.ioDevices[device];
		if (target && target.postData) target.postData(data);
	};

	Scratch.vm = vm;

	const changedEntries = ({ data, saved }) => {
		const current = data || {};
		const changes = [];
		for (const key of new Set([...saved.keys(), ...Object.keys(current)])) {
			let json;
			try {
				json = JSON.stringify(current[key]) ?? "null";
			} catch (error) {
				console.warn(
					`Could not save extensionStorage.${key}: ${error}`,
				);
				continue;
			}
			if (json === (saved.get(key) ?? "null")) continue;
			saved.set(key, json);
			changes.push(`${JSON.stringify(key)}:${json}`);
		}
		return changes;
	};
	const flushExtensionStorage = () => {
		const targets = [];
		for (const [name, store] of stores) {
			const changes = changedEntries(store);
			if (changes.length) {
				targets.push(`${JSON.stringify(name)}:{${changes.join(",")}}`);
			}
		}
		if (targets.length) {
			host.projectStorageSave(`{${targets.join(",")}}`);
		}
	};
	let lastStorageFlush = host.now();
	const flushLocalStorage = host.flush;
	host.flush = () => {
		flushLocalStorage();
		flushExtensionStorage();
	};

	host.vmTargetCreated = (id, sourceId) => {
		invalidateTargets();
		const target = getTarget(id);
		if (target) {
			runtime.emit(
				"targetWasCreated",
				target,
				sourceId >= 0 ? getTarget(sourceId) : undefined,
			);
		}
	};
	host.vmTargetRemoved = (id) => {
		const target = targetCache.get(id);
		if (!target) return;
		runtime.emit("targetWasRemoved", target);
		targetCache.delete(id);
	};

	host.vmEmit = (event, ...args) => {
		if (event === "BEFORE_EXECUTE") frame++;
		if (
			event === "PROJECT_LOADED" || event === "PROJECT_START" ||
			event === "PROJECT_STOP_ALL"
		) invalidateTargets();
		if (event === "PROJECT_STOP_ALL") {
			host.clearFrames();
			threadsById.clear();
		}
		runtime.emit(event, ...args);
		vm.emit(event, ...args);
		if (
			event === "BEFORE_EXECUTE" && host.now() - lastStorageFlush > 1000
		) {
			lastStorageFlush = host.now();
			flushExtensionStorage();
		}
	};

	host.makeUtil = (targetId, key, threadKey, blockId) => {
		const util = {
			_startedBranch: null,
			_yielded: false,
			get stackFrame() {
				return host.frameFor(key);
			},
			get target() {
				return targetId >= 0 ? getTarget(targetId) : undefined;
			},
			get runtime() {
				return runtime;
			},
			get thread() {
				const thread = host.threadFor(threadKey);
				thread._context = { targetId, key, blockId, util };
				return thread;
			},
			startBranch(branchNum, isLoop) {
				util._startedBranch = [branchNum, isLoop];
			},
			yield() {
				util._yielded = true;
			},
			yieldTick() {
				util._yielded = true;
			},
			stackTimerNeedsInit() {
				return !util.stackFrame.timer;
			},
			startStackTimer(duration) {
				const timer = { start: host.now(), duration };
				timer.timeElapsed = () => host.now() - timer.start;
				util.stackFrame.timer = timer;
				util.stackFrame.duration = duration;
			},
			stackTimerFinished() {
				const timer = util.stackFrame.timer;
				if (!timer) return true;
				const duration = util.stackFrame.duration;
				return timer.timeElapsed() >=
					(duration === undefined ? timer.duration : duration);
			},
			startHats: (opcode, fields) => runtime.startHats(opcode, fields),
			ioQuery: (device, func, args) =>
				runtime.ioDevices[device][func](...(args || [])),
			stopAll() {
				vm.stopAll();
			},
		};
		return util;
	};
})();
