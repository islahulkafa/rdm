const assert = require("node:assert/strict");
const { mkdtempSync, readFileSync, rmSync } = require("node:fs");
const { tmpdir } = require("node:os");
const { join, resolve } = require("node:path");
const { after, test } = require("node:test");
const vm = require("node:vm");
const Filters = require("../../extension/filters.js");

const manifest = require("../../extension/manifest.json");
const { background } = manifest;
const { packageFirefox } = require("../../scripts/package-firefox.cjs");
const firefoxDir = mkdtempSync(join(tmpdir(), "rdm-extension-test-"));
after(() => rmSync(firefoxDir, { recursive: true, force: true }));
packageFirefox(firefoxDir);
const firefoxManifest = JSON.parse(readFileSync(join(firefoxDir, "manifest.json"), "utf8"));

test("Firefox MV3 package uses event scripts and preserves the native host ID", () => {
  assert.equal(firefoxManifest.manifest_version, 3);
  assert.deepEqual(firefoxManifest.background, { scripts: ["filters.js", "background.js"] });
  assert.equal(firefoxManifest.browser_specific_settings.gecko.id, "rdm@rapid-download-manager.local");
  assert.deepEqual(firefoxManifest.permissions, manifest.permissions);
  for (const file of [firefoxManifest.action.default_popup, "popup.css", "popup.js",
    ...Object.values(firefoxManifest.icons)]) {
    assert.ok(readFileSync(join(firefoxDir, file)).length > 0);
  }
});

test("Chromium MV3 manifest uses only a service worker", () => {
  assert.equal(manifest.manifest_version, 3);
  assert.deepEqual(background, { service_worker: "background.js" });
});
const item = {
  id: 42, state: "in_progress", url: "https://example.org/file.txt",
  finalUrl: "https://cdn.example.org/get?id=7", referrer: "https://example.org/",
  filename: "folder.name/report.PDF", totalBytes: 1024
};
const settings = { extMode: "allow", extensions: ["pdf"], minSizeKib: 1 };

function worker({ firefox = false, ok = true } = {}) {
  const listeners = {};
  const calls = [];
  const messages = [];
  const event = (key) => ({ addListener(fn) { listeners[key] = fn; } });
  const api = {
    runtime: {
      onInstalled: event("install"), onStartup: event("startup"), onMessage: event("message"),
      sendNativeMessage(host, payload, callback) {
        messages.push(structuredClone(payload));
        if (firefox) {
          if (callback) throw new Error("Unexpected callback");
          return ok ? Promise.resolve({ ok }) : Promise.reject(new Error("Host missing"));
        }
        callback({ ok });
      }
    },
    storage: { local: { get: async () => ({ rdm_extension_settings: settings }) } },
    cookies: { getAll: async ({ url }) => url === item.finalUrl ? [{ name: "a", value: "1" }] : [] },
    contextMenus: {
      onClicked: event("click"),
      removeAll(callback) {
        if (firefox && arguments.length) throw new TypeError("Expected no arguments");
        const remove = done => setImmediate(() => {
          calls.push("removed");
          done();
        });
        if (firefox) return new Promise(remove);
        remove(callback);
      },
      create({ id }) { calls.push(id); }
    },
    downloads: {
      onCreated: event("created"),
      onDeterminingFilename: firefox ? undefined : event("determine"),
      pause: async id => calls.push(`pause ${id}`),
      resume: async id => calls.push(`resume ${id}`),
      cancel: async id => calls.push(`cancel ${id}`),
      erase: async ({ id }) => calls.push(`erase ${id}`)
    }
  };
  const context = vm.createContext({
    [firefox ? "browser" : "chrome"]: api, navigator: { userAgent: "Test Agent" }, URL
  });
  function runScript(filename) {
    const path = join(firefox ? firefoxDir : resolve(__dirname, "../../extension"), filename);
    vm.runInContext(readFileSync(path, "utf8"), context, { filename });
  }
  if (firefox) {
    for (const filename of firefoxManifest.background.scripts) runScript(filename);
    assert.equal(typeof listeners.created, "function");
  } else {
    context.importScripts = runScript;
    runScript(background.service_worker);
  }
  async function determine(download) {
    assert.equal(typeof listeners.determine, "function");
    assert.equal(listeners.determine(download, () => calls.push("suggest")), true);
    await new Promise(resolve => setImmediate(resolve));
  }
  return { listeners, calls, messages, determine };
}

test("filter uses the proposed basename before the URL", () => {
  for (const filename of ["report.pdf", "dir.x/report.PDF", "dir.x\\report.pdf"]) {
    assert.equal(Filters.shouldInterceptDownload({ ...item, filename }, settings), true);
    assert.equal(Filters.shouldInterceptDownload({ ...item, filename }, { ...settings, extMode: "block" }), false);
  }
  assert.equal(Filters.extractExtension("dir.x/", "https://example.org/file.pdf"), "pdf");
  assert.equal(Filters.extractExtension("dir.x/report", "https://example.org/file.pdf"), "");
});

test("Chromium captures once with response filename, final URL and browser headers", async () => {
  const { listeners, calls, messages, determine } = worker();
  assert.equal(listeners.created, undefined);
  await determine(item);
  assert.deepEqual(messages, [{
    url: item.finalUrl, filename: "report.PDF", referer: item.referrer,
    cookies: "a=1", user_agent: "Test Agent", auto_start: false
  }]);
  assert.deepEqual(calls, ["cancel 42", "erase 42", "suggest"]);
});

test("skips release the filename callback without contacting the host", async () => {
  for (const change of [{ byExtensionId: "other" }, { state: "complete" },
    { totalBytes: 1023 }, { filename: "report.txt" }, { finalUrl: "blob:example" }]) {
    const { determine, calls, messages } = worker();
    await determine({ ...item, ...change });
    assert.deepEqual(calls, ["suggest"]);
    assert.deepEqual(messages, []);
  }
});

test("Chromium releases a rejected capture without pausing", async () => {
  const { determine, calls, messages } = worker({ ok: false });
  await determine(item);
  assert.equal(messages.length, 1);
  assert.deepEqual(calls, ["suggest"]);
});

for (const ok of [true, false]) {
  test(`onCreated pauses and ${ok ? "removes accepted" : "resumes rejected"} downloads`, async () => {
    const { listeners, calls, messages } = worker({ firefox: true, ok });
    await listeners.created(item);
    assert.equal(messages[0].user_agent, "Test Agent");
    assert.deepEqual(calls, ok ? ["pause 42", "cancel 42", "erase 42"] : ["pause 42", "resume 42"]);
  });
}

for (const firefox of [true, false]) {
  test(`${firefox ? "Firefox" : "Chromium"} installs both menus after cleanup`, async () => {
    const { listeners, calls } = worker({ firefox });
    await listeners.install();
    assert.deepEqual(calls, ["removed", "rdm-download-link", "rdm-download-all"]);
  });
}

test("context menu forwards the user agent", async () => {
  const { listeners, messages } = worker();
  await listeners.click({ menuItemId: "rdm-download-link", linkUrl: item.finalUrl, pageUrl: item.referrer });
  assert.equal(messages[0].user_agent, "Test Agent");
});
