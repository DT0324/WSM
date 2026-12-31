import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import vm from "node:vm";

const ROOT = path.resolve(import.meta.dirname, "..");
const I18N_DIR = path.join(ROOT, "packaging", "i18n");
const I18N_JS = path.join(ROOT, "src", "wsm-manager", "i18n.js");
const SETUP_JS = path.join(ROOT, "src", "wsm-manager", "setup.js");
const APP_JS = path.join(ROOT, "src", "wsm-manager", "app.js");

const lf = (text) => text.replace(/\r\n/g, "\n");   // Git may check files out with CRLF

let passed = 0;
let failed = 0;
function test(name, fn) {
  try {
    fn();
    console.log(`PASS ${name}`);
    passed++;
  } catch (err) {
    console.error(`FAIL ${name}`);
    console.error(err && err.stack ? err.stack : err);
    failed++;
  }
}

// Minimal DOM harness matching the browser APIs used by packaging/i18n/engine.js.
function createI18nHarness(initialLocale = "en") {
  const Node = { ELEMENT_NODE: 1, TEXT_NODE: 3 };
  const NodeFilter = { SHOW_TEXT: 4 };
  const observers = [];

  class BaseNode {
    constructor(nodeType) {
      this.nodeType = nodeType;
      this.parentElement = null;
      this.childNodes = [];
    }
  }

  class TextNode extends BaseNode {
    constructor(value) {
      super(Node.TEXT_NODE);
      this._value = String(value);
    }
    get nodeValue() { return this._value; }
    set nodeValue(v) {
      const next = String(v);
      if (this._value === next) return;
      this._value = next;
      notify({ type: "characterData", target: this, addedNodes: [] });
    }
  }

  class Element extends BaseNode {
    constructor(tagName, attrs = {}) {
      super(Node.ELEMENT_NODE);
      this.tagName = tagName.toUpperCase();
      this.attrs = new Map(Object.entries(attrs));
      this.options = [];
      this.value = "";
    }
    get classList() {
      const cls = (this.attrs.get("class") || "").split(/\s+/).filter(Boolean);
      return new Set(cls);
    }
    hasAttribute(k) { return this.attrs.has(k); }
    getAttribute(k) { return this.attrs.has(k) ? this.attrs.get(k) : null; }
    setAttribute(k, v) { this.attrs.set(k, String(v)); }
    appendChild(child) {
      child.parentElement = this;
      this.childNodes.push(child);
      notify({ type: "childList", target: this, addedNodes: [child] });
      return child;
    }
    set textContent(v) {
      this.childNodes = [];
      if (v !== "") this.appendChild(new TextNode(v));
    }
    get textContent() {
      return this.childNodes.map((c) => (c.nodeType === Node.TEXT_NODE ? c.nodeValue : c.textContent)).join("");
    }
    add(option) { this.options.push(option); }
    matches(selector) {
      if (selector === ".i18n-language") return this.classList.has("i18n-language");
      if (selector === "select.i18n-language") return this.tagName === "SELECT" && this.classList.has("i18n-language");
      if (selector === "script") return this.tagName === "SCRIPT";
      if (selector === "style") return this.tagName === "STYLE";
      return false;
    }
    closest(selectorList) {
      const selectors = selectorList.split(",").map((s) => s.trim());
      let cur = this;
      while (cur) {
        if (selectors.some((s) => cur.matches(s))) return cur;
        cur = cur.parentElement;
      }
      return null;
    }
    querySelectorAll(selector) {
      const out = [];
      const visit = (el) => {
        for (const child of el.childNodes) {
          if (child.nodeType !== Node.ELEMENT_NODE) continue;
          if (selector === "*" || child.matches(selector)) out.push(child);
          visit(child);
        }
      };
      visit(this);
      return out;
    }
  }

  let delivering = false;
  function notify(record) {
    if (delivering) return;
    delivering = true;
    try {
      for (const obs of observers) obs.cb([record]);
    } finally {
      delivering = false;
    }
  }

  class MutationObserver {
    constructor(cb) { this.cb = cb; }
    observe() { observers.push(this); }
  }

  class Option {
    constructor(text, value) { this.text = text; this.value = value; }
  }

  const documentElement = new Element("html");
  const body = new Element("body");
  documentElement.appendChild(body);
  const picker = new Element("select", { class: "i18n-language" });
  body.appendChild(picker);

  const listeners = new Map();
  const document = {
    documentElement,
    body,
    querySelectorAll: (sel) => documentElement.querySelectorAll(sel),
    createTreeWalker(root, whatToShow) {
      const nodes = [];
      const collect = (node) => {
        for (const child of node.childNodes) {
          if (child.nodeType === Node.TEXT_NODE && (whatToShow & NodeFilter.SHOW_TEXT)) nodes.push(child);
          else if (child.nodeType === Node.ELEMENT_NODE) collect(child);
        }
      };
      collect(root);
      let idx = 0;
      return { nextNode: () => (idx < nodes.length ? nodes[idx++] : null) };
    },
    addEventListener(type, fn) {
      if (!listeners.has(type)) listeners.set(type, []);
      listeners.get(type).push(fn);
    },
  };

  const storage = new Map();
  if (initialLocale) storage.set("wsm.locale", initialLocale);
  const localStorage = {
    getItem: (k) => (storage.has(k) ? storage.get(k) : null),
    setItem: (k, v) => storage.set(k, String(v)),
  };

  const sandbox = {
    window: {},
    document,
    Node,
    Element,
    NodeFilter,
    MutationObserver,
    Option,
    localStorage,
    navigator: { languages: [initialLocale], language: initialLocale },
  };
  sandbox.window = sandbox;

  const src = fs.readFileSync(I18N_JS, "utf8");
  vm.runInNewContext(src, sandbox, { filename: "src/wsm-manager/i18n.js" });

  function setLocale(code) {
    picker.value = code;
    for (const fn of listeners.get("change") || []) fn({ target: picker });
  }

  return {
    window: sandbox.window,
    document,
    body,
    picker,
    Element,
    TextNode,
    setLocale,
    locales: picker.options.map((o) => o.value),
  };
}

