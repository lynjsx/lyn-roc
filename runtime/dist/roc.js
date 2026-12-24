/*! lyn-roc | MIT | What Roc in markup and in handlers means in the browser, for code made by src/lyn_component.c.
 * platform/Val.roc and platform/Lyn.roc do the same on the server: change both. tests/test_same.mjs compares them. */
(function (g) {
  "use strict";
  var MARK = "\u0001html";
  function php() { return g.__pe && g.__pe.php; }
  function nul(v) { return v === undefined || v === null; }
  function isMap(v) { return v !== null && typeof v === "object" && !Array.isArray(v) && !isMark(v) && !(v instanceof Date) && !(typeof Node !== "undefined" && v instanceof Node); }
  function isMark(v) { return v !== null && typeof v === "object" && typeof v[MARK] === "string"; }
  function keys(o) { var p = php(); return p && p.ownKeys ? p.ownKeys(o) : Object.keys(o); }
  /* in a map keys keep their order, also 2 before 1 */
  function rec(pairs) {
    var p = php(), l = [], at_ = Object.create(null);
    function put(k, v) { if (k in at_) l[at_[k]][1] = v; else { at_[k] = l.length; l.push([k, v]); } }
    pairs.forEach(function (x) {
      if (x[0] === null) { if (isMap(x[1])) keys(x[1]).forEach(function (k) { put(k, x[1][k]); }); } else put(x[0], x[1]);
    });
    return p && p.object ? p.object(l) : Object.fromEntries(l);
  }

  function num(v) { /* Val.as_number: what counts as a number, else 0 */
    if (typeof v === "number") return v;
    if (typeof v === "boolean") return v ? 1 : 0;
    if (typeof v === "string") { var n = read(v); return n === null ? 0 : n; }
    return 0;
  }
  function read(s) { /* Val.read_number */
    s = s.trim();
    return /^[+-]?(\d+(\.\d*)?|\.\d+)([eE][+-]?\d+)?$/.test(s) ? Number(s) : null;
  }
  function text(v) {
    if (nul(v)) return "";
    if (typeof v === "string") return v;
    if (typeof v === "boolean") return v ? "true" : "false";
    if (typeof v === "number") return v === 0 ? "0" : String(v);
    if (isMark(v)) return v[MARK];
    return json(v);
  }
  function json(v) {
    if (nul(v) || (typeof v === "number" && !isFinite(v))) return "null";
    if (typeof v === "number") return v === 0 ? "0" : String(v);
    if (typeof v !== "object") return JSON.stringify(v);
    if (Array.isArray(v)) return "[" + v.map(json).join(",") + "]";
    return "{" + keys(v).map(function (k) { return JSON.stringify(k) + ":" + json(v[k]); }).join(",") + "}";
  }
  function yes(v) {
    if (nul(v) || v === false || v === 0 || v !== v || v === "") return false;
    if (Array.isArray(v)) return v.length > 0;
    if (isMark(v)) return v[MARK] !== "";
    return isMap(v) ? keys(v).length > 0 : true;
  }
  function eq(a, b) {
    if (nul(a) || nul(b)) return nul(a) && nul(b);
    if (typeof a !== typeof b) return false;
    if (typeof a !== "object") return a === b;
    if (Array.isArray(a)) return Array.isArray(b) && a.length === b.length && a.every(function (x, i) { return eq(x, b[i]); });
    if (Array.isArray(b)) return false;
    if (isMark(a) || isMark(b)) return isMark(a) && isMark(b) && a[MARK] === b[MARK];
    var k = keys(a);
    return k.length === keys(b).length && k.every(function (x) { return Object.prototype.hasOwnProperty.call(b, x) && eq(a[x], b[x]); });
  }
  function bytes(s) { return new TextEncoder().encode(s); }
  function order(a, b) { /* texts by their bytes, everything else as numbers */
    if (typeof a === "string" && typeof b === "string") {
      var x = bytes(a), y = bytes(b);
      for (var i = 0; i < x.length && i < y.length; i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1;
      return x.length === y.length ? 0 : x.length < y.length ? -1 : 1;
    }
    var m = num(a), n = num(b);
    return m < n ? -1 : m > n ? 1 : 0;
  }
  function items(v) { return Array.isArray(v) ? v : []; }
  function entries(v) { return isMap(v) ? keys(v).map(function (k) { return [k, v[k]]; }) : []; }
  function get(v, k) {
    if (Array.isArray(v)) return /^(0|[1-9]\d*)$/.test(k) ? at(v, Number(k)) : null;
    if (v && typeof v === "object" && !isMap(v)) return typeof v.get === "function" ? v.get(k) : v[k];
    if (typeof FormData !== "undefined" && v instanceof FormData) return v.get(k);
    return isMap(v) && Object.prototype.hasOwnProperty.call(v, k) && v[k] !== undefined ? v[k] : null;
  }
  function at(v, i) { return Array.isArray(v) && typeof i === "number" && i >= 0 && i < v.length && v[i] !== undefined ? v[i] : null; }
  function set(v, k, x) {
    if (!nul(v) && !isMap(v)) throw new Error(Array.isArray(v) ? "A list has no keys, so \"" + k + "\" can't be set in it. Its places are changed with map" : "\"" + k + "\" can't be set in a value that is no map");
    var out = entries(v), hit = false;
    out = out.map(function (e) { if (e[0] === k) { hit = true; return [k, x]; } return e; });
    if (!hit) out.push([k, x]);
    return rec(out);
  }
  function len(v) { return typeof v === "string" ? bytes(v).length : Array.isArray(v) ? v.length : isMap(v) ? keys(v).length : 0; }
  function upTo(v, d) { return v === undefined ? d : v; }
  function toInt(v, d) { /* Val.to_i64 */
    if (typeof v === "number") return isFinite(v) ? Math.trunc(v) || 0 : upTo(d, 0);
    if (typeof v === "boolean") return v ? 1 : 0;
    if (typeof v === "string") { var n = read(v); return n === null ? upTo(d, 0) : Math.trunc(n) || 0; }
    return upTo(d, 0);
  }
  function toNum(v, d) {
    if (typeof v === "number") return v;
    if (typeof v === "boolean") return v ? 1 : 0;
    if (typeof v === "string") { var n = read(v); return n === null ? upTo(d, 0) : n; }
    return upTo(d, 0);
  }
  function trim(v) { return text(v).replace(/^[\s\u0000-\u0020]+|[\s\u0000-\u0020]+$/g, ""); }
  function lower(v) { return text(v).replace(/[A-Z]/g, function (c) { return c.toLowerCase(); }); }
  function upper(v) { return text(v).replace(/[a-z]/g, function (c) { return c.toUpperCase(); }); }
  function commas(s) { return s.replace(/\B(?=(\d{3})+$)/g, ","); }
  function plus(a, b) { return typeof a === "string" || typeof b === "string" ? text(a) + text(b) : num(a) + num(b); }
  function append(l, x) {
    if (!nul(l) && !Array.isArray(l)) throw new Error(isMap(l) ? "Nothing can be appended to a map. Set a key: set(\"name\", value)" : "Something can be appended to a list only");
    return items(l).concat([x]);
  }
  function sortBy(v, f) { return items(v).map(function (x) { return [f(x), x]; }).sort(function (a, b) { return order(a[0], b[0]); }).map(function (p) { return p[1]; }); }
  function pick(v, d, f) { return nul(v) ? d : f(v); }

  function show(v) { /* between tags; markup of a function stands in an element of its own */
    if (nul(v) || typeof v === "boolean") return "";
    if (isMark(v)) return g.__pe.h("lyn-html", { style: "display:contents", html: v[MARK] });
    if (Array.isArray(v)) return v.map(show);
    if (typeof v === "object" && !isMap(v)) return v;
    return isMap(v) ? "" : text(v);
  }

  /* A component in a part that the browser draws: the server made its HTML. From the server it comes ready; when it
   * comes back, its parts get ids of their own and start with the state they had at first. */
  var parts = 0;
  function part(v) {
    return g.__pe.h("lyn-part", { style: "display:contents", html: v[MARK], onMount: function (s, p, el) {
      if (!el.hasAttribute("data-pe-html")) return;
      el.removeAttribute("data-pe-html");
      el.querySelectorAll("[data-pe-id],script[data-pe-state]").forEach(function (x) {
        if (x.closest("[data-pe-html]")) return;
        ["data-pe-id", "data-pe-state"].forEach(function (a) { if (x.hasAttribute(a)) x.setAttribute(a, x.getAttribute(a) + "." + (parts + 1)); });
      });
      parts++;
    } });
  }

  var L = {
    null_val: function () { return null; },
    str: function (v) { return v; }, int: function (v) { return v; }, num: function (v) { return v; }, bool: function (v) { return v; },
    arr: function (v) { return v; }, obj: function (l) { return rec(items(l)); }, from: function (v) { return v; },
    is_null: nul, truthy: yes,
    as_str: text,
    as_int: toInt, as_num: toNum,
    as_bool: function (v, d) { return nul(v) ? d : typeof v === "boolean" ? v : yes(v); },
    get: get,
    get_str: function (v, k, d) { return pick(get(v, k), d, text); },
    get_int: function (v, k, d) { return pick(get(v, k), d, function (x) { return toInt(x, d); }); },
    get_num: function (v, k, d) { return pick(get(v, k), d, function (x) { return toNum(x, d); }); },
    get_bool: function (v, k, d) { return pick(get(v, k), d, function (x) { return typeof x === "boolean" ? x : yes(x); }); },
    has_key: function (v, k) { return isMap(v) && Object.prototype.hasOwnProperty.call(v, k); },
    items: items, entries: entries, len: len, at: at, set: set, push: append, sort_by: sortBy, to_json: json,
    merge: function (a, b) { return entries(b).reduce(function (m, e) { return set(m, e[0], e[1]); }, a); },
    coalesce: function (a, b) { return nul(a) || a === "" ? b : a; },
    classes: function (l) { return items(l).filter(function (s) { return s !== ""; }).join(" "); },
    thousands: function (n) { return (n < 0 ? "-" : "") + commas(String(Math.abs(n))); },
    format_money: function (c) { var a = Math.abs(c), r = a % 100; return (c < 0 ? "-" : "") + commas(String(Math.floor(a / 100))) + "." + (r < 10 ? "0" : "") + r; }
  };

  g.__lc = {
    L: L, x: show, part: part, yes: yes, rec: rec,
    a: function (v) { return nul(v) || v === false ? null : v === true ? true : text(v); }, /* in an attribute */
    from: function (v) { return v; }, str: text, int: toInt, num: toNum, push: append,
    remove_at: function (l, i) { return items(l).filter(function (_, k) { return k !== i; }); },
    without: function (l, x) { return items(l).filter(function (o) { return !eq(o, x); }); },

    is_null: nul, truthy: yes, not: function (v) { return !yes(v); }, to_str: text, to_i64: toInt, to_f64: toNum,
    to_bool: function (v, d) { return L.as_bool(v, d); },
    to_json: json, is_eq: eq,
    is_lt: function (a, b) { return order(a, b) < 0; }, is_gt: function (a, b) { return order(a, b) > 0; },
    is_lte: function (a, b) { return order(a, b) <= 0; }, is_gte: function (a, b) { return order(a, b) >= 0; },
    plus: plus, minus: function (a, b) { return num(a) - num(b); }, times: function (a, b) { return num(a) * num(b) || 0; },
    div_by: function (a, b) { var d = num(b); return d === 0 ? null : num(a) / d || 0; },
    div_trunc_by: function (a, b) { var d = num(b); return d === 0 ? null : Math.trunc(num(a) / d) || 0; },
    rem_by: function (a, b) { var d = num(b); return d === 0 ? null : num(a) % d || 0; },
    negate: function (a) { return 0 - num(a); }, abs: function (a) { return Math.abs(num(a)); },
    get: get, at: at, set: set, has_key: L.has_key, items: items, entries: entries, len: len, is_empty: function (v) { return !yes(v); },
    first: function (v) { return at(items(v), 0); }, last: function (v) { return at(items(v), items(v).length - 1); },
    append: append,
    concat: function (a, b) { return Array.isArray(a) && Array.isArray(b) ? a.concat(b) : text(a) + text(b); },
    map: function (v, f) { return items(v).map(function (x) { return f(x); }); },
    map_with_index: function (v, f) { return items(v).map(function (x, i) { return f(x, i); }); },
    keep_if: function (v, f) { return items(v).filter(function (x) { return yes(f(x)); }); },
    drop_if: function (v, f) { return items(v).filter(function (x) { return !yes(f(x)); }); },
    count_if: function (v, f) { return items(v).filter(function (x) { return yes(f(x)); }).length; },
    sort_by: sortBy,
    any: function (v, f) { return items(v).some(function (x) { return yes(f(x)); }); },
    all: function (v, f) { return items(v).every(function (x) { return yes(f(x)); }); },
    contains: function (v, x) { return Array.isArray(v) ? v.some(function (o) { return eq(o, x); }) : text(v).indexOf(text(x)) >= 0; },
    starts_with: function (v, s) { return text(v).startsWith(s); }, ends_with: function (v, s) { return text(v).endsWith(s); },
    trim: trim, with_ascii_lowercased: lower, with_ascii_uppercased: upper,
    join_with: function (l, s) { return items(l).map(text).join(s); },

    page: {
      navigate: function (u, o) { return g.__lyn.navigate(text(u), isMap(o) ? o : undefined); }, /* { reload: True, replace: True } */
      reload: function () { g.location.reload(); },
      confirm: function (s) { return g.confirm(text(s)); },
      alert: function (s) { g.alert(text(s)); return null; },
      prompt: function (s, d) { return g.prompt(text(s), d === undefined ? "" : text(d)); },
      after: function (ms, f) { return g.setTimeout(f, ms); }
    }
  };
})(typeof window !== "undefined" ? window : globalThis);
