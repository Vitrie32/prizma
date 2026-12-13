/* js [-e kod | dosya.js] [argümanlar]: the QuickJS JavaScript engine on the command line.
 * Without arguments it is an interactive session. */
#include <callstack.h>
#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

#define MEMORY_LIMIT (96UL * 1024 * 1024)
/* The user stack is only 256 KiB, so the engine runs on a block from malloc; the JavaScript
 * limit leaves room below it for the C code the engine calls. */
#define STACK_SIZE (4UL * 1024 * 1024)
#define STACK_LIMIT (STACK_SIZE - 512UL * 1024)

#define RED "\x1b[31m"
#define RESET "\x1b[0m"

static JSValue inspect_fn;
static int exit_status;

/* node-style value printer. Written in JavaScript: it walks objects through the normal
 * reflection API, which is shorter than doing it with the C API. Regular expression literals
 * are avoided so that the text survives being turned into a C string by the preprocessor. */
#define SOURCE(...) #__VA_ARGS__
static const char inspect_source[] = SOURCE(
(function () {
    var Q = String.fromCharCode(39);
    function quote(s) {
        var q = Q;
        if (s.indexOf(Q) >= 0) q = s.indexOf("\"") < 0 ? "\"" : "`";
        var r = "";
        for (var i = 0; i < s.length; i++) {
            var c = s[i];
            if (c === "\n") r += "\\n";
            else if (c === "\t") r += "\\t";
            else if (c === "\\") r += "\\\\";
            else if (c === q) r += "\\" + c;
            else r += c;
        }
        return q + r + q;
    }
    function isIdent(k) {
        if (k.length === 0) return false;
        for (var i = 0; i < k.length; i++) {
            var c = k[i];
            if (!((c >= "a" && c <= "z") || (c >= "A" && c <= "Z") || c === "_" || c === "$" || (i > 0 && c >= "0" && c <= "9"))) return false;
        }
        return true;
    }
    function ctorName(o) {
        for (var p = o; p !== null; p = Object.getPrototypeOf(p)) {
            var d = Object.getOwnPropertyDescriptor(p, "constructor");
            if (d && typeof d.value === "function" && d.value.name) return d.value.name;
        }
        return null;
    }
    function indent(s) { return s.split("\n").join("\n  "); }
    function wrap(open, close, parts, prefix, packed) {
        if (parts.length === 0) return prefix + open + close;
        var len = prefix.length + 4;
        var multi = false;
        for (var i = 0; i < parts.length; i++) {
            len += parts[i].length + 2;
            if (parts[i].indexOf("\n") >= 0) multi = true;
        }
        if (!multi && len <= 72) return prefix + open + " " + parts.join(", ") + " " + close;
        if (packed && !multi) {
            var lines = [], line = "";
            for (var j = 0; j < parts.length; j++) {
                var piece = parts[j] + (j + 1 < parts.length ? "," : "");
                if (line !== "" && line.length + piece.length + 1 > 70) { lines.push(line); line = ""; }
                line += (line === "" ? "" : " ") + piece;
            }
            lines.push(line);
            return prefix + open + "\n  " + lines.join("\n  ") + "\n" + close;
        }
        return prefix + open + "\n  " + indent(parts.join(",\n")) + "\n" + close;
    }
    function keyText(k) {
        if (typeof k === "symbol") return "[" + k.toString() + "]";
        return isIdent(k) ? k : quote(k);
    }
    function props(v, depth, seen, skipIndex) {
        var out = [], keys = Reflect.ownKeys(v);
        for (var i = 0; i < keys.length; i++) {
            var k = keys[i];
            if (skipIndex && typeof k === "string" && k !== "length" && String(k >>> 0) === k) continue;
            if (skipIndex && k === "length") continue;
            var d = Object.getOwnPropertyDescriptor(v, k);
            if (!d.enumerable) continue;
            var text;
            if (d.get || d.set) text = d.get && d.set ? "[Getter/Setter]" : d.get ? "[Getter]" : "[Setter]";
            else text = fmt(d.value, depth + 1, seen, true);
            out.push(keyText(k) + ": " + text);
        }
        return out;
    }
    function fmt(v, depth, seen, quoteStrings) {
        var t = typeof v;
        if (t === "string") return quoteStrings ? quote(v) : v;
        if (t === "number") return Object.is(v, -0) ? "-0" : String(v);
        if (t === "bigint") return String(v) + "n";
        if (t === "symbol") return v.toString();
        if (v === null || t !== "object" && t !== "function") return String(v);
        if (seen.indexOf(v) >= 0) return "[Circular]";
        var name = ctorName(v);
        if (t === "function") {
            var src = Function.prototype.toString.call(v);
            var base;
            if (src.slice(0, 5) === "class") base = "[class " + (v.name || "(anonymous)") + "]";
            else base = "[" + (name || "Function") + (v.name ? ": " + v.name : " (anonymous)") + "]";
            var fp = props(v, depth, seen, false);
            return fp.length ? wrap("{", "}", fp, base + " ", false) : base;
        }
        if (v instanceof Error) {
            var st = v.stack;
            if (typeof st !== "string" || st === "") return String(v);
            return String(v) + "\n" + (st.charAt(st.length - 1) === "\n" ? st.slice(0, -1) : st);
        }
        if (v instanceof Date) return isNaN(v.getTime()) ? "Invalid Date" : v.toISOString();
        if (v instanceof RegExp) return String(v);
        if (depth > 2) return Array.isArray(v) ? "[Array]" : "[" + (name || "Object") + "]";
        seen.push(v);
        var res;
        if (Array.isArray(v)) {
            var items = [], holes = 0;
            for (var i = 0; i < v.length && items.length < 100; i++) {
                if (i in v) {
                    if (holes) { items.push("<" + holes + " empty item" + (holes > 1 ? "s" : "") + ">"); holes = 0; }
                    items.push(fmt(v[i], depth + 1, seen, true));
                } else holes++;
            }
            if (holes) items.push("<" + holes + " empty item" + (holes > 1 ? "s" : "") + ">");
            if (v.length > 100) items.push("... " + (v.length - 100) + " more items");
            items = items.concat(props(v, depth, seen, true));
            res = wrap("[", "]", items, name && name !== "Array" ? name + "(" + v.length + ") " : "", true);
        } else if (v instanceof Map) {
            var m = [];
            v.forEach(function (val, key) { m.push(fmt(key, depth + 1, seen, true) + " => " + fmt(val, depth + 1, seen, true)); });
            res = wrap("{", "}", m.concat(props(v, depth, seen, false)), "Map(" + v.size + ") ", false);
        } else if (v instanceof Set) {
            var s = [];
            v.forEach(function (val) { s.push(fmt(val, depth + 1, seen, true)); });
            res = wrap("{", "}", s.concat(props(v, depth, seen, false)), "Set(" + v.size + ") ", false);
        } else if (ArrayBuffer.isView(v) && !(v instanceof DataView)) {
            var n = [];
            for (var j = 0; j < v.length && j < 100; j++) n.push(fmt(v[j], depth + 1, seen, true));
            if (v.length > 100) n.push("... " + (v.length - 100) + " more items");
            res = wrap("[", "]", n, name + "(" + v.length + ") ", true);
        } else if (v instanceof Promise) {
            res = "Promise { <state unknown> }";
        } else if (v instanceof WeakMap || v instanceof WeakSet) {
            res = name + " { <items unknown> }";
        } else {
            var prefix = name === "Object" ? "" : name === null ? "[Object: null prototype] " : name + " ";
            var tag = v[Symbol.toStringTag];
            if (typeof tag === "string" && tag !== name) prefix = (name || "Object") + " [" + tag + "] ";
            res = wrap("{", "}", props(v, depth, seen, false), prefix, false);
        }
        seen.pop();
        return res;
    }
    return function (v, quoteStrings) { return fmt(v, 0, [], quoteStrings); };
})()
);

