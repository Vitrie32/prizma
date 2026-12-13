/* jstest: checks the C library pieces the JavaScript engine relies on (float formatting, time)
 * and runs snippets through the engine, comparing each result with what any conforming engine
 * gives. Prints PASS/FAIL per check; exits 0 only if all pass. */
#include <callstack.h>
#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

/* As in js: the engine gets a stack larger than the 256 KiB the process starts with. */
#define STACK_SIZE (4UL * 1024 * 1024)

static int failures, total;
static JSRuntime *rt;
static JSContext *ctx;

static void report(const char *name, bool pass, const char *got, const char *want) {
    total++;
    if (pass) { printf("[PASS] %s\n", name); return; }
    failures++;
    printf("[FAIL] %s: got \"%s\", want \"%s\"\n", name, got, want);
}

/* ---- C library ---- */

static void check_format(const char *name, const char *want, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    report(name, !strcmp(buf, want), buf, want);
}

static void test_libc(void) {
    check_format("printf %f", "3.141590", "%f", 3.14159);
    check_format("printf %.2f rounds the exact value", "2.67", "%.2f", 2.675);
    check_format("printf %.0f ties to even", "0 2 2", "%.0f %.0f %.0f", 0.5, 1.5, 2.5);
    check_format("printf %e", "1.234568e+04", "%e", 12345.678);
    check_format("printf %.3E", "1.235E-05", "%.3E", 0.0000123456);
    check_format("printf %g small and large", "0.0001 1e-05 1.23457e+08", "%g %g %g", 0.0001, 0.00001, 123456789.0);
    check_format("printf %g drops zeros, %#g keeps them", "100 100.000", "%g %#g", 100.0, 100.0);
    check_format("printf width and flags", "    -3.142|2.2       |-0001.50|+2.50", "%10.3f|%-10.1f|%08.2f|%+.2f", -3.14159, 2.25, -1.5, 2.5);
    check_format("printf inf and nan", "  nan -inf INF", "%5f %f %F", __builtin_nan(""), -__builtin_inf(), __builtin_inf());
    check_format("printf zero and negative zero", "0.000000 -0.000000 0.000000e+00", "%f %f %e", 0.0, -0.0, 0.0);
    check_format("printf tiny subnormal", "4.940656e-324", "%e", 4.9406564584124654e-324);
    check_format("printf 1e22 exact", "10000000000000000000000.00", "%.2f", 1e22);
    check_format("printf star width and precision", "[ 3.14] [3.1]", "[%*.*f] [%.*f]", 5, 2, 3.14159, 1, 3.14159);
    check_format("printf integers still work", "-5 +5 007 ff 18446744073709551615 12", "%d %+d %03d %x %lu %zu", -5, 5, 7, 255, (unsigned long)-1, (size_t)12);
    check_format("printf %+07d", "+000005", "%+07d", 5);
    check_format("printf strings", "[   ab] [abc  ] (null)", "[%5.2s] [%-5s] %s", "abc", "abc", (char *)0);

    char big[400];
    int n = snprintf(big, sizeof(big), "%f", 1e300);
    report("printf 1e300 has all 301 integer digits", n == 308 && !strncmp(big, "1000000000000000052504760255204420248704468581108", 49), big, "1000...");
    n = snprintf(big, 8, "%f", 123456.789);
    report("snprintf truncates and reports the full length", n == 13 && !strcmp(big, "123456."), big, "123456.");

    int64_t a = (int64_t)uptime();
    struct prizma_time now;
    report("RTC is readable", wall_time(&now) == 0 && now.year >= 2024, "", "year >= 2024");
    (void)a;
}

/* ---- JavaScript ---- */

static int run_jobs(void) {
    JSContext *c;
    int r, count = 0;
    while ((r = JS_ExecutePendingJob(rt, &c)) > 0) count++;
    return r < 0 ? -1 : count;
}

static void describe_exception(char *out, size_t size) {
    JSValue exc = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, exc);
    snprintf(out, size, "exception: %s", s ? s : "?");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, exc);
}

/* Runs `code`, lets pending promise jobs finish, then compares the string form of the script's
 * value (or of globalThis.R for the async tests, which store their answer there). */
