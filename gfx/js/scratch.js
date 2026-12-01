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

	const registered = [];

	const Scratch = {
		ArgumentType,
		BlockType,
		BlockShape,
		TargetType,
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

	host.collectInfo = () =>
		JSON.stringify(registered.map((extension, index) => {
			const info = extension.getInfo();
			const blocks = [];
			for (const block of info.blocks || []) {
				if (
					!block || typeof block !== "object" ||
					typeof block.opcode !== "string"
				) continue;
				blocks.push({
					opcode: block.opcode,
					blockType: block.blockType || BlockType.COMMAND,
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

	host.runBlock = (index, opcode, args) => {
		const extension = registered[index];
		const func = extension[opcode];
		if (typeof func !== "function") {
			throw new Error(`Extension has no function '${opcode}'.`);
		}
		return func.call(extension, args, { stackFrame: {} });
	};
})();
