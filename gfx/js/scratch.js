(function () {
	"use strict";

	const g = globalThis;
	const host = g.__se;

	const stringify = (value) => {
		if (typeof value === "string") return value;
		try {
			if (value instanceof Error) return value.stack || String(value);
			if (typeof value === "object" && value !== null) {
				return JSON.stringify(value);
			}
		} catch (e) {}
		return String(value);
	};
	const logger = (level) => (...args) =>
		host.log(level, args.map(stringify).join(" "));
	g.console = {
		log: logger("log"),
		info: logger("log"),
		debug: logger("log"),
		warn: logger("warn"),
		error: logger("error"),
	};

	const ArgumentType = {
		ANGLE: "angle",
		BOOLEAN: "Boolean",
		COLOR: "color",
		NUMBER: "number",
		STRING: "string",
		MATRIX: "matrix",
		NOTE: "note",
		IMAGE: "image",
		COSTUME: "costume",
		SOUND: "sound",
	};
	const BlockType = {
		BOOLEAN: "Boolean",
		BUTTON: "button",
		LABEL: "label",
		COMMAND: "command",
		CONDITIONAL: "conditional",
		EVENT: "event",
		HAT: "hat",
		LOOP: "loop",
		REPORTER: "reporter",
		XML: "xml",
	};
	const BlockShape = { HEXAGONAL: 1, ROUND: 2, SQUARE: 3 };
	const TargetType = { SPRITE: "sprite", STAGE: "stage" };

	const isNotActuallyZero = (value) => {
		if (typeof value !== "string") return false;
		for (let i = 0; i < value.length; i++) {
			const code = value.charCodeAt(i);
			if ((code >= 48 && code <= 57) || code === 9) return false;
		}
		return true;
	};

	const hexToRgb = (hex) => {
		const match = /^#?([0-9a-f]{3}|[0-9a-f]{6})$/i.exec(hex);
		if (!match) return null;
		let digits = match[1];
		if (digits.length === 3) {
			digits = digits.split("").map((c) => c + c).join("");
		}
		const n = parseInt(digits, 16);
		return { r: (n >> 16) & 255, g: (n >> 8) & 255, b: n & 255 };
	};

	const Cast = {
		toNumber(value) {
			if (typeof value === "number") {
				return Number.isNaN(value) ? 0 : value;
			}
			const n = Number(value);
			return Number.isNaN(n) ? 0 : n;
		},

		toBoolean(value) {
			if (typeof value === "boolean") return value;
			if (typeof value === "string") {
				return !(value === "" || value === "0" ||
					value.toLowerCase() === "false");
			}
			return Boolean(value);
		},

		toString(value) {
			return String(value);
		},

		toRgbColorObject(value) {
			if (typeof value === "string" && value.charAt(0) === "#") {
				const rgb = hexToRgb(value);
				return rgb ? { ...rgb, a: 255 } : { r: 0, g: 0, b: 0, a: 255 };
			}
			const decimal = Cast.toNumber(value);
			const a = (decimal >> 24) & 255;
			return {
				r: (decimal >> 16) & 255,
				g: (decimal >> 8) & 255,
				b: decimal & 255,
				a: a > 0 ? a : 255,
			};
		},

		toRgbColorList(value) {
			const color = Cast.toRgbColorObject(value);
			return [color.r, color.g, color.b];
		},

		isWhiteSpace(value) {
			return value === null ||
				(typeof value === "string" && value.trim().length === 0);
		},

		compare(v1, v2) {
			let n1 = Number(v1);
			let n2 = Number(v2);
			if (n1 === 0 && isNotActuallyZero(v1)) n1 = NaN;
			else if (n2 === 0 && isNotActuallyZero(v2)) n2 = NaN;

			if (Number.isNaN(n1) || Number.isNaN(n2)) {
				const s1 = String(v1).toLowerCase();
				const s2 = String(v2).toLowerCase();
				if (s1 < s2) return -1;
				if (s1 > s2) return 1;
				return 0;
			}
			if (
				(n1 === Infinity && n2 === Infinity) ||
				(n1 === -Infinity && n2 === -Infinity)
			) return 0;
			return n1 - n2;
		},

		isInt(value) {
			if (typeof value === "number") {
				return Number.isNaN(value) || value === Math.floor(value);
			}
			if (typeof value === "boolean") return true;
			if (typeof value === "string") return value.indexOf(".") < 0;
			return false;
		},

		LIST_INVALID: "INVALID",
		LIST_ALL: "ALL",

		toListIndex(index, length, acceptAll) {
			if (typeof index !== "number") {
				if (index === "all") {
					return acceptAll ? Cast.LIST_ALL : Cast.LIST_INVALID;
				}
				if (index === "last") {
					return length > 0 ? length : Cast.LIST_INVALID;
				}
				if (index === "random" || index === "any") {
					return length > 0
						? 1 + Math.floor(Math.random() * length)
						: Cast.LIST_INVALID;
				}
			}
			index = Math.floor(Cast.toNumber(index));
			return index < 1 || index > length ? Cast.LIST_INVALID : index;
		},
	};

	const getLocale =
		() => (typeof host.locale === "function" ? host.locale() : "en");

	const createTranslate = () => {
		let translations = {};

		const lookup = (id) => {
			const locale = getLocale().toLowerCase();
			const candidates = [locale, locale.split("-")[0]];
			for (const candidate of candidates) {
				for (const key of Object.keys(translations)) {
					const keyLower = key.toLowerCase().replace(/_/g, "-");
					if (
						keyLower === candidate && translations[key] &&
						typeof translations[key][id] === "string"
					) {
						return translations[key][id];
					}
				}
			}
			return null;
		};

		const translate = (message, args) => {
			if (typeof message === "string") message = { default: message };
			else if (!message || typeof message !== "object") {
				throw new Error("unsupported data type in translate()");
			}
			const id = typeof message.id === "string"
				? message.id
				: `_${message.default}`;
			const text = lookup(id) ?? String(message.default);
			if (!args) return text;
			return text.replace(
				/\{\s*([^{},\s]+)\s*\}/g,
				(whole, name) =>
					Object.prototype.hasOwnProperty.call(args, name)
						? String(args[name])
						: whole,
			);
		};

		translate.setup = (newTranslations) => {
			if (newTranslations) translations = newTranslations;
		};
		Object.defineProperty(translate, "language", {
			configurable: true,
			enumerable: true,
			get: getLocale,
		});
		return translate;
	};

	const checkExternalURL = (url) => {
		url = String(url);
		if (!/^(https?|data|blob):/i.test(url)) {
			throw new Error(`Unsupported URL: ${url}`);
		}
		return url;
	};
	const canOpenURL = () =>
		typeof host.canOpenUrl === "function" && !!host.canOpenUrl();
	const openExternalURL = (url) =>
		typeof host.openUrl === "function" && !!host.openUrl(String(url));
	const external = {
		async fetch(url) {
			url = checkExternalURL(url);
			const response = await g.fetch(url);
			if (!response.ok) {
				throw new Error(`HTTP ${response.status} fetching ${url}`);
			}
			return response;
		},
		async blob(url) {
			return (await external.fetch(url)).blob();
		},
		async dataURL(url) {
			const blob = await external.blob(url);
			return new Promise((resolve, reject) => {
				const reader = new FileReader();
				reader.onload = () => resolve(reader.result);
				reader.onerror = () => reject(reader.error);
				reader.readAsDataURL(blob);
			});
		},
		async evalAndReturn(url, returnExpression) {
			const text = await (await external.fetch(url)).text();
			return new Function(`${text}\nreturn ${returnExpression};`)();
		},
		async importModule(url) {
			const text = await (await external.fetch(url)).text();
			if (
				/^\s*import\s*[\w{*'"]/m.test(text) ||
				/\bimport\s*\(/.test(text)
			) {
				throw new Error(
					`Scratch.external.importModule(): ${url} imports other modules, which is not supported.`,
				);
			}
			const names = [];
			let source = text.replace(
				/^export\s+default\s+(?:async\s+)?(function\*?|class)\s+(\w+)/gm,
				(match, kind, name) => {
					names.push(["default", name]);
					return match.replace(/^export\s+default\s+/, "");
				},
			);
			source = source.replace(
				/^export\s+default\s+/gm,
				"__exports.default = ",
			);
			source = source.replace(
				/^export\s+(?:async\s+)?(?:function\*?|class|const|let|var)\s+(\w+)/gm,
				(match, name) => {
					names.push([name, name]);
					return match.replace(/^export\s+/, "");
				},
			);
			source = source.replace(
				/^export\s*\{([^}]*)\}\s*;?/gm,
				(match, list) => {
					for (const item of list.split(",")) {
						const parts = item.trim().split(/\s+as\s+/);
						if (parts[0]) {
							names.push([parts[1] || parts[0], parts[0]]);
						}
					}
					return "";
				},
			);
			const assignments = names
				.map(([exported, local]) =>
					`__exports[${JSON.stringify(exported)}] = ${local};`
				)
				.join("\n");
			return new Function(
				`const __exports = {};\n${source}\n${assignments}\nreturn __exports;`,
			)();
		},
	};

	const registered = [];

	const Scratch = {
		ArgumentType,
		BlockType,
		BlockShape,
		TargetType,
		Cast,
		translate: createTranslate(),
		external,
		canFetch: async () => true,
		fetch: async (url, options) => g.fetch(url, options),
		canOpenWindow: async () => canOpenURL(),
		canRedirect: async () => canOpenURL(),
		canDownload: async () => false,
		canEmbed: async () => false,
		canRecordAudio: async () => false,
		canRecordVideo: async () => false,
		canReadClipboard: async () => false,
		canNotify: async () => false,
		canGeolocate: async () => false,
		openWindow: async (url) => {
			if (!canOpenURL() || !openExternalURL(url)) {
				throw new Error(`Permission to open tab ${url} rejected.`);
			}
		},
		redirect: async (url) => {
			if (!canOpenURL() || !openExternalURL(url)) {
				throw new Error(`Permission to redirect to ${url} rejected.`);
			}
		},
		download: async (_url, name) => {
			throw new Error(`Permission to download ${name} rejected.`);
		},
		extensions: {
			unsandboxed: true,
			register(extensionObject) {
				if (
					!extensionObject ||
					typeof extensionObject.getInfo !== "function"
				) {
					throw new Error(
						"Scratch.extensions.register() needs an object with a getInfo() method.",
					);
				}
				registered.push(extensionObject);
			},
		},
	};
	g.Scratch = Scratch;

	const funcSpecs = [];

	host.collectInfo = () =>
		JSON.stringify(registered.map((extension, index) => {
			const info = extension.getInfo();
			(host.loadedExtensionIds = host.loadedExtensionIds || []).push(
				String(info.id),
			);
			const blocks = [];
			for (const block of info.blocks || []) {
				if (
					!block || typeof block !== "object" ||
					typeof block.opcode !== "string"
				) continue;
				const blockType = block.blockType || BlockType.COMMAND;
				const isHat = blockType === BlockType.HAT ||
					blockType === BlockType.EVENT;
				if (
					typeof block.func === "string" ||
					typeof block.func === "function"
				) {
					(funcSpecs[index] = funcSpecs[index] || {})[block.opcode] =
						block.func;
				}
				blocks.push({
					opcode: block.opcode,
					blockType,
					isEdgeActivated: isHat
						? block.isEdgeActivated === undefined
							? true
							: !!block.isEdgeActivated
						: false,
					shouldRestartExistingThreads: !!block
						.shouldRestartExistingThreads,
				});
			}
			return {
				index,
				id: String(info.id),
				name: String(info.name || info.id),
				blocks,
				menus: Object.keys(info.menus || {}),
			};
		}));

	const PENDING = "\u0000pending";
	const slots = new Map();

	const isThenable = (value) =>
		value !== null &&
		(typeof value === "object" || typeof value === "function") &&
		typeof value.then === "function";

	const frames = new Map();
	host.frameFor = (key) => {
		let frame = frames.get(key);
		if (!frame) {
			frame = {};
			frames.set(key, frame);
		}
		return frame;
	};
	host.endFrame = (key) => {
		frames.delete(key);
		slots.delete(key);
	};
	host.clearFrames = () => {
		frames.clear();
	};

	const YIELD = "\u0000yield";
	const STOP = "\u0000stop";

	const funcFor = (index, opcode) => {
		const extension = registered[index];
		const spec = (funcSpecs[index] || {})[opcode];
		const func = typeof spec === "function"
			? spec
			: extension[typeof spec === "string" ? spec : opcode];
		if (typeof func !== "function") {
			throw new Error(`Extension has no function '${opcode}'.`);
		}
		return { extension, func };
	};

	const callBlock = (
		index,
		opcode,
		args,
		key,
		targetId,
		threadKey,
		blockId,
	) => {
		const { extension, func } = funcFor(index, opcode);
		const util = host.makeUtil
			? host.makeUtil(targetId, key, threadKey, blockId)
			: { stackFrame: host.frameFor(key) };
		const result = func.call(extension, args, util);
		if (!isThenable(result)) return { util, result };

		const slot = {
			state: "pending",
			value: undefined,
			error: undefined,
			util,
		};
		slots.set(key, slot);
		result.then(
			(value) => {
				slot.state = "done";
				slot.value = value;
			},
			(error) => {
				slot.state = "error";
				slot.error = error;
			},
		);
		return { util, pending: true };
	};

	const finishBlock = (key, util, result) => {
		if (util._stopScript) {
			frames.delete(key);
			return STOP;
		}
		if (util._yielded) {
			util._yielded = false;
			return YIELD;
		}
		frames.delete(key);
		return result;
	};

	const finishBranch = (key, util, result, defaultIsLoop) => {
		if (util._stopScript) {
			frames.delete(key);
			return STOP;
		}
		if (util._yielded) {
			util._yielded = false;
			return YIELD;
		}
		let branch;
		let isLoop;
		if (result === undefined && util._startedBranch) {
			branch = +util._startedBranch[0] || 1;
			isLoop = !!util._startedBranch[1];
		} else {
			branch = +result;
			isLoop = !!defaultIsLoop;
		}
		if (!(branch >= 1)) {
			frames.delete(key);
			return false;
		}
		return `\u0000branch:${Math.floor(branch)}:${isLoop ? 1 : 0}`;
	};

	const takeSlot = (key) => {
		const slot = slots.get(key);
		if (!slot) {
			throw new Error(
				"Lost the pending result of an asynchronous block.",
			);
		}
		if (slot.state === "pending") return null;
		slots.delete(key);
		if (slot.state === "error") {
			frames.delete(key);
			throw slot.error;
		}
		return slot;
	};

	host.runBlock = (
		index,
		opcode,
		args,
		key,
		targetId,
		threadKey,
		blockId,
	) => {
		const call = callBlock(
			index,
			opcode,
			args,
			key,
			targetId,
			threadKey,
			blockId,
		);
		return call.pending
			? PENDING
			: finishBlock(key, call.util, call.result);
	};

	host.pollBlock = (key) => {
		const slot = takeSlot(key);
		return slot ? finishBlock(key, slot.util, slot.value) : PENDING;
	};

	host.runBranch = (
		index,
		opcode,
		args,
		key,
		targetId,
		threadKey,
		blockId,
		defaultIsLoop,
	) => {
		const call = callBlock(
			index,
			opcode,
			args,
			key,
			targetId,
			threadKey,
			blockId,
		);
		return call.pending
			? PENDING
			: finishBranch(key, call.util, call.result, defaultIsLoop);
	};

	host.pollBranch = (key, defaultIsLoop) => {
		const slot = takeSlot(key);
		return slot
			? finishBranch(key, slot.util, slot.value, defaultIsLoop)
			: PENDING;
	};

	host.runHat = (index, opcode, args, key, targetId, threadKey, blockId) => {
		const result = host.runBlock(
			index,
			opcode,
			args,
			key,
			targetId,
			threadKey,
			blockId,
		);
		return result === PENDING ? PENDING : Boolean(result);
	};
	host.pollHat = (key) => {
		const result = host.pollBlock(key);
		return result === PENDING ? PENDING : Boolean(result);
	};
})();