static void js_check(const char *name, const char *code, const char *want, bool async) {
    char got[512];
    JSValue r = JS_Eval(ctx, code, strlen(code), "<jstest>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) { describe_exception(got, sizeof(got)); report(name, false, got, want); return; }
    if (run_jobs() < 0) { describe_exception(got, sizeof(got)); report(name, false, got, want); JS_FreeValue(ctx, r); return; }
    if (async) {
        JS_FreeValue(ctx, r);
        static const char answer[] = "String(globalThis.R)";
        r = JS_Eval(ctx, answer, sizeof(answer) - 1, "<jstest>", JS_EVAL_TYPE_GLOBAL);
    }
    const char *s = JS_ToCString(ctx, r);
    snprintf(got, sizeof(got), "%s", s ? s : "(exception)");
    if (!s) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, r);
    report(name, !strcmp(got, want), got, want);
}

static void check(const char *name, const char *code, const char *want) { js_check(name, code, want, false); }
static void check_async(const char *name, const char *code, const char *want) { js_check(name, code, want, true); }

static void test_numbers(void) {
    check("arithmetic", "1 + 2 * 3 - 4 / 8", "6.5");
    check("integer overflow into double", "2147483647 + 1", "2147483648");
    check("exponent operator", "2 ** 0.5 === Math.SQRT2", "true");
    check("Math.sin/cos", "Math.sin(Math.PI / 2) + Math.cos(0)", "2");
    check("sin^2 + cos^2 = 1", "Math.abs(Math.sin(0.7) ** 2 + Math.cos(0.7) ** 2 - 1) < 1e-15", "true");
    check("Math.pow", "Math.pow(2, 10) + Math.pow(2, -2) + Math.pow(10, 21)", "1e+21");
    check("Math.sqrt/cbrt/hypot", "[Math.sqrt(144), Math.cbrt(27), Math.hypot(3, 4)].join()", "12,3,5");
    check("Math.floor/ceil/trunc", "[Math.floor(-1.5), Math.ceil(-1.5), Math.trunc(-4.7), Math.trunc(4.7)].join()", "-2,-1,-4,4");
    check("Math.round", "[Math.round(2.5), Math.round(-2.5), Math.round(0.49999999999999994), Math.round(-0.2)].map(String).join()", "3,-2,0,0");
    check("trig identities", "Math.abs(Math.atan2(1, 1) * 4 - Math.PI) < 1e-15 && Math.abs(Math.tan(Math.PI / 4) - 1) < 1e-15", "true");
    check("inverse trig", "[Math.asin(1) * 2 === Math.PI, Math.acos(1), Math.atan(0)].join()", "true,0,0");
    check("exp/log", "[Math.exp(0), Math.log(Math.E), Math.abs(Math.log10(1000) - 3) < 1e-12, Math.log2(1024)].join()", "1,1,true,10");
    check("hyperbolic", "Math.abs(Math.cosh(1) ** 2 - Math.sinh(1) ** 2 - 1) < 1e-12 && Math.tanh(0) === 0", "true");
    check("Math.min/max/sign/abs", "[Math.max(1, 3, 2), Math.min(), Math.sign(-3), Math.abs(-7.5)].join()", "3,Infinity,-1,7.5");
    check("Math.fround/imul/clz32", "[Math.fround(5.5), Math.fround(5.05), Math.imul(65536, 65536), Math.clz32(1)].join()", "5.5,5.050000190734863,0,31");
    check("0.1 + 0.2", "0.1 + 0.2", "0.30000000000000004");
    check("large and small to string", "[1e21, 1e-7, 123456789012345680000, 5e-324, 1.7976931348623157e308].join()", "1e+21,1e-7,123456789012345680000,5e-324,1.7976931348623157e+308");
    check("-0 and NaN", "[String(-0), Object.is(-0, 0), 1 / -0, NaN, 0 / 0 === 0 / 0].join()", "0,false,-Infinity,NaN,false");
    check("toFixed", "[(1234.5678).toFixed(2), (1.005).toFixed(2), (0).toFixed(3), (-1.5).toFixed(0), (1e21).toFixed(2)].join()", "1234.57,1.00,0.000,-2,1e+21");
    check("toPrecision", "[(0.000001234).toPrecision(2), (123456).toPrecision(2), (1.25).toPrecision(2)].join()", "0.0000012,1.2e+5,1.3");
    check("toExponential", "[(12345.6789).toExponential(3), (0).toExponential(), (1e-10).toExponential(1)].join()", "1.235e+4,0e+0,1.0e-10");
    check("toString with radix", "[(255).toString(16), (0.5).toString(2), (-10).toString(3), (1e21).toString(7).length].join()", "ff,0.1,-101,25");
    check("parseFloat", "[parseFloat('3.14abc'), parseFloat('1e3'), parseFloat('.5'), parseFloat('x')].join()", "3.14,1000,0.5,NaN");
    check("parseInt", "[parseInt('0x1f'), parseInt('  42px'), parseInt('101', 2), parseInt('9007199254740993'), parseInt('')].join()", "31,42,5,9007199254740992,NaN");
    check("Number()", "[Number(''), Number(' 12 '), Number('12abc'), Number('0b11'), Number(null), Number(undefined)].join()", "0,12,NaN,3,0,NaN");
    check("number methods", "[Number.isInteger(5.0), Number.isSafeInteger(2 ** 53), Number.EPSILON > 0, (25).toString().padStart(4, '0')].join()", "true,false,true,0025");
    check("bit operations", "[5 & 3, 5 | 3, 5 ^ 3, ~5, 1 << 31, -1 >>> 0, -8 >> 1].join()", "1,7,6,-6,-2147483648,4294967295,-4");
}