static void put_fd(int fd, const char *s, size_t n) { write_all(fd, s, n); }

/* Text of a value as console.log shows it. Strings are raw unless `quote` is set. */
static char *show(JSContext *ctx, JSValueConst v, bool quote, size_t *len) {
    if (!quote && JS_IsString(v)) {
        const char *s = JS_ToCStringLen(ctx, len, v);
        if (!s) return NULL;
        char *copy = malloc(*len + 1);
        if (copy) memcpy(copy, s, *len + 1);
        JS_FreeCString(ctx, s);
        return copy;
    }
    JSValue args[2] = { JS_DupValue(ctx, v), JS_NewBool(ctx, quote) };
    JSValue r = JS_Call(ctx, inspect_fn, JS_UNDEFINED, 2, args);
    JS_FreeValue(ctx, args[0]);
    const char *s = JS_IsException(r) ? NULL : JS_ToCStringLen(ctx, len, r);
    JS_FreeValue(ctx, r);
    if (!s) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        s = "[value cannot be shown]";
        *len = strlen(s);
        char *copy = malloc(*len + 1);
        if (copy) memcpy(copy, s, *len + 1);
        return copy;
    }
    char *copy = malloc(*len + 1);
    if (copy) memcpy(copy, s, *len + 1);
    JS_FreeCString(ctx, s);
    return copy;
}