// Parse the actual <p class="fine">...</p> license notice from setup.js into real DOM nodes.
function buildSetupLicenseParagraph(harness) {
  const setupSrc = lf(fs.readFileSync(SETUP_JS, "utf8"));
  const match = setupSrc.match(/<p class="fine">(By selecting Install[\s\S]*?)<\/p>/);
  assert.ok(match, "Expected license <p class=\"fine\"> in src/wsm-manager/setup.js");
  const inner = match[1];
  const anchorMatch = inner.match(/^([\s\S]*?)<a\b[^>]*>([\s\S]*?)<\/a>([\s\S]*)$/);
  assert.ok(anchorMatch, "Expected <a> license link inside setup.js <p class=\"fine\">");

  const [, beforeLink, linkText, afterLink] = anchorMatch;
  assert.ok(
    afterLink.startsWith("."),
    `Expected DOM text node after </a> to start with '.', got ${JSON.stringify(afterLink)}`
  );

  const p = new harness.Element("p", { class: "fine" });
  const textBefore = new harness.TextNode(beforeLink);
  const a = new harness.Element("a");
  const textLink = new harness.TextNode(linkText);
  const textAfter = new harness.TextNode(afterLink);
  a.appendChild(textLink);
  p.appendChild(textBefore);
  p.appendChild(a);
  p.appendChild(textAfter);
  return { p, textBefore, textLink, textAfter, rawBefore: beforeLink, rawLink: linkText, rawAfter: afterLink };
}