static void test_strings_json_regex(void) {
    check("JSON.stringify nested with unicode", "JSON.stringify({a: [1, 2, {b: 'çğıöşü'}], c: null, d: true, e: 1.5})",
          "{\"a\":[1,2,{\"b\":\"çğıöşü\"}],\"c\":null,\"d\":true,\"e\":1.5}");
    check("JSON round trip", "var o = {a: [1, 2, {b: 'çğıöşü İıŞş'}], n: -0.5, s: 'tab\\t\"q\"\\n', e: {}};"
          "JSON.stringify(JSON.parse(JSON.stringify(o))) === JSON.stringify(o)", "true");
    check("JSON.parse unicode escapes", "JSON.parse('\"\\\\u00e7\\\\u011f\"') + JSON.parse('\"\\\\ud83d\\\\ude00\"').length", "çğ2");
    check("JSON.stringify indent", "JSON.stringify({a: [1], b: {}}, null, 2)", "{\n  \"a\": [\n    1\n  ],\n  \"b\": {}\n}");
    check("JSON.parse reviver and errors", "var r = JSON.parse('[1,2]', (k, v) => typeof v === 'number' ? v * 2 : v).join();"
          "try { JSON.parse('{'); } catch (e) { r += ',' + e.name; } r", "2,4,SyntaxError");
    check("regex groups", "/(\\w+)@(\\w+)\\.com/.exec('mail alice@site.com now').slice(1).join()", "alice,site");
    check("regex replace with $", "'bob@example.com'.replace(/(\\w+)@(\\w+)\\.com/, '$2:$1')", "example:bob");
    check("regex replace with callback", "'a1b22c333'.replace(/\\d+/g, m => '<' + m.length + '>')", "a<1>b<2>c<3>");
    check("regex unicode classes", "[/\\p{L}+/u.exec('123 çğıöşü!')[0], /\\p{Lu}/u.test('Ç'), /\\p{Lu}/u.test('ç')].join()", "çğıöşü,true,false");
    check("regex named groups and lookbehind", "var m = /(?<y>\\d{4})-(?<m>\\d\\d)/.exec('on 2026-12'); m.groups.y + m.groups.m + /(?<=\\$)\\d+/.exec('cost $42')[0]", "20261242");
    check("regex flags", "['aBc'.match(/b/i).index, 'a\\nb'.match(/^b/m).index, [...'a1b2'.matchAll(/\\d/g)].length, /a.b/s.test('a\\nb')].join()", "1,2,2,true");
    check("string split and join with regex", "'a, b;c'.split(/[,;]\\s*/).join('|')", "a|b|c");
    check("string padStart/padEnd/repeat", "['5'.padStart(3, '0'), 'x'.padEnd(3, 'ab'), 'ab'.repeat(3)].join()", "005,xab,ababab");
    check("string case and trim", "[' x '.trim() + '|', 'çğ'.toUpperCase(), 'ÇĞ'.toLowerCase(), 'ǅ'.toLowerCase()].join()", "x|,ÇĞ,çğ,ǆ");
    check("string length counts UTF-16", "['çğıöşü'.length, '😀'.length, [...'😀'].length, '😀'.codePointAt(0)].join()", "6,2,1,128512");
    check("string at/slice/indexOf/replaceAll", "['abc'.at(-1), 'abcdef'.slice(-3, -1), 'hello'.indexOf('l'), 'Hello'.replaceAll('l', 'L')].join()", "c,de,2,HeLLo");
    check("localeCompare", "['a'.localeCompare('b') < 0, 'b'.localeCompare('a') > 0, 'a'.localeCompare('a')].join()", "true,true,0");
    check("normalize does not crash", "try { 'ç'.normalize('NFD').length + ',' + 'c\\u0327'.normalize('NFC').length; } catch (e) { 'unsupported'; }", "2,1");
    check("template literals and tagged templates", "var t = (s, ...v) => s.raw.join('_') + v.join(); `a${1 + 1}b` + t`x${1}y${2}z`", "a2bx_y_z1,2");
    check("string comparison and codes", "['a' < 'b', 'Z' < 'a', String.fromCharCode(231), 'ç'.charCodeAt(0)].join()", "true,true,ç,231");
    check("encodeURIComponent", "encodeURIComponent('ç ğ/?') + decodeURIComponent('%C3%A7')", "%C3%A7%20%C4%9F%2F%3Fç");
}

