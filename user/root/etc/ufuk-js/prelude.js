// Ufuk page environment: the DOM, events, timers, fetch, storage and the rest of what pages expect,
// written on top of a few native primitives ($). Loaded once per page by the engine, before any page script.
(function ($) {
"use strict";
const G = globalThis;
const def = (o, k, v) => Object.defineProperty(o, k, { value: v, writable: true, configurable: true, enumerable: false });
const getter = (o, k, get, set) => Object.defineProperty(o, k, { get, set, configurable: true, enumerable: true });
const LS = Symbol("listeners");
const CACHE = Symbol("cache");
const kebab = (s) => s.replace(/[A-Z]/g, (m) => "-" + m.toLowerCase());
const camel = (s) => s.replace(/-([a-z])/g, (m, c) => c.toUpperCase());

// ---------------------------------------------------------------- errors and console
class DOMException extends Error {
  constructor(message = "", name = "Error") { super(message); def(this, "name", name); }
}
function describeError(e) {
  if (e && typeof e === "object" && e.stack) return (e.name ? e.name + ": " : "") + (e.message || "") + "\n    " + String(e.stack).split("\n").slice(0, 3).join("\n    ");
  return String(e);
}
function reportError(e) {
  $.log(3, "Hata: " + describeError(e));
  try { if (typeof G.onerror === "function") G.onerror(String(e && e.message || e), "", 0, 0, e); } catch (x) { /* a failing error handler must not loop */ }
}

function describeNode(n) {
  if (n.nodeType === 1) {
    let s = "<" + n.localName;
    if (n.id) s += " id=\"" + n.id + "\"";
    if (n.className) s += " class=\"" + n.className + "\"";
    return s + ">";
  }
  return n.nodeType === 3 ? "#text \"" + n.data.slice(0, 30) + "\"" : n.nodeType === 9 ? "#document" : "#" + n.nodeName;
}
function fmt(v, depth = 0, seen = new Set()) {
  switch (typeof v) {
    case "string": return depth ? JSON.stringify(v) : v;
    case "undefined": return "undefined";
    case "symbol": return v.toString();
    case "function": return "ƒ " + (v.name || "") + "()";
    case "bigint": return v + "n";
    case "object": break;
    default: return String(v);
  }
  if (v === null) return "null";
  if (v instanceof Error) return describeError(v);
  if (v instanceof Node) return describeNode(v);
  if (seen.has(v)) return "[Circular]";
  if (depth > 3) return Array.isArray(v) ? "[...]" : "{...}";
  seen.add(v);
  let out;
  if (Array.isArray(v)) {
    const items = v.slice(0, 20).map((x) => fmt(x, depth + 1, seen));
    if (v.length > 20) items.push("... " + (v.length - 20) + " öğe daha");
    out = "[" + items.join(", ") + "]";
  } else if (v instanceof Date) out = v.toISOString();
  else if (v instanceof Map) out = "Map(" + v.size + ") {" + [...v].slice(0, 10).map(([k, x]) => fmt(k, depth + 1, seen) + " => " + fmt(x, depth + 1, seen)).join(", ") + "}";
  else if (v instanceof Set) out = "Set(" + v.size + ") {" + [...v].slice(0, 10).map((x) => fmt(x, depth + 1, seen)).join(", ") + "}";
  else {
    const keys = Object.keys(v);
    const parts = keys.slice(0, 12).map((k) => k + ": " + fmt(v[k], depth + 1, seen));
    if (keys.length > 12) parts.push("...");
    const name = v.constructor && v.constructor.name && v.constructor.name !== "Object" ? v.constructor.name + " " : "";
    out = name + "{" + parts.join(", ") + "}";
  }
  seen.delete(v);
  return out;
}
$.proto("#format", (v) => fmt(v, 1));
function format(args) {
  let first = args[0], rest = args.slice(1), text;
  if (typeof first === "string" && first.includes("%")) {
    text = first.replace(/%([sdifoOjc%])/g, (m, c) => {
      if (c === "%") return "%";
      if (!rest.length) return m;
      const x = rest.shift();
      if (c === "c") return "";
      if (c === "s") return typeof x === "string" ? x : fmt(x, 1);
      if (c === "d" || c === "i") return String(c === "i" ? parseInt(x) : Number(x));
      if (c === "f") return String(parseFloat(x));
      return fmt(x, 1);
    });
    if (rest.length) text += " " + rest.map((x) => fmt(x)).join(" ");
  } else text = args.map((x) => fmt(x)).join(" ");
  return text;
}
const counters = {}, timers = {};
let groupIndent = "";
const log = (level) => (...args) => $.log(level, groupIndent + format(args));
G.console = {
  log: log(0), debug: log(0), info: log(1), warn: log(2), error: log(3), trace: log(0),
  dir: (v) => $.log(0, groupIndent + fmt(v, 1)),
  table: (v) => $.log(0, groupIndent + fmt(v, 1)),
  assert: (c, ...a) => { if (!c) $.log(3, "Doğrulama başarısız: " + format(a)); },
  clear: () => {},
  group: (...a) => { if (a.length) $.log(0, groupIndent + format(a)); groupIndent += "  "; },
  groupEnd: () => { groupIndent = groupIndent.slice(2); },
  count: (l = "default") => { counters[l] = (counters[l] || 0) + 1; $.log(0, groupIndent + l + ": " + counters[l]); },
  time: (l = "default") => { timers[l] = $.now(); },
  timeEnd: (l = "default") => { if (l in timers) { $.log(0, groupIndent + l + ": " + ($.now() - timers[l]) + " ms"); delete timers[l]; } },
};

// ---------------------------------------------------------------- events
class Event {
  constructor(type, init = {}) {
    this.type = String(type);
    this.bubbles = !!init.bubbles; this.cancelable = !!init.cancelable; this.composed = !!init.composed;
    this.defaultPrevented = false; this.target = null; this.currentTarget = null; this.srcElement = null;
    this.eventPhase = 0; this.timeStamp = $.now(); this.isTrusted = false;
    def(this, "_stop", false); def(this, "_stopImm", false); def(this, "_path", []);
  }
  preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = true; this._stopImm = true; }
  composedPath() { return this._path.slice(); }
  get returnValue() { return !this.defaultPrevented; }
  set returnValue(v) { if (!v) this.preventDefault(); }
  get cancelBubble() { return this._stop; }
  set cancelBubble(v) { if (v) this._stop = true; }
}
Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;
class UIEvent extends Event { constructor(t, i = {}) { super(t, i); this.detail = i.detail || 0; this.view = G; } }
class MouseEvent extends UIEvent {
  constructor(t, i = {}) {
    super(t, i);
    this.clientX = i.clientX || 0; this.clientY = i.clientY || 0; this.screenX = this.pageX = this.clientX; this.screenY = this.pageY = this.clientY;
    this.offsetX = this.clientX; this.offsetY = this.clientY; this.x = this.clientX; this.y = this.clientY;
    this.button = i.button || 0; this.buttons = i.buttons || 0;
    this.ctrlKey = !!i.ctrlKey; this.shiftKey = !!i.shiftKey; this.altKey = !!i.altKey; this.metaKey = !!i.metaKey;
    this.relatedTarget = i.relatedTarget || null;
  }
}
class KeyboardEvent extends UIEvent {
  constructor(t, i = {}) {
    super(t, i);
    this.key = i.key || ""; this.code = i.code || ""; this.repeat = !!i.repeat; this.location = 0;
    this.ctrlKey = !!i.ctrlKey; this.shiftKey = !!i.shiftKey; this.altKey = !!i.altKey; this.metaKey = !!i.metaKey;
    this.keyCode = i.keyCode || (this.key.length === 1 ? this.key.toUpperCase().charCodeAt(0) : 0); this.which = this.keyCode;
  }
  getModifierState(k) { return !!this[k.toLowerCase() + "Key"]; }
}
class InputEvent extends UIEvent { constructor(t, i = {}) { super(t, i); this.data = i.data == null ? null : i.data; this.inputType = i.inputType || "insertText"; } }
class FocusEvent extends UIEvent { constructor(t, i = {}) { super(t, i); this.relatedTarget = i.relatedTarget || null; } }
class CustomEvent extends Event { constructor(t, i = {}) { super(t, i); this.detail = i.detail === undefined ? null : i.detail; } }
class SubmitEvent extends Event { constructor(t, i = {}) { super(t, i); this.submitter = i.submitter || null; } }
class HashChangeEvent extends Event { constructor(t, i = {}) { super(t, i); this.oldURL = i.oldURL || ""; this.newURL = i.newURL || ""; } }
class PopStateEvent extends Event { constructor(t, i = {}) { super(t, i); this.state = i.state === undefined ? null : i.state; } }
class ErrorEvent extends Event { constructor(t, i = {}) { super(t, i); this.message = i.message || ""; this.error = i.error || null; } }
const NO_BUBBLE = new Set(["focus", "blur", "load", "unload", "mouseenter", "mouseleave", "DOMContentLoaded_"]);
const CANCELABLE = new Set(["click", "dblclick", "mousedown", "mouseup", "keydown", "keypress", "keyup", "submit", "contextmenu", "wheel", "touchstart"]);

function makeEvent(type, init) {
  const i = Object.assign({ bubbles: !NO_BUBBLE.has(type), cancelable: CANCELABLE.has(type) }, init);
  let ev;
  if (/^(click|dblclick|mouse|contextmenu)/.test(type)) ev = new MouseEvent(type, i);
  else if (/^key/.test(type)) ev = new KeyboardEvent(type, i);
  else if (type === "input") ev = new InputEvent(type, i);
  else if (type === "focus" || type === "blur") ev = new FocusEvent(type, i);
  else if (type === "submit") ev = new SubmitEvent(type, i);
  else ev = new Event(type, i);
  ev.isTrusted = true;
  return ev;
}

function callListener(l, node, ev) {
  try {
    if (typeof l.fn === "function") l.fn.call(node, ev);
    else if (l.fn && typeof l.fn.handleEvent === "function") l.fn.handleEvent(ev);
  } catch (e) { reportError(e); }
}
// on* properties and HTML attributes (onclick="...") run as ordinary listeners of the bubble phase.
function inlineHandler(node, type) {
  let h = node["on" + type];
  if (typeof h === "function") return h;
  if (node.getAttribute) {
    const code = node.getAttribute("on" + type);
    if (code) {
      const c = node[CACHE] || (node[CACHE] = {});
      const key = "on" + type;
      if (!c[key] || c[key].code !== code) {
        try { c[key] = { code, fn: new Function("event", code) }; } catch (e) { reportError(e); c[key] = { code, fn: null }; }
      }
      return c[key].fn;
    }
  }
  return null;
}
function invoke(node, ev, phase) {
  ev.currentTarget = node; ev.eventPhase = phase;
  const table = node[LS], list = table && table[ev.type];
  if (list) {
    for (const l of list.slice()) {
      if (phase === 1 && !l.capture) continue;
      if (phase === 3 && l.capture) continue;
      if (l.removed) continue;
      if (l.once) removeListener(node, ev.type, l.fn, l.capture);
      callListener(l, node, ev);
      if (ev._stopImm) return;
    }
  }
  if (phase !== 1) {
    const h = inlineHandler(node, ev.type);
    if (h) {
      try { const r = h.call(node, ev); if (r === false) ev.preventDefault(); } catch (e) { reportError(e); }
    }
  }
}
function dispatch(target, ev) {
  const path = [];
  for (let n = target; n; n = n.parentNode) path.push(n);
  if (target !== G && path[path.length - 1] === document && ev.type !== "load") path.push(G);
  ev.target = target; ev.srcElement = target; def(ev, "_path", path);
  for (let i = path.length - 1; i > 0 && !ev._stop; i--) invoke(path[i], ev, 1);
  if (!ev._stop) invoke(target, ev, 2);
  if (ev.bubbles) for (let i = 1; i < path.length && !ev._stop; i++) invoke(path[i], ev, 3);
  ev.eventPhase = 0; ev.currentTarget = null;
  return !ev.defaultPrevented;
}
function removeListener(node, type, fn, capture) {
  const list = node[LS] && node[LS][type];
  if (!list) return;
  const at = list.findIndex((l) => l.fn === fn && l.capture === capture);
  if (at >= 0) { list[at].removed = true; list.splice(at, 1); }
}
class EventTarget {
  addEventListener(type, fn, opts) {
    if (!fn) return;
    const capture = typeof opts === "boolean" ? opts : !!(opts && opts.capture);
    const once = !!(opts && typeof opts === "object" && opts.once);
    const t = this[LS] || def(this, LS, Object.create(null)) && this[LS];
    const list = t[type] || (t[type] = []);
    if (list.some((l) => l.fn === fn && l.capture === capture)) return;
    list.push({ fn, capture, once, removed: false });
    $.listen(String(type));
  }
  removeEventListener(type, fn, opts) {
    removeListener(this, type, fn, typeof opts === "boolean" ? opts : !!(opts && opts.capture));
  }
  dispatchEvent(ev) {
    if (!(ev instanceof Event)) throw new TypeError("Event bekleniyor");
    return dispatch(this, ev);
  }
}
$.proto("#dispatch", (target, type, init) => {
  if (type === "pz:ready") { ready(); return true; }
  const ev = makeEvent(type, init || {});
  dispatch(target || G, ev);
  return !ev.defaultPrevented;
});

// ---------------------------------------------------------------- nodes
const wrapList = (arr) => NodeList.from(arr);
class NodeList extends Array { item(i) { return this[i] || null; } }
class HTMLCollection extends NodeList { namedItem(n) { return this.find((e) => e.id === n || e.getAttribute("name") === n) || null; } }
const elementsOnly = (arr) => HTMLCollection.from(arr);
function nodesFrom(items) {
  return items.map((x) => (x instanceof Node ? x : document.createTextNode(String(x))));
}

class Node extends EventTarget {
  constructor() { throw new TypeError("Illegal constructor"); }
  get nodeType() { return $.type(this); }
  get nodeName() {
    const t = $.type(this);
    return t === 1 ? $.name(this).toUpperCase() : t === 3 ? "#text" : t === 8 ? "#comment" : t === 11 ? "#document-fragment" : "#document";
  }
  get parentNode() { return $.parent(this); }
  get parentElement() { const p = $.parent(this); return p && p.nodeType === 1 ? p : null; }
  get firstChild() { return $.first(this); }
  get lastChild() { return $.last(this); }
  get nextSibling() { return $.next(this); }
  get previousSibling() { return $.prev(this); }
  get childNodes() { const a = []; for (let c = $.first(this); c; c = $.next(c)) a.push(c); return wrapList(a); }
  hasChildNodes() { return !!$.first(this); }
  get isConnected() { return $.connected(this); }
  get ownerDocument() { return this.nodeType === 9 ? null : document; }
  get textContent() { const t = $.type(this); return t === 3 || t === 8 ? $.data(this) : t === 9 ? null : $.text(this); }
  set textContent(v) { const t = $.type(this); if (t === 3 || t === 8) $.setData(this, String(v)); else if (t !== 9) $.setText(this, v == null ? "" : String(v)); }
  get nodeValue() { const t = $.type(this); return t === 3 || t === 8 ? $.data(this) : null; }
  set nodeValue(v) { const t = $.type(this); if (t === 3 || t === 8) $.setData(this, String(v)); }
  appendChild(c) {
    if (!(c instanceof Node)) throw new TypeError("appendChild: düğüm bekleniyor");
    $.insert(this, c, null); return c;
  }
  insertBefore(c, ref) {
    if (!(c instanceof Node)) throw new TypeError("insertBefore: düğüm bekleniyor");
    if (ref && ref.parentNode !== this) throw new DOMException("Referans düğüm bu düğümün çocuğu değil", "NotFoundError");
    $.insert(this, c, ref || null); return c;
  }
  removeChild(c) {
    if (!c || c.parentNode !== this) throw new DOMException("Düğüm bu düğümün çocuğu değil", "NotFoundError");
    $.remove(this, c); return c;
  }
  replaceChild(n, old) { this.insertBefore(n, old); this.removeChild(old); return old; }
  cloneNode(deep) { return $.clone(this, !!deep); }
  contains(o) { return !!o && $.contains(this, o); }
  getRootNode() { let n = this; while (n.parentNode) n = n.parentNode; return n; }
  normalize() {}
  isEqualNode(o) { return !!o && this.nodeType === o.nodeType && (this.nodeType === 1 ? this.outerHTML === o.outerHTML : this.textContent === o.textContent); }
  isSameNode(o) { return this === o; }
}
for (const [k, v] of Object.entries({ ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_FRAGMENT_NODE: 11 })) { Node[k] = v; Node.prototype[k] = v; }

class CharacterData extends Node {
  get data() { return $.data(this); }
  set data(v) { $.setData(this, String(v)); }
  get length() { return $.data(this).length; }
  get wholeText() { return $.data(this); }
  substringData(o, n) { return $.data(this).substr(o, n); }
  appendData(s) { $.setData(this, $.data(this) + s); }
  remove() { const p = this.parentNode; if (p) p.removeChild(this); }
}
class Text extends CharacterData {}
class Comment extends CharacterData {}

// helpers shared by Element, Document and DocumentFragment
const ParentNodeMixin = {
  get children() { const a = []; for (let c = $.first(this); c; c = $.next(c)) if ($.type(c) === 1) a.push(c); return elementsOnly(a); },
  get childElementCount() { return this.children.length; },
  get firstElementChild() { return this.children[0] || null; },
  get lastElementChild() { const c = this.children; return c[c.length - 1] || null; },
  querySelector(s) { return $.query(this, String(s), true); },
  querySelectorAll(s) { return wrapList($.query(this, String(s), false)); },
  append(...items) { for (const n of nodesFrom(items)) this.appendChild(n); },
  prepend(...items) { const first = this.firstChild; for (const n of nodesFrom(items)) this.insertBefore(n, first); },
  replaceChildren(...items) { while (this.firstChild) this.removeChild(this.firstChild); this.append(...items); },
  getElementById(id) { return this.querySelector("[id=\"" + String(id).replace(/"/g, "\\\"") + "\"]"); },
};
function mix(cls, mixin) { for (const k of Object.getOwnPropertyNames(mixin)) Object.defineProperty(cls.prototype, k, Object.getOwnPropertyDescriptor(mixin, k)); }

class DOMTokenList {
  constructor(el, attr = "class") { def(this, "_el", el); def(this, "_attr", attr); }
  _list() { return (this._el.getAttribute(this._attr) || "").split(/\s+/).filter(Boolean); }
  _write(l) { this._el.setAttribute(this._attr, l.join(" ")); }
  get length() { return this._list().length; }
  get value() { return this._el.getAttribute(this._attr) || ""; }
  set value(v) { this._el.setAttribute(this._attr, v); }
  item(i) { return this._list()[i] || null; }
  contains(t) { return this._list().includes(String(t)); }
  add(...ts) { const l = this._list(); for (const t of ts) if (!l.includes(String(t))) l.push(String(t)); this._write(l); }
  remove(...ts) { this._write(this._list().filter((x) => !ts.map(String).includes(x))); }
  toggle(t, force) {
    t = String(t);
    const has = this.contains(t), want = force === undefined ? !has : !!force;
    if (want && !has) this.add(t); else if (!want && has) this.remove(t);
    return want;
  }
  replace(a, b) { const l = this._list(), i = l.indexOf(String(a)); if (i < 0) return false; l[i] = String(b); this._write(l); return true; }
  forEach(f, t) { this._list().forEach(f, t); }
  toString() { return this.value; }
  [Symbol.iterator]() { return this._list()[Symbol.iterator](); }
}

function parseDecls(text) {
  const out = [];
  let depth = 0, quote = "", cur = "";
  for (const ch of String(text)) {
    if (quote) { cur += ch; if (ch === quote) quote = ""; continue; }
    if (ch === "\"" || ch === "'") { quote = ch; cur += ch; continue; }
    if (ch === "(") depth++;
    if (ch === ")") depth--;
    if (ch === ";" && !depth) { out.push(cur); cur = ""; } else cur += ch;
  }
  out.push(cur);
  return out.map((d) => { const i = d.indexOf(":"); return i < 0 ? null : [d.slice(0, i).trim().toLowerCase(), d.slice(i + 1).trim()]; }).filter((d) => d && d[0]);
}
const styleMethods = {
  getPropertyValue(el, k) { const d = parseDecls(el.getAttribute("style") || "").filter((x) => x[0] === k.toLowerCase()); return d.length ? d[d.length - 1][1] : ""; },
  setProperty(el, k, v) {
    k = k.toLowerCase();
    const d = parseDecls(el.getAttribute("style") || "").filter((x) => x[0] !== k);
    if (v !== null && v !== undefined && String(v) !== "") d.push([k, String(v)]);
    el.setAttribute("style", d.map((x) => x[0] + ": " + x[1]).join("; "));
  },
  removeProperty(el, k) { const old = styleMethods.getPropertyValue(el, k); styleMethods.setProperty(el, k, null); return old; },
};
function makeStyle(el) {
  const methods = {
    getPropertyValue: (k) => styleMethods.getPropertyValue(el, k),
    setProperty: (k, v) => styleMethods.setProperty(el, k, v),
    removeProperty: (k) => styleMethods.removeProperty(el, k),
    item: (i) => (parseDecls(el.getAttribute("style") || "")[i] || [""])[0],
  };
  return new Proxy(methods, {
    get(t, k) {
      if (typeof k !== "string") return undefined;
      if (k in t) return t[k];
      if (k === "cssText") return el.getAttribute("style") || "";
      if (k === "length") return parseDecls(el.getAttribute("style") || "").length;
      if (k === "cssFloat") k = "float";
      return styleMethods.getPropertyValue(el, kebab(k));
    },
    set(t, k, v) {
      if (typeof k !== "string") return true;
      if (k === "cssText") el.setAttribute("style", String(v));
      else styleMethods.setProperty(el, kebab(k === "cssFloat" ? "float" : k), v);
      return true;
    },
  });
}
function makeDataset(el) {
  const names = () => el.getAttributeNames().filter((n) => n.startsWith("data-")).map((n) => camel(n.slice(5)));
  return new Proxy({}, {
    get(t, k) { if (typeof k !== "string") return undefined; const v = el.getAttribute("data-" + kebab(k)); return v === null ? undefined : v; },
    set(t, k, v) { el.setAttribute("data-" + kebab(String(k)), String(v)); return true; },
    deleteProperty(t, k) { el.removeAttribute("data-" + kebab(String(k))); return true; },
    has(t, k) { return typeof k === "string" && el.hasAttribute("data-" + kebab(k)); },
    ownKeys() { return names(); },
    getOwnPropertyDescriptor(t, k) { const v = el.getAttribute("data-" + kebab(String(k))); return v === null ? undefined : { value: v, enumerable: true, configurable: true, writable: true }; },
  });
}
const cached = (o, k, make) => (o[CACHE] || (o[CACHE] = {}))[k] || (o[CACHE][k] = make());

function rectOf(el) {
  const r = $.rect(el), v = $.viewport();
  if (!r) return { x: 0, y: 0, width: 0, height: 0, top: 0, left: 0, right: 0, bottom: 0 };
  const x = r[0] - v[2], y = r[1] - v[3];
  return { x, y, width: r[2], height: r[3], top: y, left: x, right: x + r[2], bottom: y + r[3], toJSON() { return this; } };
}

function insertAdjacent(el, where, nodes) {
  const p = el.parentNode;
  switch (where.toLowerCase()) {
    case "beforebegin": if (p) for (const n of nodes) p.insertBefore(n, el); break;
    case "afterbegin": { const f = el.firstChild; for (const n of nodes) el.insertBefore(n, f); break; }
    case "beforeend": for (const n of nodes) el.appendChild(n); break;
    case "afterend": if (p) { const nx = el.nextSibling; for (const n of nodes) p.insertBefore(n, nx); } break;
    default: throw new DOMException("Geçersiz konum: " + where, "SyntaxError");
  }
}
function parseHTML(html) {
  const f = document.createDocumentFragment(), holder = document.createElement("div");
  holder.innerHTML = html;
  while (holder.firstChild) f.appendChild(holder.firstChild);
  return f;
}

class Element extends Node {
  get tagName() { return $.name(this).toUpperCase(); }
  get localName() { return $.name(this); }
  get namespaceURI() { return "http://www.w3.org/1999/xhtml"; }
  get attributes() { return this.getAttributeNames().map((n) => ({ name: n, value: this.getAttribute(n), nodeName: n, nodeValue: this.getAttribute(n) })); }
  getAttribute(n) { return $.getAttr(this, String(n)); }
  setAttribute(n, v) { $.setAttr(this, String(n), String(v)); }
  removeAttribute(n) { $.rmAttr(this, String(n)); }
  hasAttribute(n) { return $.getAttr(this, String(n)) !== null; }
  toggleAttribute(n, force) { const has = this.hasAttribute(n), want = force === undefined ? !has : !!force; if (want && !has) this.setAttribute(n, ""); else if (!want && has) this.removeAttribute(n); return want; }
  getAttributeNames() { return $.attrs(this); }
  get classList() { return cached(this, "classList", () => new DOMTokenList(this)); }
  get style() { return cached(this, "style", () => makeStyle(this)); }
  set style(v) { this.setAttribute("style", String(v)); }
  get dataset() { return cached(this, "dataset", () => makeDataset(this)); }
  get innerHTML() { return $.inner(this); }
  set innerHTML(v) { $.setInner(this, v == null ? "" : String(v)); }
  get outerHTML() { return $.outer(this); }
  set outerHTML(v) { const p = this.parentNode; if (!p) return; const f = parseHTML(String(v)); p.insertBefore(f, this); p.removeChild(this); }
  get innerText() { return $.text(this); }
  set innerText(v) { $.setText(this, String(v)); }
  get previousElementSibling() { let n = $.prev(this); while (n && n.nodeType !== 1) n = $.prev(n); return n; }
  get nextElementSibling() { let n = $.next(this); while (n && n.nodeType !== 1) n = $.next(n); return n; }
  getElementsByTagName(t) { return elementsOnly($.query(this, String(t) === "*" ? "*" : String(t).toLowerCase(), false)); }
  getElementsByClassName(c) { return elementsOnly($.query(this, String(c).trim().split(/\s+/).map((x) => "." + x).join(""), false)); }
  matches(s) { return $.matches(this, String(s)); }
  webkitMatchesSelector(s) { return $.matches(this, String(s)); }
  closest(s) { return $.closest(this, String(s)); }
  before(...items) { const p = this.parentNode; if (p) for (const n of nodesFrom(items)) p.insertBefore(n, this); }
  after(...items) { const p = this.parentNode; if (p) { const nx = this.nextSibling; for (const n of nodesFrom(items)) p.insertBefore(n, nx); } }
  replaceWith(...items) { const p = this.parentNode; if (p) { const nx = this.nextSibling; p.removeChild(this); for (const n of nodesFrom(items)) p.insertBefore(n, nx); } }
  remove() { const p = this.parentNode; if (p) p.removeChild(this); }
  insertAdjacentHTML(w, h) { insertAdjacent(this, w, [...parseHTML(String(h)).childNodes]); }
  insertAdjacentElement(w, e) { insertAdjacent(this, w, [e]); return e; }
  insertAdjacentText(w, t) { insertAdjacent(this, w, [document.createTextNode(String(t))]); }
  getBoundingClientRect() { return rectOf(this); }
  getClientRects() { return [rectOf(this)]; }
  get offsetWidth() { const r = $.rect(this); return r ? r[2] : 0; }
  get offsetHeight() { const r = $.rect(this); return r ? r[3] : 0; }
  get offsetLeft() { const r = $.rect(this); return r ? r[0] : 0; }
  get offsetTop() { const r = $.rect(this); return r ? r[1] : 0; }
  get offsetParent() { return this.parentElement; }
  get clientWidth() { return this.offsetWidth; }
  get clientHeight() { return this.offsetHeight; }
  get clientLeft() { return 0; }
  get clientTop() { return 0; }
  get scrollWidth() { return this.offsetWidth; }
  get scrollHeight() { return this === document.documentElement || this === document.body ? pageHeight() : this.offsetHeight; }
  get scrollTop() { return this === document.documentElement || this === document.body ? $.viewport()[3] : 0; }
  set scrollTop(v) { if (this === document.documentElement || this === document.body) $.scroll(Math.max(0, v | 0)); }
  get scrollLeft() { return 0; }
  set scrollLeft(v) {}
  scrollIntoView() { $.scrollInto(this); }
  scrollTo() {}
  focus() {
    const prev = document.activeElement;
    if (prev === this) return;
    $.focus(this, true);
    if (prev && prev !== document.body) dispatch(prev, makeEvent("blur", {}));
    dispatch(this, makeEvent("focus", {}));
  }
  blur() { if (document.activeElement === this) { $.focus(this, false); dispatch(this, makeEvent("blur", {})); } }
  click() {
    if (this.hasAttribute("disabled")) return;
    const ev = new MouseEvent("click", { bubbles: true, cancelable: true });
    if (dispatch(this, ev)) $.activate(this);
  }
  animate() { return { finished: Promise.resolve(), cancel() {}, play() {}, pause() {} }; }
  attachShadow() { throw new DOMException("Gölge DOM desteklenmiyor", "NotSupportedError"); }
  get shadowRoot() { return null; }
  get isContentEditable() { return false; }
}
mix(Element, ParentNodeMixin);
function pageHeight() { const r = $.rect(document.documentElement); return r ? r[3] : 0; }

function reflect(proto, name, attr, kind) {
  Object.defineProperty(proto, name, {
    configurable: true, enumerable: true,
    get() {
      const v = this.getAttribute(attr);
      if (kind === "bool") return v !== null;
      if (kind === "int") return v === null ? 0 : parseInt(v) || 0;
      return v === null ? "" : v;
    },
    set(x) {
      if (kind === "bool") { if (x) this.setAttribute(attr, ""); else this.removeAttribute(attr); }
      else this.setAttribute(attr, String(x));
    },
  });
}
const resolveUrl = (u) => $.resolve($.location(), u);
function reflectUrl(proto, name, attr) {
  Object.defineProperty(proto, name, { configurable: true, enumerable: true, get() { const v = this.getAttribute(attr); return v === null ? "" : resolveUrl(v); }, set(x) { this.setAttribute(attr, String(x)); } });
}

class HTMLElement extends Element {}
reflect(Element.prototype, "id", "id"); reflect(Element.prototype, "className", "class");
reflect(Element.prototype, "slot", "slot");
for (const [n, a, k] of [["title", "title"], ["lang", "lang"], ["dir", "dir"], ["hidden", "hidden", "bool"], ["tabIndex", "tabindex", "int"], ["accessKey", "accesskey"]]) reflect(HTMLElement.prototype, n, a, k);

class HTMLInputElement extends HTMLElement {
  get value() { return $.value(this); }
  set value(v) { $.setValue(this, v == null ? "" : String(v)); }
  get defaultValue() { return this.getAttribute("value") || ""; }
  get checked() { return $.checked(this); }
  set checked(v) { if (v) this.setAttribute("checked", ""); else this.removeAttribute("checked"); }
  get defaultChecked() { return this.hasAttribute("checked"); }
  get type() { return (this.getAttribute("type") || "text").toLowerCase(); }
  set type(v) { this.setAttribute("type", v); }
  get form() { return this.closest("form"); }
  get files() { return []; }
  get valueAsNumber() { return parseFloat(this.value); }
  select() {}
  setSelectionRange() {}
  setCustomValidity() {}
  checkValidity() { return true; }
  reportValidity() { return true; }
  get validity() { return { valid: true }; }
  get selectionStart() { return this.value.length; }
  get selectionEnd() { return this.value.length; }
}
for (const [n, a, k] of [["name", "name"], ["placeholder", "placeholder"], ["disabled", "disabled", "bool"], ["readOnly", "readonly", "bool"], ["required", "required", "bool"],
  ["min", "min"], ["max", "max"], ["step", "step"], ["pattern", "pattern"], ["autocomplete", "autocomplete"], ["multiple", "multiple", "bool"], ["size", "size", "int"], ["maxLength", "maxlength", "int"], ["accept", "accept"]]) reflect(HTMLInputElement.prototype, n, a, k);
class HTMLTextAreaElement extends HTMLElement {
  get value() { return $.value(this); }
  set value(v) { $.setValue(this, v == null ? "" : String(v)); }
  get defaultValue() { return $.text(this); }
  get type() { return "textarea"; }
  get form() { return this.closest("form"); }
  select() {}
  setSelectionRange() {}
  checkValidity() { return true; }
}
for (const [n, a, k] of [["name", "name"], ["placeholder", "placeholder"], ["disabled", "disabled", "bool"], ["readOnly", "readonly", "bool"], ["required", "required", "bool"], ["rows", "rows", "int"], ["cols", "cols", "int"]]) reflect(HTMLTextAreaElement.prototype, n, a, k);
class HTMLOptionElement extends HTMLElement {
  get value() { const v = this.getAttribute("value"); return v === null ? $.text(this) : v; }
  set value(v) { this.setAttribute("value", v); }
  get text() { return $.text(this); }
  set text(v) { $.setText(this, String(v)); }
  get label() { return this.getAttribute("label") || $.text(this); }
  get selected() { return this.hasAttribute("selected"); }
  set selected(v) { if (v) this.setAttribute("selected", ""); else this.removeAttribute("selected"); }
  get index() { const s = this.closest("select"); return s ? s.options.indexOf(this) : 0; }
}
reflect(HTMLOptionElement.prototype, "disabled", "disabled", "bool");
class HTMLSelectElement extends HTMLElement {
  get options() { return HTMLCollection.from($.query(this, "option", false)); }
  get value() { return $.value(this); }
  set value(v) { $.setValue(this, String(v)); }
  get selectedIndex() { const o = this.options; const i = o.findIndex((x) => x.hasAttribute("selected")); return o.length ? Math.max(i, 0) : -1; }
  set selectedIndex(i) { this.options.forEach((o, k) => { if (k === i) o.setAttribute("selected", ""); else o.removeAttribute("selected"); }); }
  get selectedOptions() { return HTMLCollection.from(this.options.filter((o, k) => k === this.selectedIndex)); }
  get length() { return this.options.length; }
  get type() { return "select-one"; }
  get form() { return this.closest("form"); }
  add(o) { this.appendChild(o); }
  checkValidity() { return true; }
}
for (const [n, a, k] of [["name", "name"], ["disabled", "disabled", "bool"], ["required", "required", "bool"], ["multiple", "multiple", "bool"]]) reflect(HTMLSelectElement.prototype, n, a, k);
class HTMLButtonElement extends HTMLElement {
  get type() { return (this.getAttribute("type") || "submit").toLowerCase(); }
  set type(v) { this.setAttribute("type", v); }
  get value() { return this.getAttribute("value") || ""; }
  set value(v) { this.setAttribute("value", v); }
  get form() { return this.closest("form"); }
}
for (const [n, a, k] of [["name", "name"], ["disabled", "disabled", "bool"]]) reflect(HTMLButtonElement.prototype, n, a, k);
class HTMLFormElement extends HTMLElement {
  get elements() { return HTMLCollection.from($.query(this, "input,select,textarea,button", false)); }
  get length() { return this.elements.length; }
  submit() { $.submit(this); }
  requestSubmit(submitter) {
    const ev = new SubmitEvent("submit", { bubbles: true, cancelable: true, submitter: submitter || null });
    if (dispatch(this, ev)) $.submit(this);
  }
  reset() { $.reset(this); }
  checkValidity() { return true; }
  reportValidity() { return true; }
}
// form.fieldName finds the control with that name or id, like in browsers.
Object.setPrototypeOf(HTMLFormElement.prototype, new Proxy(HTMLElement.prototype, {
  get(t, k, receiver) {
    if (k in t || typeof k !== "string") return Reflect.get(t, k, receiver);
    return $.query(receiver, "[name=\"" + k.replace(/"/g, "") + "\"],[id=\"" + k.replace(/"/g, "") + "\"]", true) || undefined;
  },
}));
reflect(HTMLFormElement.prototype, "method", "method"); reflect(HTMLFormElement.prototype, "name", "name"); reflect(HTMLFormElement.prototype, "target", "target");
reflectUrl(HTMLFormElement.prototype, "action", "action");
class HTMLAnchorElement extends HTMLElement {
  get hostname() { return new URL(this.href).hostname; }
  get pathname() { return new URL(this.href).pathname; }
  get search() { return new URL(this.href).search; }
  get hash() { return new URL(this.href).hash; }
  get origin() { return new URL(this.href).origin; }
  get protocol() { return new URL(this.href).protocol; }
  get text() { return $.text(this); }
  set text(v) { $.setText(this, String(v)); }
  toString() { return this.href; }
}
reflectUrl(HTMLAnchorElement.prototype, "href", "href"); reflect(HTMLAnchorElement.prototype, "target", "target"); reflect(HTMLAnchorElement.prototype, "rel", "rel");
reflect(HTMLAnchorElement.prototype, "download", "download");
class HTMLImageElement extends HTMLElement {
  get naturalWidth() { return this.width; }
  get naturalHeight() { return this.height; }
  get complete() { return true; }
  get currentSrc() { return this.src; }
  decode() { return Promise.resolve(); }
}
reflectUrl(HTMLImageElement.prototype, "src", "src"); reflect(HTMLImageElement.prototype, "alt", "alt");
reflect(HTMLImageElement.prototype, "width", "width", "int"); reflect(HTMLImageElement.prototype, "height", "height", "int");
class HTMLScriptElement extends HTMLElement { get text() { return $.text(this); } set text(v) { $.setText(this, String(v)); } }
reflectUrl(HTMLScriptElement.prototype, "src", "src"); reflect(HTMLScriptElement.prototype, "type", "type");
reflect(HTMLScriptElement.prototype, "async", "async", "bool"); reflect(HTMLScriptElement.prototype, "defer", "defer", "bool");
class HTMLLinkElement extends HTMLElement {}
reflectUrl(HTMLLinkElement.prototype, "href", "href"); reflect(HTMLLinkElement.prototype, "rel", "rel");
class HTMLStyleElement extends HTMLElement {}
class HTMLCanvasElement extends HTMLElement { getContext() { return null; } get width() { return 300; } get height() { return 150; } }
class HTMLTemplateElement extends HTMLElement { get content() { return parseHTML($.inner(this)); } }
class HTMLTitleElement extends HTMLElement {}

class DocumentFragment extends Node { }
mix(DocumentFragment, ParentNodeMixin);
class Document extends Node {
  get documentElement() { return $.docPart(0); }
  get head() { return $.docPart(1); }
  get body() { return $.docPart(2); }
  set body(b) { const old = $.docPart(2); if (old && old !== b) old.parentNode.replaceChild(b, old); }
  get title() { return $.docPart(3) || ""; }
  set title(v) { $.setTitle(String(v)); }
  get URL() { return $.location(); }
  get documentURI() { return $.location(); }
  get baseURI() { return $.location(); }
  get location() { return location; }
  get domain() { return location.hostname; }
  get referrer() { return ""; }
  get characterSet() { return "UTF-8"; }
  get contentType() { return "text/html"; }
  get compatMode() { return "CSS1Compat"; }
  get defaultView() { return G; }
  get readyState() { return readyState; }
  get cookie() { return $.cookieGet(); }
  set cookie(v) { $.cookieSet(String(v)); }
  get activeElement() { return $.active() || this.body; }
  get currentScript() { return $.currentScript(); }
  get visibilityState() { return "visible"; }
  get hidden() { return false; }
  get scrollingElement() { return this.documentElement; }
  get forms() { return HTMLCollection.from($.query(this, "form", false)); }
  get images() { return HTMLCollection.from($.query(this, "img", false)); }
  get links() { return HTMLCollection.from($.query(this, "a[href],area[href]", false)); }
  get scripts() { return HTMLCollection.from($.query(this, "script", false)); }
  get all() { return HTMLCollection.from($.query(this, "*", false)); }
  get styleSheets() { return []; }
  get fonts() { return { ready: Promise.resolve(), load: () => Promise.resolve([]), check: () => true }; }
  createElement(t) { return $.create(0, String(t)); }
  createElementNS(ns, t) { return $.create(0, String(t)); }
  createTextNode(s) { return $.create(1, String(s)); }
  createComment(s) { return $.create(2, String(s)); }
  createDocumentFragment() { return $.create(3, ""); }
  createEvent() { return new Event(""); }
  createRange() { return { setStart() {}, setEnd() {}, selectNodeContents() {}, collapse() {}, getBoundingClientRect: () => rectOf(document.body), createContextualFragment: (h) => parseHTML(h), commonAncestorContainer: document.body }; }
  getSelection() { return { toString: () => "", rangeCount: 0, removeAllRanges() {}, addRange() {}, anchorNode: null }; }
  getElementsByTagName(t) { return elementsOnly($.query(this, String(t) === "*" ? "*" : String(t).toLowerCase(), false)); }
  getElementsByClassName(c) { return elementsOnly($.query(this, String(c).trim().split(/\s+/).map((x) => "." + x).join(""), false)); }
  getElementsByName(n) { return wrapList($.query(this, "[name=\"" + n + "\"]", false)); }
  elementFromPoint() { return null; }
  elementsFromPoint() { return []; }
  hasFocus() { return true; }
  importNode(n, deep) { return n.cloneNode(deep); }
  adoptNode(n) { return n; }
  write() { if (!warnedWrite) { warnedWrite = true; $.log(2, "document.write desteklenmiyor"); } }
  writeln() { this.write(); }
  open() { return this; }
  close() {}
  execCommand() { return false; }
  queryCommandSupported() { return false; }
}
let warnedWrite = false;
mix(Document, ParentNodeMixin);
def(Document.prototype, "getElementById", function (id) { return $.byId(String(id)); });

// ---------------------------------------------------------------- prototypes known to the engine
const protos = { "*": HTMLElement, input: HTMLInputElement, textarea: HTMLTextAreaElement, select: HTMLSelectElement, option: HTMLOptionElement,
  button: HTMLButtonElement, form: HTMLFormElement, a: HTMLAnchorElement, img: HTMLImageElement, script: HTMLScriptElement, link: HTMLLinkElement,
  style: HTMLStyleElement, canvas: HTMLCanvasElement, template: HTMLTemplateElement, title: HTMLTitleElement,
  "#text": Text, "#comment": Comment, "#fragment": DocumentFragment, "#document": Document };
for (const k of Object.keys(protos)) $.proto(k, protos[k].prototype);
const document = $.docPart(4);

// ---------------------------------------------------------------- window
function exposeAll(map) { for (const [k, v] of Object.entries(map)) def(G, k, v); }
exposeAll({ Node, Element, HTMLElement, HTMLInputElement, HTMLTextAreaElement, HTMLSelectElement, HTMLOptionElement, HTMLButtonElement, HTMLFormElement,
  HTMLAnchorElement, HTMLImageElement, HTMLScriptElement, HTMLLinkElement, HTMLStyleElement, HTMLCanvasElement, HTMLTemplateElement, HTMLCollection, NodeList,
  Text, Comment, CharacterData, DocumentFragment, Document, EventTarget, Event, UIEvent, MouseEvent, KeyboardEvent, InputEvent, FocusEvent, CustomEvent,
  SubmitEvent, HashChangeEvent, PopStateEvent, ErrorEvent, DOMException, DOMTokenList });
let readyState = "loading";
def(G, "window", G); def(G, "self", G); def(G, "top", G); def(G, "parent", G); def(G, "frames", G); def(G, "globalThis", G);
def(G, "document", document);
for (const m of ["addEventListener", "removeEventListener", "dispatchEvent"]) def(G, m, (...a) => EventTarget.prototype[m].apply(G, a));

function ready() {
  readyState = "interactive";
  dispatch(document, makeEvent("readystatechange", { bubbles: false }));
  dispatch(document, makeEvent("DOMContentLoaded", { bubbles: true }));
  readyState = "complete";
  dispatch(document, makeEvent("readystatechange", { bubbles: false }));
  dispatch(G, makeEvent("load", { bubbles: false }));
}

// timers
const toFn = (f) => (typeof f === "function" ? f : () => (0, eval)(String(f)));
def(G, "setTimeout", (f, d, ...a) => $.timer(toFn(f), +d || 0, false, a));
def(G, "setInterval", (f, d, ...a) => $.timer(toFn(f), +d || 0, true, a));
def(G, "clearTimeout", (id) => $.clearTimer(id | 0));
def(G, "clearInterval", (id) => $.clearTimer(id | 0));
def(G, "requestAnimationFrame", (f) => $.raf(f));
def(G, "cancelAnimationFrame", (id) => $.clearTimer(id | 0));
def(G, "requestIdleCallback", (f) => $.timer(() => f({ didTimeout: false, timeRemaining: () => 10 }), 1, false, []));
def(G, "cancelIdleCallback", (id) => $.clearTimer(id | 0));
def(G, "queueMicrotask", (f) => { Promise.resolve().then(f).catch(reportError); });
def(G, "reportError", reportError);

// location, history, navigator, screen
function parseUrl(u) {
  const m = /^([A-Za-z][A-Za-z0-9+.\-]*:)(?:\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/.exec(u) || [];
  let host = m[2] || "", port = "", hostname = host;
  const at = host.lastIndexOf("@");
  if (at >= 0) hostname = host = host.slice(at + 1);
  const c = hostname.lastIndexOf(":");
  if (c >= 0 && /^\d*$/.test(hostname.slice(c + 1))) { port = hostname.slice(c + 1); hostname = hostname.slice(0, c); }
  return { protocol: (m[1] || "").toLowerCase(), host, hostname, port, pathname: m[3] || (m[2] !== undefined ? "/" : ""), search: m[4] && m[4] !== "?" ? m[4] : "", hash: m[5] && m[5] !== "#" ? m[5] : "" };
}
class Location {
  get href() { return $.location(); }
  set href(v) { $.navigate(String(v), 1); }
  get protocol() { return parseUrl(this.href).protocol; }
  get host() { return parseUrl(this.href).host; }
  get hostname() { return parseUrl(this.href).hostname; }
  get port() { return parseUrl(this.href).port; }
  get pathname() { return parseUrl(this.href).pathname; }
  set pathname(v) { const p = parseUrl(this.href); $.navigate(p.protocol + "//" + p.host + v + p.search + p.hash, 1); }
  get search() { return parseUrl(this.href).search; }
  set search(v) { const p = parseUrl(this.href); $.navigate(p.protocol + "//" + p.host + p.pathname + (v && v[0] !== "?" ? "?" : "") + v + p.hash, 1); }
  get hash() { return parseUrl(this.href).hash; }
  set hash(v) {
    const base = this.href.split("#")[0], old = this.href;
    const nu = base + (v && v[0] !== "#" ? "#" : "") + v;
    if (nu === old) return;
    $.navigate(nu, 1);
    setTimeout(() => dispatch(G, new HashChangeEvent("hashchange", { oldURL: old, newURL: nu })), 0);
  }
  get origin() { return $.origin() === "yerel" ? "null" : $.origin(); }
  assign(u) { $.navigate(String(u), 1); }
  replace(u) { $.navigate(String(u), 2); }
  reload() { $.navigate("", 3); }
  toString() { return this.href; }
}
const location = new Location();
def(G, "location", location);
def(document, "location", location);
let histState = null;
def(G, "history", {
  get length() { return 1; }, get state() { return histState; }, scrollRestoration: "auto",
  back() { $.history(-1); }, forward() { $.history(1); }, go(n) { $.history(n | 0); },
  pushState(s, t, u) { histState = s; if (u != null) $.pushState(String(u), 0); },
  replaceState(s, t, u) { histState = s; if (u != null) $.pushState(String(u), 1); },
});
def(G, "navigator", { userAgent: "Mozilla/5.0 (Prizma; x86_64) Ufuk/0.5", webdriver: false, product: "Gecko", productSub: "20100101", plugins: [], mimeTypes: [], language: "tr-TR", languages: ["tr-TR", "tr", "en"], platform: "Prizma",
  onLine: true, cookieEnabled: true, vendor: "Ufuk", appName: "Netscape", appVersion: "5.0", hardwareConcurrency: 1, maxTouchPoints: 0, doNotTrack: null,
  sendBeacon: () => true, clipboard: { writeText: () => Promise.resolve(), readText: () => Promise.resolve("") }, serviceWorker: undefined });
{
  class MessagePort {
    constructor() { this.onmessage = null; this._other = null; this._ls = []; }
    postMessage(data) {
      const o = this._other;
      if (!o) return;
      setTimeout(() => { const ev = { data, target: o, currentTarget: o, type: "message" }; if (typeof o.onmessage === "function") o.onmessage(ev); for (const f of o._ls.slice()) f(ev); }, 0);
    }
    addEventListener(t, f) { if (t === "message") this._ls.push(f); }
    removeEventListener(t, f) { this._ls = this._ls.filter((x) => x !== f); }
    start() {}
    close() {}
  }
  def(G, "MessagePort", MessagePort);
  def(G, "MessageChannel", class MessageChannel { constructor() { this.port1 = new MessagePort(); this.port2 = new MessagePort(); this.port1._other = this.port2; this.port2._other = this.port1; } });
}
def(G, "screen", { get width() { return $.viewport()[0]; }, get height() { return $.viewport()[1]; }, get availWidth() { return $.viewport()[0]; }, get availHeight() { return $.viewport()[1]; }, colorDepth: 24, pixelDepth: 24 });
for (const [k, g] of [["innerWidth", () => $.viewport()[0]], ["innerHeight", () => $.viewport()[1]], ["outerWidth", () => $.viewport()[0]], ["outerHeight", () => $.viewport()[1]],
  ["scrollX", () => 0], ["pageXOffset", () => 0], ["scrollY", () => $.viewport()[3]], ["pageYOffset", () => $.viewport()[3]]])
  Object.defineProperty(G, k, { get: g, configurable: true, enumerable: true });
def(G, "devicePixelRatio", 1);
def(G, "scrollTo", (x, y) => { if (typeof x === "object" && x) y = x.top; $.scroll(Math.max(0, +y || 0)); });
def(G, "scroll", G.scrollTo);
def(G, "scrollBy", (x, y) => { if (typeof x === "object" && x) y = x.top; $.scroll(Math.max(0, $.viewport()[3] + (+y || 0))); });
def(G, "alert", (m) => { $.dialog(0, String(m === undefined ? "" : m)); });
def(G, "confirm", (m) => $.dialog(1, String(m === undefined ? "" : m)));
def(G, "prompt", (m, d) => $.dialog(2, String(m === undefined ? "" : m), d === undefined ? "" : String(d)));
def(G, "open", (u) => { if (u) $.open(String(u)); return null; });
def(G, "close", () => {}); def(G, "focus", () => {}); def(G, "blur", () => {}); def(G, "print", () => {}); def(G, "stop", () => {});
def(G, "getSelection", () => document.getSelection());
def(G, "performance", { now: () => $.now(), timeOrigin: 0, mark() {}, measure() {}, getEntriesByType: () => [], getEntriesByName: () => [], timing: {}, navigation: {} });
def(G, "crypto", { getRandomValues(a) { for (let i = 0; i < a.length; i++) a[i] = Math.floor(Math.random() * 4294967296); return a; },
  randomUUID() { return "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx".replace(/[xy]/g, (c) => { const r = Math.random() * 16 | 0; return (c === "x" ? r : (r & 3 | 8)).toString(16); }); } });
def(G, "structuredClone", (v) => JSON.parse(JSON.stringify(v)));

def(G, "getComputedStyle", (el) => {
  const o = $.computed(el);
  return new Proxy(o, { get(t, k) {
    if (k === "getPropertyValue") return (n) => t[camel(String(n))] || "";
    if (typeof k !== "string") return undefined;
    return k in t ? t[k] : "";
  } });
});
def(G, "matchMedia", (q) => {
  const test = (one) => one.split(/\s+and\s+/).every((p) => {
    p = p.trim().replace(/^\(|\)$/g, "");
    let m;
    if ((m = /^(min|max)-width\s*:\s*([\d.]+)(px|em|rem)?/.exec(p))) { const w = +m[2] * (m[3] && m[3] !== "px" ? 16 : 1), vw = $.viewport()[0]; return m[1] === "min" ? vw >= w : vw <= w; }
    if ((m = /^(min|max)-height\s*:\s*([\d.]+)/.exec(p))) { const h = +m[2], vh = $.viewport()[1]; return m[1] === "min" ? vh >= h : vh <= h; }
    if (/prefers-color-scheme\s*:\s*dark/.test(p) || /prefers-reduced-motion\s*:\s*reduce/.test(p) || p === "print" || /hover\s*:\s*none/.test(p)) return false;
    return true;
  });
  const matches = String(q).split(",").some((one) => test(one));
  return { matches, media: String(q), onchange: null, addEventListener() {}, removeEventListener() {}, addListener() {}, removeListener() {}, dispatchEvent: () => false };
});

// observers: pages feature-detect them; nothing here changes after layout
class MutationObserver { constructor(cb) {} observe() {} disconnect() {} takeRecords() { return []; } }
class ResizeObserver { constructor(cb) {} observe() {} unobserve() {} disconnect() {} }
class IntersectionObserver {
  constructor(cb) { this._cb = cb; }
  observe(el) { setTimeout(() => this._cb([{ target: el, isIntersecting: true, intersectionRatio: 1, boundingClientRect: rectOf(el), time: $.now() }], this), 0); }
  unobserve() {} disconnect() {} takeRecords() { return []; }
}
exposeAll({ MutationObserver, ResizeObserver, IntersectionObserver });
def(G, "customElements", { define() {}, get() { return undefined; }, whenDefined: () => Promise.resolve() });
def(G, "PerformanceObserver", class PerformanceObserver { constructor() {} observe() {} disconnect() {} });
class MessageEvent extends Event { constructor(t, i = {}) { super(t, i); this.data = i.data; this.origin = i.origin || ""; this.source = i.source || null; } }
exposeAll({ MessageEvent });
def(G, "postMessage", (data) => { setTimeout(() => dispatch(G, new MessageEvent("message", { data, origin: location.origin })), 0); });
def(G, "Intl", {
  NumberFormat: class NumberFormat { constructor(l, o = {}) { this.o = o; } format(n) { const f = this.o.maximumFractionDigits; let s = (f === undefined ? String(n) : (+n).toFixed(f)); const [i, d] = s.split("."); return i.replace(/\B(?=(\d{3})+(?!\d))/g, ".") + (d ? "," + d : ""); } },
  DateTimeFormat: class DateTimeFormat { format(d) { return new Date(d).toLocaleString(); } resolvedOptions() { return { locale: "tr-TR", timeZone: "Europe/Istanbul" }; } },
  Collator: class Collator { compare(a, b) { return a < b ? -1 : a > b ? 1 : 0; } },
  PluralRules: class PluralRules { select(n) { return n === 1 ? "one" : "other"; } },
  RelativeTimeFormat: class RelativeTimeFormat { format(v, u) { return v + " " + u; } },
});
def(G, "CSS", { supports: () => true, escape: (s) => String(s).replace(/[^\w-]/g, (c) => "\\" + c) });
def(G, "Image", function Image(w, h) { const i = document.createElement("img"); if (w) i.setAttribute("width", w); if (h) i.setAttribute("height", h); return i; });
def(G, "DOMParser", class DOMParser { parseFromString(s) { const d = { body: document.createElement("body"), documentElement: document.createElement("html") }; d.body.innerHTML = s; d.querySelector = (x) => d.body.querySelector(x); d.querySelectorAll = (x) => d.body.querySelectorAll(x); return d; } });

// ---------------------------------------------------------------- text, URLs, encodings
function utf8Encode(s) {
  const bin = unescape(encodeURIComponent(s)), out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}
function utf8Decode(b) {
  let bin = "";
  for (let i = 0; i < b.length; i += 4096) bin += String.fromCharCode.apply(null, b.subarray(i, i + 4096));
  try { return decodeURIComponent(escape(bin)); } catch (e) { return bin; }
}
class TextEncoder { get encoding() { return "utf-8"; } encode(s = "") { return utf8Encode(String(s)); } }
class TextDecoder { constructor(l = "utf-8") { this.encoding = l; } decode(b) { return b ? utf8Decode(b instanceof ArrayBuffer ? new Uint8Array(b) : new Uint8Array(b.buffer, b.byteOffset, b.byteLength)) : ""; } }
const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
def(G, "btoa", (s) => {
  s = String(s);
  let out = "";
  for (let i = 0; i < s.length; i += 3) {
    const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
    if (a > 255 || b > 255 || c > 255) throw new DOMException("Dizgede Latin1 dışı karakter var", "InvalidCharacterError");
    out += B64[a >> 2] + B64[((a & 3) << 4) | (b >> 4 || 0)] + (i + 1 < s.length ? B64[((b & 15) << 2) | (c >> 6 || 0)] : "=") + (i + 2 < s.length ? B64[c & 63] : "=");
  }
  return out;
});
def(G, "atob", (s) => {
  s = String(s).replace(/[\s=]+/g, "");
  let out = "", acc = 0, bits = 0;
  for (const ch of s) {
    const v = B64.indexOf(ch);
    if (v < 0) throw new DOMException("Geçersiz base64", "InvalidCharacterError");
    acc = (acc << 6) | v; bits += 6;
    if (bits >= 8) { bits -= 8; out += String.fromCharCode((acc >> bits) & 255); }
  }
  return out;
});
exposeAll({ TextEncoder, TextDecoder });

const enc = (s) => encodeURIComponent(s).replace(/%20/g, "+").replace(/[!'()~]/g, (c) => "%" + c.charCodeAt(0).toString(16).toUpperCase());
const dec = (s) => { try { return decodeURIComponent(s.replace(/\+/g, " ")); } catch (e) { return s; } };
class URLSearchParams {
  constructor(init = "") {
    def(this, "_l", []); def(this, "_url", null);
    if (typeof init === "string") {
      for (const part of init.replace(/^\?/, "").split("&")) if (part) { const i = part.indexOf("="); this._l.push(i < 0 ? [dec(part), ""] : [dec(part.slice(0, i)), dec(part.slice(i + 1))]); }
    } else if (init && typeof init[Symbol.iterator] === "function") for (const [k, v] of init) this._l.push([String(k), String(v)]);
    else if (init) for (const k of Object.keys(init)) this._l.push([k, String(init[k])]);
  }
  _sync() { if (this._url) this._url._search = this.toString() ? "?" + this.toString() : ""; }
  append(k, v) { this._l.push([String(k), String(v)]); this._sync(); }
  delete(k) { this._l = this._l.filter((p) => p[0] !== k); this._sync(); }
  get(k) { const p = this._l.find((x) => x[0] === k); return p ? p[1] : null; }
  getAll(k) { return this._l.filter((x) => x[0] === k).map((x) => x[1]); }
  has(k) { return this._l.some((x) => x[0] === k); }
  set(k, v) { const i = this._l.findIndex((x) => x[0] === k); if (i < 0) this._l.push([String(k), String(v)]); else { this._l[i][1] = String(v); this._l = this._l.filter((x, j) => j <= i || x[0] !== k); } this._sync(); }
  sort() { this._l.sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0)); this._sync(); }
  forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
  keys() { return this._l.map((p) => p[0])[Symbol.iterator](); }
  values() { return this._l.map((p) => p[1])[Symbol.iterator](); }
  entries() { return this._l.map((p) => [p[0], p[1]])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  get size() { return this._l.length; }
  toString() { return this._l.map(([k, v]) => enc(k) + "=" + enc(v)).join("&"); }
}
class URL {
  constructor(u, base) {
    const full = base !== undefined ? $.resolve(String(base), String(u)) : String(u);
    const p = parseUrl(full);
    if (!p.protocol) throw new TypeError("Geçersiz URL: " + u);
    def(this, "_p", p); def(this, "_search", p.search); def(this, "_sp", null);
    this.hash = p.hash;
  }
  get protocol() { return this._p.protocol; }
  get host() { return this._p.host; } get hostname() { return this._p.hostname; } get port() { return this._p.port; }
  get pathname() { return this._p.pathname; }
  get search() { return this._search; }
  set search(v) { this._search = v && v[0] !== "?" ? "?" + v : v; this._sp = null; }
  get hash() { return this._hash || ""; } set hash(v) { def(this, "_hash", v && v[0] !== "#" ? "#" + v : v); }
  get origin() { return this._p.protocol + "//" + this._p.host; }
  get username() { return ""; } get password() { return ""; }
  get searchParams() { if (!this._sp) { this._sp = new URLSearchParams(this._search); this._sp._url = this; } return this._sp; }
  get href() { return this._p.protocol + (this._p.host || this._p.protocol === "file:" ? "//" : "") + this._p.host + this._p.pathname + this._search + this.hash; }
  toString() { return this.href; }
  toJSON() { return this.href; }
}
exposeAll({ URL, URLSearchParams });

// ---------------------------------------------------------------- storage
class Storage {
  getItem(k) { return $.storage("get", String(k)); }
  setItem(k, v) { if (!$.storage("set", String(k), String(v))) throw new DOMException("Depolama kotası aşıldı", "QuotaExceededError"); }
  removeItem(k) { $.storage("remove", String(k)); }
  clear() { $.storage("clear"); }
  key(i) { return $.storage("key", String(i)); }
  get length() { return $.storage("length"); }
}
class SessionStorage {
  constructor() { def(this, "_m", new Map()); }
  getItem(k) { return this._m.has(String(k)) ? this._m.get(String(k)) : null; }
  setItem(k, v) { this._m.set(String(k), String(v)); }
  removeItem(k) { this._m.delete(String(k)); }
  clear() { this._m.clear(); }
  key(i) { return [...this._m.keys()][i] ?? null; }
  get length() { return this._m.size; }
}
function storageProxy(s) {
  return new Proxy(s, {
    get(t, k) { if (typeof k !== "string" || k in t) { const v = t[k]; return typeof v === "function" ? v.bind(t) : v; } return t.getItem(k) ?? undefined; },
    set(t, k, v) { t.setItem(k, v); return true; },
    deleteProperty(t, k) { t.removeItem(k); return true; },
    has(t, k) { return k in t || t.getItem(String(k)) !== null; },
  });
}
def(G, "localStorage", storageProxy(new Storage()));
def(G, "sessionStorage", storageProxy(new SessionStorage()));
exposeAll({ Storage });

// ---------------------------------------------------------------- network
class Headers {
  constructor(init) {
    def(this, "_m", new Map());
    if (init instanceof Headers) init.forEach((v, k) => this.set(k, v));
    else if (Array.isArray(init)) for (const [k, v] of init) this.append(k, v);
    else if (init) for (const k of Object.keys(init)) this.set(k, init[k]);
  }
  append(k, v) { k = String(k).toLowerCase(); this._m.set(k, this._m.has(k) ? this._m.get(k) + ", " + v : String(v)); }
  set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); }
  get(k) { const v = this._m.get(String(k).toLowerCase()); return v === undefined ? null : v; }
  has(k) { return this._m.has(String(k).toLowerCase()); }
  delete(k) { this._m.delete(String(k).toLowerCase()); }
  forEach(f, t) { for (const [k, v] of this._m) f.call(t, v, k, this); }
  entries() { return this._m.entries(); } keys() { return this._m.keys(); } values() { return this._m.values(); }
  [Symbol.iterator]() { return this._m.entries(); }
}
const headersText = (h) => { let s = ""; h.forEach((v, k) => { s += k + ": " + v + "\n"; }); return s; };
class FormData {
  constructor(form) {
    def(this, "_l", []);
    if (form && form.elements) for (const e of form.elements) {
      const n = e.getAttribute("name");
      if (!n || e.disabled) continue;
      const t = e.type;
      if ((t === "checkbox" || t === "radio") && !e.checked) continue;
      if (t === "submit" || t === "button" || t === "reset" || t === "file") continue;
      this._l.push([n, e.value]);
    }
  }
  append(k, v) { this._l.push([String(k), String(v)]); }
  set(k, v) { this._l = this._l.filter((p) => p[0] !== k); this.append(k, v); }
  get(k) { const p = this._l.find((x) => x[0] === k); return p ? p[1] : null; }
  getAll(k) { return this._l.filter((x) => x[0] === k).map((x) => x[1]); }
  has(k) { return this._l.some((x) => x[0] === k); }
  delete(k) { this._l = this._l.filter((p) => p[0] !== k); }
  forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
  entries() { return this._l[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return this._l.map(([k, v]) => enc(k) + "=" + enc(v)).join("&"); }
}
class Blob {
  constructor(parts = [], opts = {}) { def(this, "_t", parts.map((p) => (typeof p === "string" ? p : p instanceof ArrayBuffer ? utf8Decode(new Uint8Array(p)) : String(p))).join("")); this.type = opts.type || ""; }
  get size() { return utf8Encode(this._t).length; }
  text() { return Promise.resolve(this._t); }
  arrayBuffer() { return Promise.resolve(utf8Encode(this._t).buffer); }
}
function bodyToText(b) {
  if (b === undefined || b === null) return null;
  if (typeof b === "string") return b;
  if (b instanceof URLSearchParams || b instanceof FormData) return b.toString();
  if (b instanceof Blob) return b._t;
  if (b instanceof ArrayBuffer) return utf8Decode(new Uint8Array(b));
  if (ArrayBuffer.isView(b)) return utf8Decode(new Uint8Array(b.buffer, b.byteOffset, b.byteLength));
  return String(b);
}
class Body {
  _init(text, buf) { def(this, "_text", text); def(this, "_buf", buf); def(this, "bodyUsed", false); }
  text() { this.bodyUsed = true; return Promise.resolve(this._text === null ? "" : this._text); }
  json() { return this.text().then((t) => JSON.parse(t)); }
  arrayBuffer() { this.bodyUsed = true; return Promise.resolve(this._buf || utf8Encode(this._text || "").buffer); }
  blob() { return this.text().then((t) => new Blob([t], { type: this.headers.get("content-type") || "" })); }
  formData() { return this.text().then((t) => { const f = new FormData(); for (const [k, v] of new URLSearchParams(t)) f.append(k, v); return f; }); }
}
class Response extends Body {
  constructor(body = null, init = {}) {
    super();
    this._init(bodyToText(body), null);
    this.status = init.status === undefined ? 200 : init.status; this.statusText = init.statusText || "";
    this.headers = new Headers(init.headers); this.url = ""; this.redirected = false; this.type = "basic";
  }
  get ok() { return this.status >= 200 && this.status < 300; }
  clone() { const r = new Response(this._text, { status: this.status, statusText: this.statusText, headers: this.headers }); r.url = this.url; r._buf = this._buf; return r; }
  static json(d, init) { return new Response(JSON.stringify(d), Object.assign({ headers: { "content-type": "application/json" } }, init)); }
}
class Request extends Body {
  constructor(input, init = {}) {
    super();
    const src = input instanceof Request ? input : null;
    this.url = src ? src.url : String(input);
    this.method = String(init.method || (src && src.method) || "GET").toUpperCase();
    this.headers = new Headers(init.headers || (src && src.headers));
    this._init(bodyToText(init.body !== undefined ? init.body : src && src._text), null);
    if (this._text !== null && !this.headers.has("content-type")) this.headers.set("content-type", init.body instanceof URLSearchParams || init.body instanceof FormData ? "application/x-www-form-urlencoded;charset=UTF-8" : "text/plain;charset=UTF-8");
    this.signal = init.signal || null; this.credentials = init.credentials || "same-origin"; this.mode = "cors"; this.cache = "default"; this.redirect = "follow";
  }
  clone() { return new Request(this); }
}
function makeResponse(r) {
  const res = new Response(null, { status: r.status, headers: r.type ? { "content-type": r.type } : {} });
  res._init(r.text, r.buf);
  res.url = r.url;
  return res;
}
def(G, "fetch", (input, init) => new Promise((resolve, reject) => {
  let req;
  try { req = new Request(input, init); } catch (e) { reject(e); return; }
  if (req.signal && req.signal.aborted) { reject(new DOMException("İstek iptal edildi", "AbortError")); return; }
  setTimeout(() => {
    try { resolve(makeResponse($.fetch(req.url, req.method, headersText(req.headers), req._text))); }
    catch (e) { reject(new TypeError("Failed to fetch")); }
  }, 0);
}));
class AbortSignal extends EventTarget { constructor() { super(); this.aborted = false; this.reason = undefined; } throwIfAborted() { if (this.aborted) throw this.reason; } }
class AbortController { constructor() { this.signal = new AbortSignal(); } abort(r) { if (this.signal.aborted) return; this.signal.aborted = true; this.signal.reason = r || new DOMException("İstek iptal edildi", "AbortError"); this.signal.dispatchEvent(new Event("abort")); } }
class XMLHttpRequest extends EventTarget {
  constructor() { super(); this.readyState = 0; this.status = 0; this.statusText = ""; this.responseText = ""; this.response = ""; this.responseURL = ""; this.responseType = ""; this.timeout = 0; this.withCredentials = false; this.upload = new EventTarget(); def(this, "_h", new Headers()); def(this, "_rh", new Headers()); }
  open(method, url, async = true) { def(this, "_m", String(method).toUpperCase()); def(this, "_u", String(url)); def(this, "_async", async !== false); this._h = new Headers(); this._setState(1); }
  setRequestHeader(k, v) { this._h.append(k, v); }
  getResponseHeader(k) { return this._rh.get(k); }
  getAllResponseHeaders() { return headersText(this._rh).replace(/\n/g, "\r\n"); }
  overrideMimeType() {}
  _setState(s) { this.readyState = s; this._fire("readystatechange"); }
  _fire(t, extra) { const e = new Event(t); Object.assign(e, extra); try { const h = this["on" + t]; if (typeof h === "function") h.call(this, e); } catch (x) { reportError(x); } dispatch(this, e); }
  send(body) {
    const run = () => {
      if (this._aborted) return;
      try {
        const r = $.fetch(this._u, this._m, headersText(this._h), bodyToText(body));
        this.status = r.status; this.statusText = r.status === 200 ? "OK" : ""; this.responseURL = r.url;
        if (r.type) this._rh.set("content-type", r.type);
        this._setState(2); this._setState(3);
        if (this.responseType === "arraybuffer") this.response = r.buf;
        else if (this.responseType === "json") { try { this.response = JSON.parse(r.text); } catch (e) { this.response = null; } }
        else { this.responseText = r.text; this.response = r.text; }
        this._setState(4);
        this._fire("load"); this._fire("loadend");
      } catch (e) {
        this.status = 0; this._setState(4); this._fire("error"); this._fire("loadend");
      }
    };
    if (this._async) setTimeout(run, 0); else run();
  }
  abort() { def(this, "_aborted", true); if (this.readyState > 0 && this.readyState < 4) { this.readyState = 4; this.status = 0; this._fire("abort"); } }
}
exposeAll({ Headers, FormData, Blob, Response, Request, AbortController, AbortSignal, XMLHttpRequest });
})
