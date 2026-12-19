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

	const frameHooks = [];
	host.tick = (...frameState) => {
		for (const hook of frameHooks) {
			try {
				hook(...frameState);
			} catch (error) {
				console.error(error);
			}
		}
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

	const blobUrls = new Map();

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
		static createObjectURL(object) {
			if (!(object instanceof Blob)) {
				throw new TypeError("URL.createObjectURL() needs a Blob.");
			}
			const url = "blob:" + location.origin + "/" + crypto.randomUUID();
			blobUrls.set(url, object);
			return url;
		}
		static revokeObjectURL(url) {
			blobUrls.delete(String(url));
		}
	}
	host.moduleSource = (url) => {
		url = String(url);
		if (/^blob:/i.test(url)) {
			const blob = blobUrls.get(url);
			return blob ? new TextDecoder().decode(blob._bytes) : undefined;
		}
		const match = /^data:([^,]*),(.*)$/s.exec(url);
		if (!match) return undefined;
		if (/;base64$/i.test(match[1])) {
			return new TextDecoder().decode(
				Uint8Array.from(atob(match[2]), (c) => c.charCodeAt(0)),
			);
		}
		return decodeURIComponent(match[2]);
	};
	define("URL", URL);
	define("URLSearchParams", URLSearchParams);

	const screenSize = () => JSON.parse(host.screen());
	const windowSize = () =>
		typeof host.window === "function"
			? JSON.parse(host.window())
			: screenSize();
	define("devicePixelRatio", 1);
	for (const [name, key] of [["innerWidth", "width"], ["innerHeight", "height"]]) {
		Object.defineProperty(g, name, {
			get: () => windowSize()[key],
			configurable: true,
			enumerable: true,
		});
	}
	define("screen", {
		get width() {
			return screenSize().width;
		},
		get height() {
			return screenSize().height;
		},
		get availWidth() {
			return screenSize().width;
		},
		get availHeight() {
			return screenSize().height;
		},
		colorDepth: 24,
		pixelDepth: 24,
		orientation: { type: "landscape-primary", angle: 0 },
	});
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
			return gamepadSlots.slice();
		},
	});

	const openExternalURL = (url) => {
		if (typeof host.openUrl !== "function") {
			throw new Error("Navigation is not supported.");
		}
		return !!host.openUrl(String(url));
	};
	const location = {
		_href: "se://project/",
		get href() {
			return this._href;
		},
		set href(value) {
			openExternalURL(value);
		},
		protocol: "se:",
		host: "project",
		hostname: "project",
		port: "",
		origin: "se://project",
		pathname: "/",
		search: "",
		hash: "",
		assign(url) {
			openExternalURL(url);
		},
		replace(url) {
			openExternalURL(url);
		},
		reload() {},
		toString() {
			return this.href;
		},
	};
	Object.defineProperty(g, "location", {
		get: () => location,
		set: (value) => openExternalURL(value),
		configurable: true,
		enumerable: false,
	});
	define("open", (url) => {
		if (url === undefined || url === null || url === "") return null;
		openExternalURL(url);
		return null;
	});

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
		if (body instanceof Blob) {
			if (body.type && !headers.has("content-type")) {
				headers.set("content-type", body.type);
			}
			return body._bytes.slice();
		}
		if (body instanceof FormData) {
			const encoded = encodeFormData(body);
			headers.set("content-type", encoded.contentType);
			return encoded.bytes;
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
				return new Blob([await this.arrayBuffer()], {
					type: this.headers.get("content-type") || "",
				});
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
			if (/^(blob|data):/i.test(request.url)) {
				resolveLocalURL(request.url).then(resolve, reject);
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

	let nextFrameId = 1;
	const frameCallbacks = new Map();
	define("requestAnimationFrame", (callback) => {
		const id = nextFrameId++;
		frameCallbacks.set(id, callback);
		return id;
	});
	define("cancelAnimationFrame", (id) => {
		frameCallbacks.delete(id);
	});
	frameHooks.push(() => {
		if (frameCallbacks.size === 0) return;
		const time = g.performance.now();
		const batch = Array.from(frameCallbacks.values());
		frameCallbacks.clear();
		for (const callback of batch) {
			try {
				callback(time);
			} catch (error) {
				console.error(error);
			}
		}
	});

	define("dispatchEvent", (event) => {
		const result = globalTarget.dispatchEvent(event);
		const handler = g["on" + event.type];
		if (typeof handler === "function") handler.call(g, event);
		return result;
	});

	class ProgressEvent extends Event {
		constructor(type, init = {}) {
			super(type, init);
			this.lengthComputable = !!init.lengthComputable;
			this.loaded = init.loaded || 0;
			this.total = init.total || 0;
		}
	}
	define("ProgressEvent", ProgressEvent);

	const partToBytes = (part) => {
		if (part instanceof Blob) return part._bytes;
		if (typeof part === "string") return new TextEncoder().encode(part);
		if (part instanceof ArrayBuffer || ArrayBuffer.isView(part)) {
			return toUint8Array(part);
		}
		return new TextEncoder().encode(String(part));
	};

	class Blob {
		constructor(parts = [], options = {}) {
			const chunks = Array.from(parts, partToBytes);
			const bytes = new Uint8Array(
				chunks.reduce((sum, chunk) => sum + chunk.length, 0),
			);
			let offset = 0;
			for (const chunk of chunks) {
				bytes.set(chunk, offset);
				offset += chunk.length;
			}
			Object.defineProperty(this, "_bytes", { value: bytes });
			this.type = options.type ? String(options.type).toLowerCase() : "";
		}
		get size() {
			return this._bytes.length;
		}
		slice(start = 0, end = this.size, type = "") {
			const clamp = (
				value,
			) => (value < 0
				? Math.max(this.size + value, 0)
				: Math.min(value, this.size));
			const from = clamp(start);
			return new Blob([
				this._bytes.subarray(from, Math.max(clamp(end), from)),
			], { type });
		}
		async text() {
			return new TextDecoder().decode(this._bytes);
		}
		async arrayBuffer() {
			return this._bytes.slice().buffer;
		}
		async bytes() {
			return this._bytes.slice();
		}
		stream() {
			throw new TypeError("Blob.stream() is not supported.");
		}
	}

	class File extends Blob {
		constructor(parts, name, options = {}) {
			super(parts, options);
			this.name = String(name);
			this.lastModified = options.lastModified === undefined
				? Date.now()
				: options.lastModified;
		}
	}
	define("Blob", Blob);
	define("File", File);

	const bytesToBase64 = (bytes) => {
		let binary = "";
		for (let i = 0; i < bytes.length; i += 0x8000) {
			binary += String.fromCharCode.apply(
				null,
				bytes.subarray(i, i + 0x8000),
			);
		}
		return btoa(binary);
	};
	const bytesFromBase64 = (text) => {
		const binary = atob(text);
		const bytes = new Uint8Array(binary.length);
		for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
		return bytes;
	};

	class FileReader extends EventTarget {
		constructor() {
			super();
			this.readyState = 0;
			this.result = null;
			this.error = null;
			this.onloadstart =
				this.onload =
				this.onerror =
				this.onabort =
				this.onloadend =
				this.onprogress =
					null;
			this._token = 0;
		}
		_start(blob, convert) {
			if (!(blob instanceof Blob)) {
				throw new TypeError("Argument is not a Blob.");
			}
			if (this.readyState === 1) {
				const error = new Error("The FileReader is already reading.");
				error.name = "InvalidStateError";
				throw error;
			}
			const token = ++this._token;
			this.readyState = 1;
			this.result = null;
			this.dispatchEvent(
				new ProgressEvent("loadstart", { total: blob.size }),
			);
			setTimeout(() => {
				if (token !== this._token) return;
				try {
					this.result = convert(blob._bytes);
					this.readyState = 2;
					this.dispatchEvent(
						new ProgressEvent("load", {
							lengthComputable: true,
							loaded: blob.size,
							total: blob.size,
						}),
					);
				} catch (error) {
					this.readyState = 2;
					this.error = error;
					this.dispatchEvent(new ProgressEvent("error"));
				}
				this.dispatchEvent(
					new ProgressEvent("loadend", {
						loaded: blob.size,
						total: blob.size,
					}),
				);
			}, 0);
		}
		readAsText(blob) {
			this._start(blob, (bytes) => new TextDecoder().decode(bytes));
		}
		readAsArrayBuffer(blob) {
			this._start(blob, (bytes) => bytes.slice().buffer);
		}
		readAsBinaryString(blob) {
			this._start(
				blob,
				(bytes) =>
					Array.from(bytes, (byte) => String.fromCharCode(byte)).join(
						"",
					),
			);
		}
		readAsDataURL(blob) {
			this._start(
				blob,
				(bytes) =>
					`data:${blob.type || "application/octet-stream"};base64,${
						bytesToBase64(bytes)
					}`,
			);
		}
		abort() {
			if (this.readyState !== 1) return;
			this._token++;
			this.readyState = 2;
			this.result = null;
			this.dispatchEvent(new ProgressEvent("abort"));
			this.dispatchEvent(new ProgressEvent("loadend"));
		}
	}
	FileReader.EMPTY = 0;
	FileReader.LOADING = 1;
	FileReader.DONE = 2;
	define("FileReader", FileReader);

	class FormData {
		constructor() {
			this._entries = [];
		}
		_value(value, filename) {
			if (!(value instanceof Blob)) return String(value);
			if (value instanceof File && filename === undefined) return value;
			return new File(
				[value],
				filename === undefined ? "blob" : String(filename),
				{ type: value.type },
			);
		}
		append(name, value, filename) {
			this._entries.push([String(name), this._value(value, filename)]);
		}
		set(name, value, filename) {
			name = String(name);
			const index = this._entries.findIndex((entry) => entry[0] === name);
			const entry = [name, this._value(value, filename)];
			if (index < 0) this._entries.push(entry);
			else {
				this._entries[index] = entry;
				this._entries = this._entries.filter((e, i) =>
					i <= index || e[0] !== name
				);
			}
		}
		delete(name) {
			this._entries = this._entries.filter((entry) =>
				entry[0] !== String(name)
			);
		}
		get(name) {
			const entry = this._entries.find((e) => e[0] === String(name));
			return entry ? entry[1] : null;
		}
		getAll(name) {
			return this._entries.filter((e) => e[0] === String(name)).map((e) =>
				e[1]
			);
		}
		has(name) {
			return this._entries.some((e) => e[0] === String(name));
		}
		forEach(callback, thisArg) {
			for (const [name, value] of this._entries) {
				callback.call(thisArg, value, name, this);
			}
		}
		*entries() {
			for (const entry of this._entries) yield [entry[0], entry[1]];
		}
		*keys() {
			for (const entry of this._entries) yield entry[0];
		}
		*values() {
			for (const entry of this._entries) yield entry[1];
		}
		[Symbol.iterator]() {
			return this.entries();
		}
	}
	define("FormData", FormData);

	const encodeFormData = (formData) => {
		const boundary = "----SEFormBoundary" +
			Math.random().toString(16).slice(2);
		const encoder = new TextEncoder();
		const escapeName = (text) =>
			text.replace(/"/g, "%22").replace(/\r?\n/g, " ");
		const chunks = [];
		for (const [name, value] of formData._entries) {
			if (typeof value === "string") {
				chunks.push(
					encoder.encode(
						`--${boundary}\r\nContent-Disposition: form-data; name="${
							escapeName(name)
						}"\r\n\r\n${value}\r\n`,
					),
				);
			} else {
				chunks.push(encoder.encode(
					`--${boundary}\r\nContent-Disposition: form-data; name="${
						escapeName(name)
					}"; filename="${escapeName(value.name)}"\r\n` +
						`Content-Type: ${
							value.type || "application/octet-stream"
						}\r\n\r\n`,
				));
				chunks.push(value._bytes);
				chunks.push(encoder.encode("\r\n"));
			}
		}
		chunks.push(encoder.encode(`--${boundary}--\r\n`));
		const bytes = new Uint8Array(
			chunks.reduce((sum, chunk) => sum + chunk.length, 0),
		);
		let offset = 0;
		for (const chunk of chunks) {
			bytes.set(chunk, offset);
			offset += chunk.length;
		}
		return {
			bytes,
			contentType: `multipart/form-data; boundary=${boundary}`,
		};
	};

	const resolveLocalURL = async (url) => {
		if (/^blob:/i.test(url)) {
			const blob = blobUrls.get(url);
			if (!blob) throw fetchFailure("blob URL not found");
			const response = new Response(blob._bytes.slice(), {
				status: 200,
				headers: blob.type ? { "content-type": blob.type } : {},
			});
			response.url = url;
			return response;
		}
		const match = /^data:([^,]*),(.*)$/s.exec(url);
		if (!match) throw fetchFailure("invalid data URL");
		const base64 = /;base64$/i.test(match[1]);
		const type = match[1].replace(/;base64$/i, "") ||
			"text/plain;charset=US-ASCII";
		const payload = decodeURIComponent(match[2]);
		const response = new Response(
			base64
				? bytesFromBase64(payload)
				: new TextEncoder().encode(payload),
			{
				status: 200,
				headers: { "content-type": type },
			},
		);
		response.url = url;
		return response;
	};

	class MessageEvent extends Event {
		constructor(type, init = {}) {
			super(type, init);
			this.data = init.data === undefined ? null : init.data;
			this.origin = init.origin || "";
			this.lastEventId = init.lastEventId || "";
			this.source = null;
			this.ports = [];
		}
	}
	class CloseEvent extends Event {
		constructor(type, init = {}) {
			super(type, init);
			this.code = init.code || 0;
			this.reason = init.reason || "";
			this.wasClean = !!init.wasClean;
		}
	}
	define("MessageEvent", MessageEvent);
	define("CloseEvent", CloseEvent);

	const webSockets = new Map();
	let nextSocketId = 1;

	const domError = (name, message) => {
		const error = new Error(message);
		error.name = name;
		return error;
	};

	class WebSocket extends EventTarget {
		constructor(url, protocols) {
			super();
			let parsed;
			try {
				parsed = new URL(String(url));
			} catch (e) {
				throw domError(
					"SyntaxError",
					`Failed to construct 'WebSocket': The URL '${url}' is invalid.`,
				);
			}
			if (parsed.protocol === "http:") parsed.protocol = "ws:";
			else if (parsed.protocol === "https:") parsed.protocol = "wss:";
			if (parsed.protocol !== "ws:" && parsed.protocol !== "wss:") {
				throw domError(
					"SyntaxError",
					`Failed to construct 'WebSocket': The URL's scheme must be either 'ws' or 'wss'.`,
				);
			}
			parsed.hash = "";
			const list = protocols === undefined
				? []
				: typeof protocols === "string"
				? [protocols]
				: Array.from(protocols);

			this.url = parsed.href;
			this.readyState = 0;
			this.bufferedAmount = 0;
			this.extensions = "";
			this.protocol = list[0] || "";
			this.binaryType = "blob";
			this.onopen =
				this.onmessage =
				this.onerror =
				this.onclose =
					null;
			this._id = nextSocketId++;
			webSockets.set(this._id, this);

			if (!host.hasWebSocket()) {
				setTimeout(
					() =>
						host.wsEvent(
							this._id,
							"error",
							"WebSocket is not available in this build.",
							0,
						),
					0,
				);
				setTimeout(
					() => host.wsEvent(this._id, "close", undefined, 1006),
					0,
				);
				return;
			}
			host.wsOpen(this._id, this.url, JSON.stringify(list));
		}
		send(data) {
			if (this.readyState === 0) {
				throw domError(
					"InvalidStateError",
					"WebSocket is still in CONNECTING state.",
				);
			}
			if (this.readyState !== 1) return;
			let payload;
			if (typeof data === "string") payload = data;
			else if (data instanceof Blob) payload = data._bytes;
			else if (data instanceof ArrayBuffer || ArrayBuffer.isView(data)) {
				payload = toUint8Array(data);
			} else payload = String(data);
			host.wsSend(this._id, payload);
		}
		close(code = 1000) {
			if (this.readyState >= 2) return;
			if (code !== 1000 && !(code >= 3000 && code <= 4999)) {
				throw domError(
					"InvalidAccessError",
					"The close code must be either 1000, or between 3000 and 4999.",
				);
			}
			this.readyState = 2;
			host.wsClose(this._id, code);
		}
	}
	WebSocket.CONNECTING = 0;
	WebSocket.OPEN = 1;
	WebSocket.CLOSING = 2;
	WebSocket.CLOSED = 3;
	for (
		const [name, value] of [
			["CONNECTING", 0],
			["OPEN", 1],
			["CLOSING", 2],
			["CLOSED", 3],
		]
	) {
		Object.defineProperty(WebSocket.prototype, name, {
			value,
			enumerable: true,
		});
	}
	define("WebSocket", WebSocket);

	host.wsEvent = (id, kind, data, code) => {
		const socket = webSockets.get(id);
		if (!socket) return;
		if (kind === "open") {
			socket.readyState = 1;
			socket.dispatchEvent(new Event("open"));
		} else if (kind === "message") {
			const payload =
				typeof data === "string" || socket.binaryType === "arraybuffer"
					? data
					: new Blob([data]);
			socket.dispatchEvent(
				new MessageEvent("message", {
					data: payload,
					origin: socket.url,
				}),
			);
		} else if (kind === "error") {
			console.warn("WebSocket error: " + data);
			socket.dispatchEvent(new Event("error"));
		} else if (kind === "close") {
			socket.readyState = 3;
			webSockets.delete(id);
			socket.dispatchEvent(
				new CloseEvent("close", {
					code,
					reason: typeof data === "string" ? data : "",
					wasClean: code !== 1006,
				}),
			);
		}
	};

	class GamepadButton {
		constructor() {
			this.pressed = false;
			this.touched = false;
			this.value = 0;
		}
	}
	class Gamepad {
		constructor() {
			this.id = "ScratchEverywhere Controller (STANDARD GAMEPAD)";
			this.index = 0;
			this.connected = true;
			this.mapping = "standard";
			this.timestamp = 0;
			this.axes = [0, 0, 0, 0];
			this.buttons = Array.from(
				{ length: 17 },
				() => new GamepadButton(),
			);
			this.vibrationActuator = null;
			this.hapticActuators = [];
		}
	}
	class GamepadEvent extends Event {
		constructor(type, init = {}) {
			super(type, init);
			this.gamepad = init.gamepad;
		}
	}
	define("Gamepad", Gamepad);
	define("GamepadButton", GamepadButton);
	define("GamepadEvent", GamepadEvent);

	const gamepadSlots = [null, null, null, null];

	frameHooks.push((connected, buttons, ...axes) => {
		if (connected === undefined) return;
		if (connected) {
			let pad = gamepadSlots[0];
			const isNew = !pad;
			if (isNew) {
				pad = new Gamepad();
				gamepadSlots[0] = pad;
			}
			pad.timestamp = g.performance.now();
			pad.axes = axes.slice(0, 4);
			for (let i = 0; i < 16; i++) {
				const pressed = ((buttons >>> i) & 1) === 1;
				const button = pad.buttons[i];
				button.pressed = button.touched = pressed;
				button.value = pressed ? 1 : 0;
			}
			if (isNew) {
				g.dispatchEvent(
					new GamepadEvent("gamepadconnected", { gamepad: pad }),
				);
			}
		} else if (gamepadSlots[0]) {
			const pad = gamepadSlots[0];
			pad.connected = false;
			gamepadSlots[0] = null;
			g.dispatchEvent(
				new GamepadEvent("gamepaddisconnected", { gamepad: pad }),
			);
		}
	});

	class PersistentStorage extends Storage {
		constructor(initial) {
			super();
			for (const key of Object.keys(initial)) {
				this._items.set(key, String(initial[key]));
			}
			this._dirty = false;
		}
		setItem(key, value) {
			super.setItem(key, value);
			this._dirty = true;
		}
		removeItem(key) {
			super.removeItem(key);
			this._dirty = true;
		}
		clear() {
			super.clear();
			this._dirty = true;
		}
		flush() {
			if (!this._dirty) return;
			this._dirty = false;
			host.storageSave(JSON.stringify(Object.fromEntries(this._items)));
		}
	}
	let storedItems = {};
	try {
		const text = host.storageLoad();
		if (text) storedItems = JSON.parse(text);
	} catch (e) {
		console.warn("Could not read the saved localStorage: " + e);
	}
	const persistentStorage = new PersistentStorage(storedItems);
	define("localStorage", persistentStorage);
	let lastStorageFlush = now();
	frameHooks.push(() => {
		if (persistentStorage._dirty && now() - lastStorageFlush > 1000) {
			lastStorageFlush = now();
			persistentStorage.flush();
		}
	});
	host.flush = () => persistentStorage.flush();

	if (typeof g.Intl === "undefined") {
		const CURRENCIES = {
			USD: "$",
			EUR: "\u20ac",
			GBP: "\u00a3",
			JPY: "\u00a5",
			CNY: "\u00a5",
			KRW: "\u20a9",
			INR: "\u20b9",
		};

		class NumberFormat {
			constructor(locales, options = {}) {
				this.format = this.format.bind(this);
				this._style = options.style || "decimal";
				this._currency = options.currency;
				const defaultMin = this._style === "currency" ? 2 : 0;
				this._min = options.minimumFractionDigits === undefined
					? Math.min(
						defaultMin,
						options.maximumFractionDigits ?? defaultMin,
					)
					: options.minimumFractionDigits;
				this._max = options.maximumFractionDigits === undefined
					? Math.max(
						this._min,
						this._style === "currency"
							? 2
							: this._style === "percent"
							? 0
							: 3,
					)
					: options.maximumFractionDigits;
				this._grouping = options.useGrouping !== false;
			}
			format(value) {
				let number = Number(value);
				if (Number.isNaN(number)) return "NaN";
				if (!Number.isFinite(number)) {
					return (number < 0 ? "-" : "") + "\u221e";
				}
				if (this._style === "percent") number *= 100;
				const negative = number < 0 || Object.is(number, -0);
				let text = Math.abs(number).toFixed(this._max);
				if (text.indexOf(".") >= 0) {
					let [whole, fraction] = text.split(".");
					while (
						fraction.length > this._min && fraction.endsWith("0")
					) fraction = fraction.slice(0, -1);
					text = fraction ? whole + "." + fraction : whole;
				}
				let [whole, fraction] = text.split(".");
				if (this._grouping) {
					whole = whole.replace(/\B(?=(\d{3})+(?!\d))/g, ",");
				}
				text = fraction ? whole + "." + fraction : whole;
				if (this._style === "percent") text += "%";
				else if (this._style === "currency") {
					text = (CURRENCIES[this._currency] ||
						this._currency + "\u00a0") + text;
				}
				return negative && Number(text.replace(/[^0-9.]/g, "")) !== 0
					? "-" + text
					: text;
			}
			resolvedOptions() {
				return {
					locale: locale(),
					numberingSystem: "latn",
					style: this._style,
					minimumFractionDigits: this._min,
					maximumFractionDigits: this._max,
					useGrouping: this._grouping,
				};
			}
			static supportedLocalesOf(locales) {
				return [].concat(locales || []);
			}
		}

		class DateTimeFormat {
			constructor(locales, options = {}) {
				this.format = this.format.bind(this);
				this._options = options;
			}
			format(date = new Date()) {
				const d = new Date(date);
				const pad = (n) => String(n).padStart(2, "0");
				const day = `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${
					pad(d.getDate())
				}`;
				const time = `${pad(d.getHours())}:${pad(d.getMinutes())}:${
					pad(d.getSeconds())
				}`;
				const o = this._options;
				if (o.dateStyle || o.year || o.month || o.day) return day;
				if (o.timeStyle || o.hour || o.minute) return time;
				return day + ", " + time;
			}
			resolvedOptions() {
				return {
					locale: locale(),
					calendar: "gregory",
					numberingSystem: "latn",
					timeZone: "UTC",
				};
			}
			static supportedLocalesOf(locales) {
				return [].concat(locales || []);
			}
		}

		class Collator {
			constructor(locales, options = {}) {
				this.compare = this.compare.bind(this);
				this._numeric = !!options.numeric;
				this._base = options.sensitivity === "base" ||
					options.sensitivity === "accent";
			}
			compare(a, b) {
				a = String(a);
				b = String(b);
				if (this._base) {
					a = a.toLowerCase();
					b = b.toLowerCase();
				}
				if (this._numeric) {
					const left = a.split(/(\d+)/);
					const right = b.split(/(\d+)/);
					for (
						let i = 0;
						i < Math.min(left.length, right.length);
						i++
					) {
						if (left[i] === right[i]) continue;
						if (i % 2 === 1) {
							return Number(left[i]) - Number(right[i]) ||
								(left[i] < right[i] ? -1 : 1);
						}
						return left[i] < right[i] ? -1 : 1;
					}
					return left.length - right.length;
				}
				return a < b ? -1 : a > b ? 1 : 0;
			}
			resolvedOptions() {
				return {
					locale: locale(),
					usage: "sort",
					sensitivity: this._base ? "base" : "variant",
					numeric: this._numeric,
				};
			}
		}

		class PluralRules {
			constructor(locales, options = {}) {
				this._ordinal = options.type === "ordinal";
			}
			select(n) {
				n = Number(n);
				if (!this._ordinal) return n === 1 ? "one" : "other";
				const ten = n % 10;
				const hundred = n % 100;
				if (ten === 1 && hundred !== 11) return "one";
				if (ten === 2 && hundred !== 12) return "two";
				if (ten === 3 && hundred !== 13) return "few";
				return "other";
			}
		}

		define("Intl", {
			NumberFormat,
			DateTimeFormat,
			Collator,
			PluralRules,
			getCanonicalLocales: (locales) => [].concat(locales || []),
		});
	}
})();