test("i18n keys, patterns, language files, and generated i18n.js are consistent", () => {
  const keys = JSON.parse(fs.readFileSync(path.join(I18N_DIR, "keys.json"), "utf8"));
  const zh = JSON.parse(fs.readFileSync(path.join(I18N_DIR, "zh.json"), "utf8"));
  assert.equal(new Set(keys).size, keys.length, "keys.json has the same string twice");
  assert.equal(zh.zhd.length, zh.pats.length, "zh.json pats and zhd lengths must match");

  for (const key of keys) {
    assert.ok(Object.prototype.hasOwnProperty.call(zh.zh, key), `zh.json missing key: ${key}`);
    assert.ok(zh.zh[key].length > 0, `zh.json empty translation for key: ${key}`);
  }
  for (let i = 0; i < zh.pats.length; i++) {
    assert.doesNotThrow(() => new RegExp(zh.pats[i]), `Invalid RegExp at pats[${i}]`);
    assert.ok(zh.zhd[i].includes("$1"), `zh.json zhd[${i}] missing $1`);
  }

  const txtFiles = fs.readdirSync(I18N_DIR).filter((f) => f.endsWith(".txt")).sort();
  assert.equal(txtFiles.length, 11, "Expected 11 .txt language files");
  for (const file of txtFiles) {
    const lines = fs.readFileSync(path.join(I18N_DIR, file), "utf8").split(/\r?\n/).filter(Boolean);
    const t = new Map();
    const d = new Map();
    for (const line of lines) {
      const idx = line.indexOf("|");
      assert.notEqual(idx, -1, `${file}: malformed line ${line}`);
      const id = line.slice(0, idx);
      const text = line.slice(idx + 1);
      if (id.startsWith("d")) d.set(Number(id.slice(1)), text);
      else t.set(Number(id), text);
    }
    for (let i = 0; i < 187; i++) assert.ok(t.has(i), `${file}: missing base key ${i}`);
    const hardDisk = zh.pats.findIndex((p) => p.startsWith("^Mac apps are on a hard disk"));
    for (const i of [...Array(13).keys(), hardDisk]) {
      assert.ok(d.has(i), `${file}: missing dynamic pattern d${i}`);
      assert.ok(d.get(i).includes("$1"), `${file}: d${i} missing $1`);
    }
  }

  const tmpOut = path.join(os.tmpdir(), `wsm-i18n-test-${process.pid}.js`);
  try {
    const python = process.platform === "win32" ? "python" : "python3";
    execFileSync(python, [path.join(I18N_DIR, "gen.py"), tmpOut], { cwd: ROOT, stdio: "pipe" });
    assert.equal(
      lf(fs.readFileSync(tmpOut, "utf8")),
      lf(fs.readFileSync(I18N_JS, "utf8")),
      "src/wsm-manager/i18n.js is out of sync with packaging/i18n/gen.py"
    );
  } finally {
    fs.rmSync(tmpOut, { force: true });
  }
});

test("setup review license sentence after </a>. translates in all languages and restores English", () => {
  const harness = createI18nHarness("en");
  const { p, textBefore, textLink, textAfter, rawBefore, rawLink, rawAfter } = buildSetupLicenseParagraph(harness);
  harness.body.appendChild(p);

  const nonEnglish = harness.locales.filter((c) => c !== "en");
  assert.equal(nonEnglish.length, 12, "Expected 12 non-English locales");

  const leadingPunctMatch = rawAfter.match(/^(\.\s+)/);
  assert.ok(leadingPunctMatch, "Expected leading period and whitespace before second sentence");
  const leadingPunct = leadingPunctMatch[1];

  for (const loc of nonEnglish) {
    harness.setLocale(loc);
    assert.notEqual(textBefore.nodeValue, rawBefore, `${loc}: prefix before link stayed English`);
    assert.notEqual(textLink.nodeValue, rawLink, `${loc}: link text stayed English`);
    assert.notEqual(textAfter.nodeValue, rawAfter, `${loc}: sentence after </a>. stayed English`);
    assert.ok(
      textAfter.nodeValue.startsWith(leadingPunct),
      `${loc}: expected leading ${JSON.stringify(leadingPunct)} to be preserved, got ${JSON.stringify(textAfter.nodeValue)}`
    );
    assert.ok(
      !textAfter.nodeValue.includes("WSM downloads macOS directly from Apple"),
      `${loc}: English sentence leaked into ${JSON.stringify(textAfter.nodeValue)}`
    );
  }

  harness.setLocale("zh-CN");
  assert.equal(textBefore.nodeValue, "选择“安装”即表示你同意 Apple 的\n        ");
  assert.equal(textLink.nodeValue, "macOS 软件许可协议");
  assert.equal(textAfter.nodeValue, `${leadingPunct}WSM 直接从 Apple 下载 macOS，不会重新分发。`);

  // Switching back to English restores every original text node verbatim.
  harness.setLocale("en");
  assert.equal(textBefore.nodeValue, rawBefore);
  assert.equal(textLink.nodeValue, rawLink);
  assert.equal(textAfter.nodeValue, rawAfter);
});