static void test_objects(void) {
    check("Date weekday of 2026-12-13", "new Date(2026, 11, 13).getDay()", "0");
    check("Date toISOString", "new Date(2026, 11, 13).toISOString()", "2026-12-13T00:00:00.000Z");
    check("Date epoch and UTC", "[new Date(0).toISOString(), Date.UTC(2000, 0, 1), new Date('2026-12-13T10:20:30Z').getTime() === Date.UTC(2026, 11, 13, 10, 20, 30)].join()", "1970-01-01T00:00:00.000Z,946684800000,true");
    check("Date arithmetic and leap years", "[new Date(2024, 1, 29).getDate(), new Date(2023, 1, 29).getMonth(), new Date(2026, 0, 31 + 1).getMonth()].join()", "29,2,1");
    check("Date.now is the RTC time", "Date.now() > 1.7e12 && Math.abs(new Date().getTime() - Date.now()) < 5000", "true");
    check("Date parsing and invalid", "[new Date('2026-12-13').getUTCDate(), isNaN(new Date('nonsense')), new Date(NaN).getTime()].join()", "13,true,NaN");
    check("Map", "var m = new Map([[1, 'a'], ['x', 2]]); m.set(NaN, 3); m.get(1) + m.get('x') + m.get(NaN) + m.size", "a233");
    check("Set", "[...new Set([1, 2, 2, 3, 1])].join() + new Set('hello').size", "1,2,34");
    check("WeakMap and WeakSet", "var k = {}, w = new WeakMap(), s = new WeakSet(); w.set(k, 5); s.add(k); w.get(k) + ',' + w.has({}) + ',' + s.has(k)", "5,false,true");
    check("classes and inheritance", "class A { constructor(x) { this.x = x; } get dbl() { return this.x * 2; } static make() { return new this(4); } toString() { return 'A' + this.x; } }"
          "class B extends A { constructor() { super(7); } toString() { return 'B' + super.toString(); } }"
          "var b = new B(); [b.dbl, b + '', b instanceof A, A.make().x, Object.getPrototypeOf(B) === A].join()", "14,BA7,true,4,true");
    check("private fields and static blocks", "class C { #p = 3; static n; static { C.n = 9; } get() { return this.#p; } static has(o) { return #p in o; } } new C().get() + ',' + C.n + ',' + C.has(new C()) + C.has({})", "3,9,truefalse");
    check("closures", "function counter() { var n = 0; return () => ++n; } var c = counter(), d = counter(); c(); c(); [c(), d()].join()", "3,1");
    check("generators", "function* g() { var x = yield 1; yield x * 2; yield* [3, 4]; return 5; } var it = g(); [it.next().value, it.next(10).value, ...[...it]].join()", "1,20,3,4");
    check("iterators and spread", "var o = {*[Symbol.iterator]() { yield 1; yield 2; }}; [...o, ...[3], ...'ab'].join()", "1,2,3,a,b");
    check("destructuring, defaults, rest", "var {a, b: {c = 5} = {}, ...rest} = {a: 1, x: 2, y: 3}; var [p, , q = 9, ...r] = [1, 2, undefined, 4, 5]; [a, c, Object.keys(rest), p, q, r].join('|')", "1|5|x,y|1|9|4,5");
    check("getters, setters, defineProperty", "var o = {_v: 1, get v() { return this._v; }, set v(x) { this._v = x * 2; }}; o.v = 5; Object.defineProperty(o, 'h', {value: 1, enumerable: false}); [o.v, Object.keys(o).join('/'), JSON.stringify(o)].join()", "10,_v/v,{\"_v\":10,\"v\":10}");
    check("optional chaining and nullish", "var o = {a: {b: null}}; [o?.a?.b?.c, o.x?.y, o.a.b ?? 'd', 0 ?? 1, 0 || 1].join()", ",,d,0,1");
    check("Symbol and well-known symbols", "var s = Symbol('t'); var o = {[s]: 1, [Symbol.toPrimitive]() { return 42; }}; [s.toString(), s.description, +o, `${o}`, Object.getOwnPropertySymbols(o).length].join()", "Symbol(t),t,42,42,2");
    check("Object helpers", "[Object.entries({a: 1, b: 2}).join(';'), JSON.stringify(Object.fromEntries([['x', 1]])), Object.freeze([1]).length, Object.isFrozen(Object.freeze({}))].join()", "a,1;b,2,{\"x\":1},1,true");
    check("labels, switch, comma, with-less control flow", "var s = ''; outer: for (var i = 0; i < 3; i++) { for (var j = 0; j < 3; j++) { if (j == 2) continue outer; if (i == 2) break outer; s += i + '' + j + ' '; } } s", "00 01 10 11 ");
    check("Proxy", "var log = []; var p = new Proxy({a: 1}, {get: (t, k) => k in t ? t[k] : 'v_' + String(k), has: (t, k) => k === 'z' || k in t, set(t, k, v) { log.push(k); t[k] = v; return true; }}); p.b = 2; [p.a, p.foo, 'z' in p, log.join()].join()", "1,v_foo,true,b");
    check("Reflect", "[Reflect.ownKeys({a: 1, [Symbol.iterator]: 2}).length, Reflect.has({a: 1}, 'a'), Reflect.apply(Math.max, null, [1, 5, 2]), Reflect.construct(Date, [0]).getTime(), Reflect.getPrototypeOf([]) === Array.prototype].join()", "2,true,5,0,true");
    check("Typed arrays", "var a = new Uint8Array([1, 2, 300]); var f = new Float64Array([1.5, 2.5]); var i = new Int16Array(a.buffer.slice(0, 2)); [a[2], f.reduce((x, y) => x + y), i.length, Uint8Array.from('123').join(''), new Uint8ClampedArray([300, -5])[0]].join()", "44,4,1,123,255");
    check("DataView and ArrayBuffer", "var dv = new DataView(new ArrayBuffer(8)); dv.setFloat64(0, Math.PI); [dv.getFloat64(0) === Math.PI, dv.getUint8(0), dv.getInt32(4, true), new ArrayBuffer(16).byteLength].join()", "true,64,405619796,16");
    check("typed array sort and subarray", "var t = new Int32Array([5, -1, 3]); t.sort(); [t.join(), t.subarray(1).length, new Float32Array([0.1])[0]].join()", "-1,3,5,2,0.10000000149011612");
    check("BigInt", "[(2n ** 100n).toString(), (BigInt(123456789) * 987654321n).toString(), (10n ** 30n / 7n).toString(), BigInt.asUintN(8, 257n), typeof 1n, -(2n ** 64n) % 1000n].join()",
          "1267650600228229401496703205376,121932631112635269,142857142857142857142857142857,1,bigint,-616");
    check("BigInt parsing and comparison", "[BigInt('0x' + 'f'.repeat(20)).toString(), 2n > 1, 1n == 1, 10n ** 20n > Number.MAX_SAFE_INTEGER].join()", "1208925819614629174706175,true,true,true");
}