/* console.log (magic 1) and console.error (magic 2): arguments joined by spaces. */
static JSValue js_console(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int magic) {
    (void)this_val;
    for (int i = 0; i < argc; i++) {
        size_t len;
        char *text = show(ctx, argv[i], false, &len);
        if (!text) return JS_EXCEPTION;
        if (i) put_fd(magic, " ", 1);
        put_fd(magic, text, len);
        free(text);
    }
    put_fd(magic, "\n", 1);
    return JS_UNDEFINED;
}

static void report_exception(JSContext *ctx, bool color) {
    JSValue exc = JS_GetException(ctx);
    size_t len;
    char *text = show(ctx, exc, true, &len);
    const char *on = color ? RED : "", *off = color ? RESET : "";
    put_fd(2, on, strlen(on));
    if (!JS_IsError(ctx, exc)) put_fd(2, "Uncaught ", 9);
    if (text) put_fd(2, text, len);
    put_fd(2, off, strlen(off));
    put_fd(2, "\n", 1);
    free(text);
    JS_FreeValue(ctx, exc);
}

static void rejection_tracker(JSContext *ctx, JSValueConst promise, JSValueConst reason, JS_BOOL handled, void *opaque) {
    (void)promise; (void)opaque;
    if (handled) return;
    size_t len;
    char *text = show(ctx, reason, true, &len);
    put_fd(2, "Uncaught (in promise) ", 22);
    if (text) put_fd(2, text, len);
    put_fd(2, "\n", 1);
    free(text);
    exit_status = 1;
}

/* Runs promise reactions and async continuations until none are left. */
static bool run_jobs(JSContext *ctx, bool color) {
    JSRuntime *rt = JS_GetRuntime(ctx);
    for (;;) {
        JSContext *job_ctx;
        int r = JS_ExecutePendingJob(rt, &job_ctx);
        if (r == 0) return true;
        if (r < 0) { report_exception(job_ctx, color); return false; }
    }
}

static char *read_file(const char *path, size_t *length) {
    int fd = open(path);
    if (fd < 0) return NULL;
    size_t cap = 4096, used = 0;
    char *buf = malloc(cap + 1);
    for (;;) {
        if (!buf) break;
        if (used == cap) {
            cap *= 2;
            char *bigger = realloc(buf, cap + 1);
            if (!bigger) { free(buf); buf = NULL; break; }
            buf = bigger;
        }
        int64_t n = read(fd, buf + used, cap - used);
        if (n < 0) { free(buf); buf = NULL; break; }
        if (n == 0) break;
        used += n;
    }
    close(fd);
    if (buf) { buf[used] = 0; *length = used; }
    return buf;
}

static JSValue js_read_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) return JS_EXCEPTION;
    size_t len;
    char *data = read_file(path, &len);
    JSValue r = data ? JS_NewStringLen(ctx, data, len) : JS_ThrowReferenceError(ctx, "%s: dosya okunamadı", path);
    JS_FreeCString(ctx, path);
    free(data);
    return r;
}

static JSValue js_exit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int code = 0;
    if (argc > 0) JS_ToInt32(ctx, &code, argv[0]);
    exit(code);
}

static JSValue js_sleep(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t ms = 0;
    if (argc > 0) JS_ToInt64(ctx, &ms, argv[0]);
    if (ms > 0) sleep((uint64_t)ms);
    return JS_UNDEFINED;
}

static JSValue js_gc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    JS_RunGC(JS_GetRuntime(ctx));
    return JS_UNDEFINED;
}

static JSValue js_now(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewFloat64(ctx, (double)uptime());
}

/* import "./x.js": modules are read from the file system; relative names resolve against the
 * importing file by the engine's default normalizer. */
