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
				sounds: [],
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
		}
		setSize(size) {
			native.set(this.id, "size", size);
		}
		setVisible(visible) {
			native.set(this.id, "visible", visible);
		}
		setCostume(index) {
			native.set(this.id, "currentCostume", index);
		}
		setRotationStyle(style) {
			native.set(this.id, "rotationStyle", style);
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
			return [];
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
			},
		});
	}

	const runtime = new Emitter();
	const stageInfo = () => JSON.parse(native.stage());
	const extensionStorage = {};

	const keyboard = {
		getKeyIsDown: (key) => native.keyDown(String(key)),
	};
	const mouse = {
		getScratchX: () => JSON.parse(native.mouse()).x,
		getScratchY: () => JSON.parse(native.mouse()).y,
		getIsDown: () => JSON.parse(native.mouse()).down,
	};

	Object.defineProperties(runtime, {
		targets: {
			enumerable: true,
			get() {
				refreshTargets();
				return targetInfos.map((info) => getTarget(info.id));
			},
		},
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
		extensionStorage,
		runtimeOptions: { maxClones: 300, miscLimits: true, fencing: true },
		ioDevices: { keyboard, mouse },
		setRuntimeOptions() {},
		getTargetForStage() {
			refreshTargets();
			const info = targetInfos.find((entry) => entry.isStage);
			return info ? getTarget(info.id) : undefined;
		},
		getTargetById(id) {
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
	runtime.interpolationEnabled = false;
	runtime.setInterpolation = () => {};
	runtime.frameLoop = {
		get framerate() {
			return stageInfo().fps;
		},
		setFramerate() {
			console.warn(
				"Changing the framerate from an extension is not supported.",
			);
		},
		stepCallback() {},
	};

	Scratch.vm = vm;

	host.vmEmit = (event, ...args) => {
		if (event === "BEFORE_EXECUTE") frame++;
		if (event === "PROJECT_STOP_ALL") {
			host.clearFrames();
			threadsById.clear();
		}
		runtime.emit(event, ...args);
		vm.emit(event, ...args);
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
				util.stackFrame.timer = { start: host.now(), duration };
			},
			stackTimerFinished() {
				const timer = util.stackFrame.timer;
				return host.now() - timer.start >= timer.duration;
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