static void test_arrays_functions(void) {
    check("Array sort with comparator", "[5, 1, 10, 2].sort((a, b) => a - b).join()", "1,2,5,10");
    check("Array default sort is lexicographic", "[5, 1, 10, 2].sort().join() + [undefined, 3, , 1].sort().length", "1,10,2,54");
    check("Array sort is stable", "var a = []; for (var i = 0; i < 200; i++) a.push({k: i % 5, i}); a.sort((x, y) => x.k - y.k); a.every((e, j) => j == 0 || a[j - 1].k < e.k || a[j - 1].i < e.i)", "true");
    check("Array map/filter/reduce", "[1, 2, 3, 4].map(x => x * x).filter(x => x > 1).reduce((a, b) => a + b, 0)", "29");
    check("Array methods", "[[1, [2, [3]]].flat(Infinity).join(), [3, 4].flatMap(x => [x, x]).join(), [1, 2, 3].includes(2), Array.from({length: 3}, (_, i) => i * 2).join(), [1, 2, 3].findLast(x => x < 3), [1, 2, 3, 4].at(-2)].join(';')", "1,2,3;3,3,4,4;true;0,2,4;2;3");
    check("Array splice/slice/reverse/indexOf", "var a = [1, 2, 3, 4, 5]; a.splice(1, 2, 'x'); [a.join(), a.slice(-2).join(), a.reverse().join(), a.indexOf(1)].join(';')", "1,x,4,5;4,5;5,4,x,1;3");
    check("Array holes and length", "var a = [1, , 3]; a.length = 5; [a.length, 1 in a, Object.keys(a).join()].join()", "5,false,0,2");
    check("large array", "var a = []; for (var i = 0; i < 100000; i++) a.push(i * 2); a.reduce((s, x) => s + x, 0)", "9999900000");
    check("arguments, apply, bind, call", "function f() { return [this.k, arguments.length, [].slice.call(arguments).join('')].join(); } [f.call({k: 1}, 2, 3), f.apply({k: 2}, [4]), f.bind({k: 3}, 5)(6)].join(';')", "1,2,23;2,1,4;3,2,56");
    check("default params and rest", "function f(a, b = a + 1, ...c) { return [a, b, c.length].join(); } f(1) + ';' + f(1, 5, 6, 7)", "1,2,0;1,5,2");
    check("recursion of moderate depth", "function f(n) { return n === 0 ? 0 : 1 + f(n - 1); } f(1000)", "1000");
    check("exceptions: try/catch/finally", "var log = []; try { try { throw new TypeError('boom'); } finally { log.push('f'); } } catch (e) { log.push(e.name + ':' + e.message); } log.join()", "f,TypeError:boom");
    check("finally overrides return", "(function () { try { return 1; } finally { return 2; } })()", "2");
    check("Error has a stack", "var e = new Error('x'); typeof e.stack === 'string' && e.stack.indexOf('at ') >= 0", "true");
    check("Error subclasses and cause", "class MyErr extends Error { constructor(m) { super(m, {cause: 'c'}); this.name = 'MyErr'; } } var e = new MyErr('hi'); [e instanceof Error, String(e), e.cause, Object.prototype.toString.call(e)].join()", "true,MyErr: hi,c,[object Error]");
    check("TypeError on null access", "try { null.x; } catch (e) { e instanceof TypeError && /null/.test(e.message) }", "true");
    check("ReferenceError", "try { undefinedVariable; } catch (e) { e.name }", "ReferenceError");
    check("deep recursion throws RangeError", "function f(n) { return f(n + 1) + 1; } try { f(0); 'no error'; } catch (e) { e instanceof RangeError ? 'RangeError' : String(e); }", "RangeError");
    check("deep recursion in native callbacks", "var d = 0; function g() { d++; [1].map(g); } try { g(); } catch (e) { e instanceof RangeError; }", "true");
    check("deeply nested JSON stringify", "var o = {}, p = o; for (var i = 0; i < 100000; i++) { p.n = {}; p = p.n; } try { JSON.stringify(o); 'ok'; } catch (e) { e instanceof RangeError ? 'RangeError' : String(e); }", "RangeError");
    check("regex backtracking limit does not crash", "var s = 'a'.repeat(30) + 'b'; /^(a+)+$/.test(s.slice(0, 22) + 'b'); true", "true");
    check("eval and Function constructor", "[eval('1 + 1'), new Function('a', 'b', 'return a * b')(6, 7), (0, eval)('typeof globalThis')].join()", "2,42,object");
    check("globalThis and strict mode", "(function () { 'use strict'; try { undeclared = 1; } catch (e) { return e.name; } })()", "ReferenceError");
    check("Intl-free toLocaleString does not crash", "typeof (1234.5).toLocaleString() + typeof new Date(0).toLocaleDateString()", "stringstring");
    check("structured data: Array.isArray, instanceof, typeof", "[typeof null, typeof (() => 1), Array.isArray([]), [] instanceof Object, typeof Symbol()].join()", "object,function,true,true,symbol");
    check("memory use survives allocation churn", "var keep = []; for (var i = 0; i < 20000; i++) { var s = 'item' + i; keep.push({s, n: [i, i + 1]}); if (keep.length > 100) keep.shift(); } keep.length + ',' + keep[0].s", "100,item19900");
    check("string building", "var s = ''; for (var i = 0; i < 20000; i++) s += 'ab'; s.length", "40000");
}