static JSModuleDef *module_loader(JSContext *ctx, const char *name, void *opaque) {
    (void)opaque;
    size_t len;
    char *src = read_file(name, &len);
    if (!src) {
        JS_ThrowReferenceError(ctx, "modül yüklenemedi: %s", name);
        return NULL;
    }
    JSValue func = JS_Eval(ctx, src, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(src);
    if (JS_IsException(func)) return NULL;
    JSModuleDef *m = JS_VALUE_GET_PTR(func);
    JS_FreeValue(ctx, func);
    return m;
}

static void define_function(JSContext *ctx, JSValueConst obj, const char *name, JSCFunction *fn, int length) {
    JS_SetPropertyStr(ctx, obj, name, JS_NewCFunction(ctx, fn, name, length));
}

static void define_console(JSContext *ctx, JSValueConst global) {
    JSValue console = JS_NewObject(ctx);
    static const struct { const char *name; int fd; } methods[] = {
        { "log", 1 }, { "info", 1 }, { "debug", 1 }, { "error", 2 }, { "warn", 2 },
    };
    for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++)
        JS_SetPropertyStr(ctx, console, methods[i].name,
                          JS_NewCFunctionMagic(ctx, js_console, methods[i].name, 0, JS_CFUNC_generic_magic, methods[i].fd));
    JS_SetPropertyStr(ctx, global, "console", console);
    JS_SetPropertyStr(ctx, global, "print",
                      JS_NewCFunctionMagic(ctx, js_console, "print", 0, JS_CFUNC_generic_magic, 1));
}

static JSContext *new_context(JSRuntime *rt, int argc, char **argv) {
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return NULL;
    JSValue global = JS_GetGlobalObject(ctx);
    inspect_fn = JS_Eval(ctx, inspect_source, sizeof(inspect_source) - 1, "<inspect>", JS_EVAL_TYPE_GLOBAL);
    define_console(ctx, global);
    static const char init[] = "globalThis.queueMicrotask = f => { Promise.resolve().then(f); };";
    JS_FreeValue(ctx, JS_Eval(ctx, init, sizeof(init) - 1, "<init>", JS_EVAL_TYPE_GLOBAL));
    define_function(ctx, global, "readFile", js_read_file, 1);
    define_function(ctx, global, "exit", js_exit, 1);
    define_function(ctx, global, "sleep", js_sleep, 1);
    define_function(ctx, global, "gc", js_gc, 0);
    JSValue performance = JS_NewObject(ctx);
    define_function(ctx, performance, "now", js_now, 0);
    JS_SetPropertyStr(ctx, global, "performance", performance);
    JSValue args = JS_NewArray(ctx);
    for (int i = 0; i < argc; i++) JS_SetPropertyUint32(ctx, args, i, JS_NewString(ctx, argv[i]));
    JS_SetPropertyStr(ctx, global, "scriptArgs", args);
    JS_FreeValue(ctx, global);
    return ctx;
}

static int run_source(JSContext *ctx, const char *src, size_t len, const char *name, bool module) {
    JSValue r = JS_Eval(ctx, src, len, name, module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) { report_exception(ctx, false); return 1; }
    JS_FreeValue(ctx, r);
    return run_jobs(ctx, false) && !exit_status ? 0 : 1;
}

/* ---- interactive session ---- */

static char line_buf[1024];
static size_t line_used, line_have;

/* One line without its newline; false at end of input. The console hands over whole lines, a
 * pipe may hand over several at once. */
static bool read_line(char *out, size_t size) {
    size_t n = 0;
    for (;;) {
        while (line_used < line_have) {
            char c = line_buf[line_used++];
            if (c == '\n') { out[n] = 0; return true; }
            if (c != '\r' && n + 1 < size) out[n++] = c;
        }
        int64_t got = read(0, line_buf, sizeof(line_buf));
        if (got <= 0) { out[n] = 0; return n > 0; }
        line_used = 0;
        line_have = (size_t)got;
    }
}

/* True when brackets, quotes or a comment are still open at the end of the text. */
static bool unfinished(const char *s) {
    int depth = 0;
    char quote = 0;
    bool block_comment = false;
    for (; *s; s++) {
        if (block_comment) { if (s[0] == '*' && s[1] == '/') { block_comment = false; s++; } continue; }
        if (quote) {
            if (*s == '\\' && s[1]) s++;
            else if (*s == quote) quote = 0;
            continue;
        }
        if (s[0] == '/' && s[1] == '/') { while (s[1] && s[1] != '\n') s++; }
        else if (s[0] == '/' && s[1] == '*') { block_comment = true; s++; }
        else if (*s == '"' || *s == '\'' || *s == '`') quote = *s;
        else if (*s == '(' || *s == '[' || *s == '{') depth++;
        else if (*s == ')' || *s == ']' || *s == '}') depth--;
    }
    return depth > 0 || block_comment || quote == '`';
}