test("leading punctuation matching does not mangle extensions, standalone punctuation, or unknown text", () => {
  const harness = createI18nHarness("zh-CN");
  const T = harness.window.wsmTranslate;
  assert.equal(T(".dmg, .pkg, .zip or .app"), ".dmg, .pkg, .zip or .app");
  assert.equal(T("."), ".");
  assert.equal(T(". "), ". ");
  assert.equal(T(", "), ", ");
  assert.equal(T(". Unmatched English sentence."), ". Unmatched English sentence.");
  assert.equal(
    T(". WSM downloads macOS directly from Apple and never redistributes it."),
    ". WSM 直接从 Apple 下载 macOS，不会重新分发。"
  );
});

test("checkStorage() hard disk toast single text node translates in all languages for varying drives", () => {
  const appSrc = fs.readFileSync(APP_JS, "utf8");
  assert.ok(
    appSrc.includes("toast(`Mac apps are on a hard disk (${s.drive}), so they'll start slowly. An SSD makes them start in seconds.`);"),
    "Expected checkStorage() hard disk toast string in src/wsm-manager/app.js"
  );

  const harness = createI18nHarness("zh-CN");
  const toastEl = new harness.Element("div", { id: "toast" });
  harness.body.appendChild(toastEl);

  // Simulate checkStorage() calling toast(...) which assigns a single text node via textContent.
  for (const drive of ["C:", "D:", "E:", "Z:"]) {
    const english = `Mac apps are on a hard disk (${drive}), so they'll start slowly. An SSD makes them start in seconds.`;
    toastEl.textContent = english;
    assert.equal(
      toastEl.textContent,
      `Mac 应用位于机械硬盘（${drive}），启动速度会比较慢。使用 SSD 可以在几秒内启动。`
    );
  }

  // Verify all 12 non-English locales translate the single text node and preserve the drive letter.
  const englishD = "Mac apps are on a hard disk (D:), so they'll start slowly. An SSD makes them start in seconds.";
  toastEl.textContent = englishD;
  for (const loc of harness.locales.filter((c) => c !== "en")) {
    harness.setLocale(loc);
    assert.notEqual(toastEl.textContent, englishD, `${loc}: hard disk toast stayed English`);
    assert.ok(toastEl.textContent.includes("D:"), `${loc}: drive letter D: missing in ${JSON.stringify(toastEl.textContent)}`);
    assert.ok(
      !toastEl.textContent.includes("Mac apps are on a hard disk"),
      `${loc}: English text leaked into ${JSON.stringify(toastEl.textContent)}`
    );
  }

  // Switching back to English restores the exact English notice.
  harness.setLocale("en");
  assert.equal(toastEl.textContent, englishD);
});

console.log(`\nSummary: ${passed} passed, ${failed} failed`);
if (failed > 0) process.exit(1);