static void test_async(void) {
    check_async("async/await with promises", "globalThis.R = 'pending'; (async function () { var a = await Promise.resolve(20); var b = await new Promise(r => r(22)); R = a + b; })();", "42");
    check_async("Promise.all and then chains", "Promise.all([1, Promise.resolve(2), new Promise(r => r(3))]).then(v => v.join('+')).then(s => { R = s; });", "1+2+3");
    check_async("Promise rejection and catch", "Promise.reject(new Error('nope')).catch(e => { R = e.message; });", "nope");
    check_async("async errors and finally", "(async () => { try { await Promise.reject(new RangeError('r')); } catch (e) { R = e.name; } finally { R += '!'; } })();", "RangeError!");
    check_async("microtask ordering", "var log = []; Promise.resolve().then(() => log.push('p1')); (async () => { log.push('a'); await 0; log.push('b'); })(); log.push('sync'); Promise.resolve().then(() => 0).then(() => { R = log.join(); });", "a,sync,p1,b");
    check_async("async generators and for await", "(async () => { async function* g() { yield 1; yield await Promise.resolve(2); } var s = 0; for await (var x of g()) s += x; R = s; })();", "3");
    check_async("Promise.allSettled and race", "Promise.allSettled([Promise.resolve(1), Promise.reject(2)]).then(r => Promise.race([r.map(x => x.status).join()])).then(v => { R = v; });", "fulfilled,rejected");
    check_async("thenable and async return", "(async () => { var v = await {then(res) { res('t'); }}; R = v + await (async () => 'x')(); })();", "tx");
}

static void *run(void *unused) {
    (void)unused;
    printf("jstest: QuickJS " CONFIG_VERSION "\n");
    test_libc();

    rt = JS_NewRuntime();
    if (!rt) { puts("[FAIL] runtime"); return (void *)1; }
    JS_SetMemoryLimit(rt, 96UL * 1024 * 1024);
    JS_SetMaxStackSize(rt, STACK_SIZE - 512UL * 1024);
    ctx = JS_NewContext(rt);
    if (!ctx) { puts("[FAIL] context"); return (void *)1; }

    test_numbers();
    test_strings_json_regex();
    test_objects();
    test_arrays_functions();
    test_async();

    printf("jstest: %d checks, %d failed\n", total, failures);
    return (void *)(intptr_t)(failures ? 1 : 0);
}

int main(void) {
    void *stack = malloc(STACK_SIZE);
    if (!stack) { puts("[FAIL] no memory for the engine stack"); return 1; }
    return (int)(intptr_t)call_on_stack(stack, STACK_SIZE, run, NULL);
}