/* A syntax error caused by the line ending too early asks for more input; the pending
 * exception is kept for the caller otherwise. */
static bool needs_more(JSContext *ctx, const char *source) {
    JSValue exc = JS_GetException(ctx);
    bool more = false;
    if (JS_IsError(ctx, exc)) {
        JSValue msg = JS_GetPropertyStr(ctx, exc, "message");
        const char *s = JS_ToCString(ctx, msg);
        size_t n = s ? strlen(s) : 0;
        /* Open brackets, or an error about an empty token ('') where the text stopped, mean that
         * more follows. A string cut off at the line end is a plain error. */
        more = s && (unfinished(source) || (n >= 2 && !strcmp(s + n - 2, "''")));
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, msg);
    }
    if (more) JS_FreeValue(ctx, exc);
    else JS_Throw(ctx, exc);
    return more;
}

static int repl(JSContext *ctx) {
    puts("QuickJS " CONFIG_VERSION " - çıkmak için Ctrl-D veya exit()");
    char *source = NULL;
    size_t source_len = 0;
    for (;;) {
        fputs(source ? "... " : "js> ", stdout);
        char line[1024];
        if (!read_line(line, sizeof(line))) { putchar('\n'); break; }
        size_t n = strlen(line);
        char *joined = realloc(source, source_len + n + 2);
        if (!joined) { puts("bellek yetersiz"); break; }
        source = joined;
        memcpy(source + source_len, line, n);
        source_len += n;
        source[source_len++] = '\n';
        source[source_len] = 0;
        if (source_len == 1) { free(source); source = NULL; source_len = 0; continue; }

        JSValue r = JS_Eval(ctx, source, source_len, "<stdin>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r) && needs_more(ctx, source)) continue;
        free(source);
        source = NULL;
        source_len = 0;
        if (JS_IsException(r)) report_exception(ctx, true);
        else {
            size_t len;
            char *text = show(ctx, r, true, &len);
            if (text) { fwrite(text, 1, len, stdout); putchar('\n'); }
            free(text);
        }
        JS_FreeValue(ctx, r);
        run_jobs(ctx, true);
    }
    free(source);
    return 0;
}

static int run_js(int argc, char **argv) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) { puts("js: bellek yetersiz"); return 1; }
    JS_SetMemoryLimit(rt, MEMORY_LIMIT);
    JS_SetMaxStackSize(rt, STACK_LIMIT);
    JS_SetModuleLoaderFunc(rt, NULL, module_loader, NULL);
    JS_SetHostPromiseRejectionTracker(rt, rejection_tracker, NULL);

    int first = 1;
    const char *code = NULL;
    if (argc > 1 && !strcmp(argv[1], "-e")) {
        if (argc < 3) { puts("Kullanım: js [-e kod | dosya.js] [argümanlar]"); return 1; }
        code = argv[2];
        first = 3;
    } else if (argc > 1) {
        first = 2;
    }
    JSContext *ctx = new_context(rt, argc - first, argv + first);
    if (!ctx) { puts("js: bellek yetersiz"); return 1; }

    if (code) return run_source(ctx, code, strlen(code), "<komut>", false);
    if (argc > 1) {
        size_t len;
        char *src = read_file(argv[1], &len);
        if (!src) { printf("js: %s: dosya açılamadı\n", argv[1]); return 1; }
        size_t name_len = strlen(argv[1]);
        bool module = (name_len > 4 && !strcmp(argv[1] + name_len - 4, ".mjs")) || JS_DetectModule(src, len);
        return run_source(ctx, src, len, argv[1], module);
    }
    return repl(ctx);
}

struct args { int argc; char **argv; };

static void *run(void *data) {
    struct args *args = data;
    return (void *)(intptr_t)run_js(args->argc, args->argv);
}

int main(int argc, char **argv) {
    struct args args = { argc, argv };
    void *stack = malloc(STACK_SIZE);
    if (!stack) { puts("js: bellek yetersiz"); return 1; }
    return (int)(intptr_t)call_on_stack(stack, STACK_SIZE, run, &args);
}
