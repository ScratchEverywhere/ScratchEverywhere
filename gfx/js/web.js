(function () {
	"use strict";

	const g = globalThis;
	const host = g.__se;
	const now = () => host.now();

	const define = (name, value) => {
		Object.defineProperty(g, name, {
			value,
			writable: true,
			configurable: true,
			enumerable: false,
		});
	};

	const timers = new Map();
	let nextTimerId = 1;

	const addTimer = (callback, delay, args, repeat) => {
		if (typeof callback !== "function") {
			throw new TypeError("Timer callback must be a function.");
		}
		delay = Math.max(0, Number(delay) || 0);
		const id = nextTimerId++;
		timers.set(id, {
			callback,
			args,
			at: now() + delay,
			interval: repeat ? Math.max(delay, 1) : null,
		});
		return id;
	};
	const clearTimer = (id) => {
		timers.delete(id);
	};

	define(
		"setTimeout",
		(callback, delay, ...args) => addTimer(callback, delay, args, false),
	);
	define(
		"setInterval",
		(callback, delay, ...args) => addTimer(callback, delay, args, true),
	);
	define("clearTimeout", clearTimer);
	define("clearInterval", clearTimer);
	define("queueMicrotask", (callback) => {
		Promise.resolve().then(callback);
	});

	host.tick = () => {
		if (timers.size === 0) return;
		const time = now();
		for (const [id, timer] of Array.from(timers)) {
			if (!timers.has(id) || timer.at > time) continue;
			if (timer.interval === null) timers.delete(id);
			else timer.at = time + timer.interval;
			try {
				timer.callback(...timer.args);
			} catch (error) {
				console.error(error);
			}
		}
	};

	const startTime = now();
	define("performance", {
		now: () => now() - startTime,
		timeOrigin: Date.now() - (now() - startTime),
	});

	class Event {
		constructor(type, init = {}) {
			this.type = String(type);
			this.bubbles = !!init.bubbles;
			this.cancelable = !!init.cancelable;
			this.defaultPrevented = false;
			this.target = null;
			this.currentTarget = null;
			this.timeStamp = now() - startTime;
		}
		preventDefault() {
			if (this.cancelable) this.defaultPrevented = true;
		}
		stopPropagation() {}
		stopImmediatePropagation() {
			this._stopped = true;
		}
	}

	class CustomEvent extends Event {
		constructor(type, init = {}) {
			super(type, init);
			this.detail = init.detail === undefined ? null : init.detail;
		}
	}

	class EventTarget {
		constructor() {
			Object.defineProperty(this, "_listeners", { value: new Map() });
		}
		addEventListener(type, callback, options) {
			if (!callback) return;
			const once = typeof options === "object" && options !== null &&
				!!options.once;
			const list = this._listeners.get(type) || [];
			if (list.some((entry) => entry.callback === callback)) return;
			list.push({ callback, once });
			this._listeners.set(type, list);
		}
		removeEventListener(type, callback) {
			const list = this._listeners.get(type);
			if (!list) return;
			this._listeners.set(
				type,
				list.filter((entry) => entry.callback !== callback),
			);
		}
		dispatchEvent(event) {
			event.target = this;
			event.currentTarget = this;
			for (
				const entry of (this._listeners.get(event.type) || []).slice()
			) {
				if (entry.once) {
					this.removeEventListener(
						event.type,
						entry.callback,
					);
				}
				try {
					if (typeof entry.callback === "function") {
						entry.callback
							.call(
								this,
								event,
							);
					} else if (
						entry.callback &&
						typeof entry.callback.handleEvent === "function"
					) {
						entry.callback.handleEvent(event);
					}
				} catch (error) {
					console.error(error);
				}
				if (event._stopped) break;
			}
			const handler = this["on" + event.type];
			if (typeof handler === "function") handler.call(this, event);
			return !event.defaultPrevented;
		}
	}

	define("Event", Event);
	define("CustomEvent", CustomEvent);
	define("EventTarget", EventTarget);

	const globalTarget = new EventTarget();
	for (
		const method of [
			"addEventListener",
			"removeEventListener",
			"dispatchEvent",
		]
	) {
		define(method, globalTarget[method].bind(globalTarget));
	}
	for (
		const alias of ["window", "self", "global", "frames", "top", "parent"]
	) define(alias, g);

	class AbortSignal extends EventTarget {
		constructor() {
			super();
			this.aborted = false;
			this.reason = undefined;
			this.onabort = null;
		}
		throwIfAborted() {
			if (this.aborted) throw this.reason;
		}
		static abort(reason) {
			const controller = new AbortController();
			controller.abort(reason);
			return controller.signal;
		}
		static timeout(ms) {
			const controller = new AbortController();
			setTimeout(
				() =>
					controller.abort(
						abortError("The operation timed out.", "TimeoutError"),
					),
				ms,
			);
			return controller.signal;
		}
	}

	const abortError = (message, name) => {
		const error = new Error(message || "The operation was aborted.");
		error.name = name || "AbortError";
		return error;
	};

	class AbortController {
		constructor() {
			this.signal = new AbortSignal();
		}
		abort(reason) {
			if (this.signal.aborted) return;
			this.signal.aborted = true;
			this.signal.reason = reason === undefined ? abortError() : reason;
			this.signal.dispatchEvent(new Event("abort"));
		}
	}
	define("AbortSignal", AbortSignal);
	define("AbortController", AbortController);

	const toUint8Array = (value) => {
		if (value instanceof ArrayBuffer) return new Uint8Array(value);
		if (ArrayBuffer.isView(value)) {
			return new Uint8Array(
				value.buffer,
				value.byteOffset,
				value.byteLength,
			);
		}
		throw new TypeError("Expected an ArrayBuffer or a typed array.");
	};

	class TextEncoder {
		get encoding() {
			return "utf-8";
		}
		encode(text = "") {
			return new Uint8Array(host.utf8Encode(String(text)));
		}
		encodeInto(text, destination) {
			const bytes = this.encode(text);
			const written = Math.min(bytes.length, destination.length);
			destination.set(bytes.subarray(0, written));
			return { read: text.length, written };
		}
	}

	class TextDecoder {
		constructor(label = "utf-8", options = {}) {
			const normalized = String(label).trim().toLowerCase();
			if (normalized !== "utf-8" && normalized !== "utf8") {
				throw new RangeError(
					`The encoding '${label}' is not supported.`,
				);
			}
			this.encoding = "utf-8";
			this.fatal = !!options.fatal;
			this.ignoreBOM = !!options.ignoreBOM;
		}
		decode(input) {
			if (input === undefined) return "";
			let bytes = toUint8Array(input);
			if (
				!this.ignoreBOM && bytes.length >= 3 && bytes[0] === 0xef &&
				bytes[1] === 0xbb && bytes[2] === 0xbf
			) {
				bytes = bytes.subarray(3);
			}
			return host.utf8Decode(bytes);
		}
	}
	define("TextEncoder", TextEncoder);
	define("TextDecoder", TextDecoder);

	const B64 =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	define("btoa", (input) => {
		const text = String(input);
		let out = "";
		for (let i = 0; i < text.length; i += 3) {
			const a = text.charCodeAt(i);
			const b = i + 1 < text.length ? text.charCodeAt(i + 1) : NaN;
			const c = i + 2 < text.length ? text.charCodeAt(i + 2) : NaN;
			if (a > 255 || b > 255 || c > 255) {
				const error = new Error(
					"The string to be encoded contains characters outside of the Latin1 range.",
				);
				error.name = "InvalidCharacterError";
				throw error;
			}
			const n = (a << 16) | ((b || 0) << 8) | (c || 0);
			out += B64[(n >> 18) & 63] + B64[(n >> 12) & 63] +
				(Number.isNaN(b) ? "=" : B64[(n >> 6) & 63]) +
				(Number.isNaN(c) ? "=" : B64[n & 63]);
		}
		return out;
	});
	define("atob", (input) => {
		const text = String(input).replace(/[\t\n\f\r ]+/g, "").replace(
			/=+$/,
			"",
		);
		if (text.length % 4 === 1 || /[^A-Za-z0-9+/]/.test(text)) {
			const error = new Error(
				"The string to be decoded is not correctly encoded.",
			);
			error.name = "InvalidCharacterError";
			throw error;
		}
		let out = "";
		let buffer = 0;
		let bits = 0;
		for (const char of text) {
			buffer = (buffer << 6) | B64.indexOf(char);
			bits += 6;
			if (bits >= 8) {
				bits -= 8;
				out += String.fromCharCode((buffer >> bits) & 255);
			}
		}
		return out;
	});

	const encodeForm = (text) =>
		encodeURIComponent(text).replace(/%20/g, "+").replace(
			/[!'()~]/g,
			(c) => "%" + c.charCodeAt(0).toString(16).toUpperCase(),
		);
	const decodeForm = (text) => {
		try {
			return decodeURIComponent(text.replace(/\+/g, " "));
		} catch (e) {
			return text;
		}
	};

	class URLSearchParams {
		constructor(init = "") {
			this._list = [];
			this._url = null;
			if (init instanceof URLSearchParams) {
				this._list = init._list.map((pair) => pair.slice());
			} else if (typeof init === "object" && init !== null) {
				if (typeof init[Symbol.iterator] === "function") {
					for (const pair of init) {
						this._list.push([String(pair[0]), String(pair[1])]);
					}
				} else {
					for (const key of Object.keys(init)) {
						this._list.push([key, String(init[key])]);
					}
				}
			} else {
				this._parse(String(init));
			}
		}
		_parse(text) {
			this._list = [];
			if (text.charAt(0) === "?") text = text.slice(1);
			for (const part of text.split("&")) {
				if (!part) continue;
				const eq = part.indexOf("=");
				this._list.push(
					eq < 0 ? [decodeForm(part), ""] : [
						decodeForm(part.slice(0, eq)),
						decodeForm(part.slice(eq + 1)),
					],
				);
			}
		}
		_update() {
			if (this._url) {
				this._url._search = this._list.length
					? "?" + this.toString()
					: "";
			}
		}
		append(name, value) {
			this._list.push([String(name), String(value)]);
			this._update();
		}
		delete(name) {
			this._list = this._list.filter((pair) => pair[0] !== String(name));
			this._update();
		}
		get(name) {
			const pair = this._list.find((entry) => entry[0] === String(name));
			return pair ? pair[1] : null;
		}
		getAll(name) {
			return this._list.filter((entry) => entry[0] === String(name)).map((
				entry,
			) => entry[1]);
		}
		has(name) {
			return this._list.some((entry) => entry[0] === String(name));
		}
		set(name, value) {
			name = String(name);
			const index = this._list.findIndex((entry) => entry[0] === name);
			if (index < 0) this._list.push([name, String(value)]);
			else {
				this._list[index][1] = String(value);
				this._list = this._list.filter((entry, i) =>
					i <= index || entry[0] !== name
				);
			}
			this._update();
		}
		sort() {
			this._list.sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0));
			this._update();
		}
		forEach(callback, thisArg) {
			for (const [name, value] of this._list) {
				callback.call(thisArg, value, name, this);
			}
		}
		*entries() {
			for (const pair of this._list) yield [pair[0], pair[1]];
		}
		*keys() {
			for (const pair of this._list) yield pair[0];
		}
		*values() {
			for (const pair of this._list) yield pair[1];
		}
		[Symbol.iterator]() {
			return this.entries();
		}
		get size() {
			return this._list.length;
		}
		toString() {
			return this._list.map(([name, value]) =>
				encodeForm(name) + "=" + encodeForm(value)
			).join("&");
		}
	}

	const DEFAULT_PORTS = {
		"http:": "80",
		"https:": "443",
		"ws:": "80",
		"wss:": "443",
		"ftp:": "21",
	};
	const SPECIAL = ["http:", "https:", "ws:", "wss:", "ftp:", "file:"];

	const removeDotSegments = (path) => {
		const out = [];
		const parts = path.split("/");
		for (let i = 0; i < parts.length; i++) {
			const part = parts[i];
			if (part === "..") {
				if (out.length > 1) out.pop();
				if (i === parts.length - 1) out.push("");
			} else if (part === ".") {
				if (i === parts.length - 1) out.push("");
			} else out.push(part);
		}
		return out.join("/");
	};

	const invalidURL = (input) => new TypeError(`Invalid URL: ${input}`);

	class URL {
		constructor(input, base) {
			input = String(input).trim();
			const absolute = /^([a-zA-Z][a-zA-Z0-9+.-]*):(.*)$/s.exec(input);
			let scheme;
			let rest;
			if (absolute) {
				scheme = absolute[1].toLowerCase() + ":";
				rest = absolute[2];
			} else {
				if (base === undefined) throw invalidURL(input);
				const baseUrl = base instanceof URL ? base : new URL(base);
				scheme = baseUrl.protocol;
				if (baseUrl._opaque) throw invalidURL(input);
				if (input.startsWith("//")) rest = input;
				else {
					this._init(
						scheme,
						baseUrl._username,
						baseUrl._password,
						baseUrl._host,
						baseUrl._port,
						null,
						null,
						null,
					);
					let path = baseUrl._pathname;
					let search = baseUrl._search;
					let hash = "";
					let tail = input;
					const hashAt = tail.indexOf("#");
					if (hashAt >= 0) {
						hash = tail.slice(hashAt);
						tail = tail.slice(0, hashAt);
					}
					const queryAt = tail.indexOf("?");
					let newSearch = null;
					if (queryAt >= 0) {
						newSearch = tail.slice(queryAt);
						tail = tail.slice(0, queryAt);
					}
					if (tail === "") {
						if (newSearch !== null) search = newSearch;
					} else {
						search = newSearch === null ? "" : newSearch;
						path = tail.startsWith("/")
							? tail
							: path.slice(0, path.lastIndexOf("/") + 1) + tail;
					}
					this._pathname = removeDotSegments(path || "/");
					this._search = search === "?" ? "" : search;
					this._hash = hash === "#" ? "" : hash;
					this.searchParams = new URLSearchParams(this._search);
					this.searchParams._url = this;
					return;
				}
			}

			let hash = "";
			let search = "";
			const hashAt = rest.indexOf("#");
			if (hashAt >= 0) {
				hash = rest.slice(hashAt);
				rest = rest.slice(0, hashAt);
			}
			const queryAt = rest.indexOf("?");
			if (queryAt >= 0) {
				search = rest.slice(queryAt);
				rest = rest.slice(0, queryAt);
			}

			if (
				rest.startsWith("//") ||
				(SPECIAL.includes(scheme) && scheme !== "file:")
			) {
				rest = rest.replace(/^[\/\\]*/, "");
				let end = rest.search(/[\/\\]/);
				if (end < 0) end = rest.length;
				let authority = rest.slice(0, end);
				let path = rest.slice(end).replace(/\\/g, "/");
				let username = "";
				let password = "";
				const at = authority.lastIndexOf("@");
				if (at >= 0) {
					const userinfo = authority.slice(0, at);
					authority = authority.slice(at + 1);
					const colon = userinfo.indexOf(":");
					username = colon < 0 ? userinfo : userinfo.slice(0, colon);
					password = colon < 0 ? "" : userinfo.slice(colon + 1);
				}
				const portMatch = /^(.*?)(?::(\d*))?$/.exec(authority);
				let host = portMatch[1].toLowerCase();
				let port = portMatch[2] || "";
				if (
					SPECIAL.includes(scheme) && scheme !== "file:" &&
					host === ""
				) throw invalidURL(input);
				if (port === DEFAULT_PORTS[scheme]) port = "";
				this._init(
					scheme,
					username,
					password,
					host,
					port,
					removeDotSegments(
						path || (SPECIAL.includes(scheme) ? "/" : ""),
					),
					search,
					hash,
				);
			} else {
				this._init(scheme, "", "", "", "", rest, search, hash);
				this._opaque = !rest.startsWith("/");
			}
		}

		_init(scheme, username, password, host, port, pathname, search, hash) {
			this._protocol = scheme;
			this._username = username;
			this._password = password;
			this._host = host;
			this._port = port;
			this._opaque = false;
			if (pathname !== null) {
				this._pathname = pathname;
				this._search = search === "?" ? "" : search;
				this._hash = hash === "#" ? "" : hash;
				this.searchParams = new URLSearchParams(this._search);
				this.searchParams._url = this;
			}
		}

		get protocol() {
			return this._protocol;
		}
		set protocol(value) {
			this._protocol = String(value).replace(/:?$/, ":");
		}
		get username() {
			return this._username;
		}
		set username(value) {
			this._username = String(value);
		}
		get password() {
			return this._password;
		}
		set password(value) {
			this._password = String(value);
		}
		get hostname() {
			return this._host;
		}
		set hostname(value) {
			this._host = String(value).toLowerCase();
		}
		get port() {
			return this._port;
		}
		set port(value) {
			value = String(value);
			this._port = value === DEFAULT_PORTS[this._protocol] ? "" : value;
		}
		get host() {
			return this._host + (this._port ? ":" + this._port : "");
		}
		set host(value) {
			const match = /^(.*?)(?::(\d*))?$/.exec(String(value));
			this._host = match[1].toLowerCase();
			this.port = match[2] || "";
		}
		get origin() {
			return SPECIAL.includes(this._protocol) &&
					this._protocol !== "file:"
				? this._protocol + "//" + this.host
				: "null";
		}
		get pathname() {
			return this._pathname;
		}
		set pathname(value) {
			value = String(value);
			this._pathname = value.startsWith("/") ? value : "/" + value;
		}
		get search() {
			return this._search;
		}
		set search(value) {
			value = String(value);
			this._search = value === "" || value === "?"
				? ""
				: value.startsWith("?")
				? value
				: "?" + value;
			this.searchParams._parse(this._search);
		}
		get hash() {
			return this._hash;
		}
		set hash(value) {
			value = String(value);
			this._hash = value === "" || value === "#"
				? ""
				: value.startsWith("#")
				? value
				: "#" + value;
		}
		get href() {
			const credentials = this._username
				? this._username +
					(this._password ? ":" + this._password : "") + "@"
				: "";
			const authority = this._opaque ||
					(this._host === "" && !SPECIAL.includes(this._protocol) &&
						!credentials)
				? ""
				: "//" + credentials + this.host;
			return this._protocol + authority + this._pathname + this._search +
				this._hash;
		}
		set href(value) {
			Object.assign(this, new URL(value));
		}
		toString() {
			return this.href;
		}
		toJSON() {
			return this.href;
		}

		static canParse(input, base) {
			try {
				new URL(input, base);
				return true;
			} catch (e) {
				return false;
			}
		}
		static createObjectURL() {
			throw new TypeError("Blob URLs are not supported.");
		}
		static revokeObjectURL() {}
	}
	define("URL", URL);
	define("URLSearchParams", URLSearchParams);

	const locale =
		() => (typeof host.locale === "function" ? host.locale() : "en");
	define("navigator", {
		userAgent: "Mozilla/5.0 (compatible; ScratchEverywhere)",
		appName: "ScratchEverywhere",
		platform: "ScratchEverywhere",
		onLine: true,
		hardwareConcurrency: 1,
		get language() {
			return locale();
		},
		get languages() {
			return [locale()];
		},
		getGamepads() {
			return [];
		},
	});

	const location = {
		href: "se://project/",
		protocol: "se:",
		host: "project",
		hostname: "project",
		port: "",
		origin: "se://project",
		pathname: "/",
		search: "",
		hash: "",
		assign() {
			throw new Error("Navigation is not supported.");
		},
		replace() {
			throw new Error("Navigation is not supported.");
		},
		reload() {},
		toString() {
			return this.href;
		},
	};
	define("location", location);

	define("alert", (message) => {
		console.warn("alert(): " + message);
	});
	define("confirm", (message) => {
		console.warn(
			"confirm() is not supported and returned false: " + message,
		);
		return false;
	});
	define("prompt", (message) => {
		console.warn("prompt() is not supported and returned null: " + message);
		return null;
	});

	class Storage {
		constructor() {
			Object.defineProperty(this, "_items", { value: new Map() });
		}
		get length() {
			return this._items.size;
		}
		key(index) {
			return Array.from(this._items.keys())[index] ?? null;
		}
		getItem(key) {
			return this._items.has(String(key))
				? this._items.get(String(key))
				: null;
		}
		setItem(key, value) {
			this._items.set(String(key), String(value));
		}
		removeItem(key) {
			this._items.delete(String(key));
		}
		clear() {
			this._items.clear();
		}
	}
	define("Storage", Storage);
	define("localStorage", new Storage());
	define("sessionStorage", new Storage());

	define("crypto", {
		getRandomValues(array) {
			const bytes = new Uint8Array(
				array.buffer,
				array.byteOffset,
				array.byteLength,
			);
			for (let i = 0; i < bytes.length; i++) {
				bytes[i] = Math.floor(Math.random() * 256);
			}
			return array;
		},
		randomUUID() {
			return "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx".replace(
				/[xy]/g,
				(c) => {
					const r = Math.floor(Math.random() * 16);
					return (c === "x" ? r : (r & 3) | 8).toString(16);
				},
			);
		},
	});

	define("structuredClone", (value) => {
		const seen = new Map();
		const clone = (item) => {
			if (typeof item === "function" || typeof item === "symbol") {
				const error = new Error("The object could not be cloned.");
				error.name = "DataCloneError";
				throw error;
			}
			if (item === null || typeof item !== "object") return item;
			if (seen.has(item)) return seen.get(item);
			let out;
			if (item instanceof Date) out = new Date(item.getTime());
			else if (item instanceof RegExp) {
				out = new RegExp(item.source, item.flags);
			} else if (item instanceof ArrayBuffer) out = item.slice(0);
			else if (ArrayBuffer.isView(item)) {
				out = new item.constructor(
					item.buffer.slice(0),
					item.byteOffset,
					item.length === undefined ? undefined : item.length,
				);
			} else if (item instanceof Map) {
				out = new Map();
				seen.set(item, out);
				for (const [k, v] of item) out.set(clone(k), clone(v));
			} else if (item instanceof Set) {
				out = new Set();
				seen.set(item, out);
				for (const v of item) out.add(clone(v));
			} else if (Array.isArray(item)) {
				out = [];
				seen.set(item, out);
				for (let i = 0; i < item.length; i++) out[i] = clone(item[i]);
			} else if (item instanceof Error) {
				out = new Error(item.message);
				out.name = item.name;
			} else {
				out = {};
				seen.set(item, out);
				for (const key of Object.keys(item)) {
					out[key] = clone(item[key]);
				}
			}
			seen.set(item, out);
			return out;
		};
		return clone(value);
	});

	class Headers {
		constructor(init) {
			this._map = new Map();
			if (init instanceof Headers) {
				init.forEach((value, name) => this.append(name, value));
			} else if (Array.isArray(init)) {
				for (const [name, value] of init) this.append(name, value);
			} else if (init && typeof init === "object") {
				for (const name of Object.keys(init)) {
					this.append(name, init[name]);
				}
			}
		}
		append(name, value) {
			name = String(name).toLowerCase();
			value = String(value);
			this._map.set(
				name,
				this._map.has(name)
					? this._map.get(name) + ", " + value
					: value,
			);
		}
		set(name, value) {
			this._map.set(String(name).toLowerCase(), String(value));
		}
		get(name) {
			return this._map.has(String(name).toLowerCase())
				? this._map.get(String(name).toLowerCase())
				: null;
		}
		has(name) {
			return this._map.has(String(name).toLowerCase());
		}
		delete(name) {
			this._map.delete(String(name).toLowerCase());
		}
		forEach(callback, thisArg) {
			for (const [name, value] of this._map) {
				callback.call(thisArg, value, name, this);
			}
		}
		*entries() {
			yield* Array.from(this._map.entries()).sort((
				a,
				b,
			) => (a[0] < b[0] ? -1 : 1));
		}
		*keys() {
			for (const [name] of this.entries()) yield name;
		}
		*values() {
			for (const [, value] of this.entries()) yield value;
		}
		[Symbol.iterator]() {
			return this.entries();
		}
	}

	const bodyToBytes = (body, headers) => {
		if (body === null || body === undefined) return null;
		if (typeof body === "string") {
			if (!headers.has("content-type")) {
				headers.set("content-type", "text/plain;charset=UTF-8");
			}
			return new TextEncoder().encode(body);
		}
		if (body instanceof URLSearchParams) {
			if (!headers.has("content-type")) {
				headers.set(
					"content-type",
					"application/x-www-form-urlencoded;charset=UTF-8",
				);
			}
			return new TextEncoder().encode(body.toString());
		}
		if (body instanceof ArrayBuffer || ArrayBuffer.isView(body)) {
			return new Uint8Array(toUint8Array(body));
		}
		throw new TypeError(
			"Unsupported request/response body type (only strings, URLSearchParams and binary data).",
		);
	};

	const BodyMixin = (Base) =>
		class extends Base {
			async arrayBuffer() {
				if (this.bodyUsed) {
					throw new TypeError(
						"Body has already been consumed.",
					);
				}
				this.bodyUsed = true;
				const bytes = this._bytes || new Uint8Array(0);
				return bytes.buffer.slice(
					bytes.byteOffset,
					bytes.byteOffset + bytes.byteLength,
				);
			}
			async text() {
				return new TextDecoder().decode(await this.arrayBuffer());
			}
			async json() {
				return JSON.parse(await this.text());
			}
			async bytes() {
				return new Uint8Array(await this.arrayBuffer());
			}
			async blob() {
				throw new TypeError("Blob is not supported.");
			}
			async formData() {
				throw new TypeError("FormData is not supported.");
			}
		};

	class Request extends BodyMixin(Object) {
		constructor(input, init = {}) {
			super();
			const source = input instanceof Request ? input : null;
			this.url = source
				? source.url
				: new URL(String(input), location.href).href;
			this.method = String(
				init.method || (source && source.method) || "GET",
			).toUpperCase();
			this.headers = new Headers(
				init.headers || (source && source.headers),
			);
			this.signal = init.signal || (source && source.signal) ||
				new AbortController().signal;
			this.credentials = init.credentials || "same-origin";
			this.mode = init.mode || "cors";
			this.cache = init.cache || "default";
			this.redirect = init.redirect || "follow";
			this.bodyUsed = false;
			const body = init.body !== undefined
				? init.body
				: source
				? source._bytes
				: null;
			if (body && (this.method === "GET" || this.method === "HEAD")) {
				throw new TypeError(
					"Request with GET/HEAD method cannot have body.",
				);
			}
			this._bytes = bodyToBytes(body, this.headers);
		}
		clone() {
			return new Request(this);
		}
	}

	class Response extends BodyMixin(Object) {
		constructor(body = null, init = {}) {
			super();
			this.status = init.status === undefined ? 200 : init.status;
			this.statusText = init.statusText || "";
			this.headers = new Headers(init.headers);
			this.ok = this.status >= 200 && this.status < 300;
			this.url = "";
			this.redirected = false;
			this.type = "default";
			this.bodyUsed = false;
			this._bytes = bodyToBytes(body, this.headers);
		}
		clone() {
			const copy = new Response(
				this._bytes ? new Uint8Array(this._bytes) : null,
				{
					status: this.status,
					statusText: this.statusText,
					headers: this.headers,
				},
			);
			copy.url = this.url;
			return copy;
		}
		static error() {
			const response = new Response(null, { status: 0 });
			response.type = "error";
			return response;
		}
		static json(data, init = {}) {
			const headers = new Headers(init.headers);
			if (!headers.has("content-type")) {
				headers.set("content-type", "application/json");
			}
			return new Response(JSON.stringify(data), { ...init, headers });
		}
	}

	define("Headers", Headers);
	define("Request", Request);
	define("Response", Response);

	const pendingFetches = new Map();
	let nextFetchId = 1;

	const fetchFailure = (message) =>
		new TypeError(
			message ? "Failed to fetch: " + message : "Failed to fetch",
		);

	define("fetch", (input, init) =>
		new Promise((resolve, reject) => {
			let request;
			try {
				request = new Request(input, init);
			} catch (error) {
				reject(error);
				return;
			}
			const signal = request.signal;
			if (signal.aborted) {
				reject(signal.reason);
				return;
			}
			if (!/^https?:/i.test(request.url)) {
				reject(
					fetchFailure(`unsupported URL scheme in '${request.url}'`),
				);
				return;
			}

			const id = nextFetchId++;
			const entry = { resolve, reject, url: request.url };
			pendingFetches.set(id, entry);
			signal.addEventListener("abort", () => {
				if (!pendingFetches.delete(id)) return;
				host.fetchAbort(id);
				reject(signal.reason);
			});
			host.fetchStart(
				id,
				request.method,
				request.url,
				JSON.stringify(Array.from(request.headers)),
				request._bytes || undefined,
			);
		}));

	host.fetchDone = (id, status, url, headersJson, bytes, error) => {
		const entry = pendingFetches.get(id);
		if (!entry) return;
		pendingFetches.delete(id);
		if (error) {
			entry.reject(fetchFailure(error));
			return;
		}
		const headers = JSON.parse(headersJson);
		const response = new Response(new Uint8Array(bytes), {
			status,
			headers,
		});
		response.url = url || entry.url;
		response.redirected = response.url !== entry.url;
		response.type = "basic";
		entry.resolve(response);
	};
})();
