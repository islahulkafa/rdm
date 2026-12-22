importScripts("filters.js");

const HOST_NAME = "com.rdm.host";
const STORAGE_KEY = "rdm_extension_settings";
const api = typeof browser !== "undefined" ? browser : chrome;
const Filters = globalThis.RdmFilters;

async function loadSettings() {
  try {
    if (!api.storage || !api.storage.local) {
      return Filters.normalizeSettings(null);
    }
    const stored = await api.storage.local.get(STORAGE_KEY);
    return Filters.normalizeSettings(stored[STORAGE_KEY]);
  } catch {
    return Filters.normalizeSettings(null);
  }
}

async function saveSettings(next) {
  const normalized = Filters.normalizeSettings(next);
  if (api.storage && api.storage.local) {
    await api.storage.local.set({ [STORAGE_KEY]: normalized });
  }
  await syncBadge(normalized.enabled);
  return normalized;
}

async function syncBadge(enabled) {
  try {
    const action = api.action || api.browserAction;
    if (!action) {
      return;
    }
    await action.setBadgeText({ text: enabled ? "" : "OFF" });
    if (!enabled && action.setBadgeBackgroundColor) {
      await action.setBadgeBackgroundColor({ color: "#666666" });
    }
  } catch {
    // Ignore badge API errors on older browsers.
  }
}

async function collectCookies(url) {
  try {
    if (!api.cookies || !api.cookies.getAll) {
      return "";
    }
    const list = await api.cookies.getAll({ url });
    if (!Array.isArray(list) || list.length === 0) {
      return "";
    }
    return list.map((c) => `${c.name}=${c.value}`).join("; ");
  } catch {
    return "";
  }
}

async function sendToRdm(payload) {
  return new Promise((resolve) => {
    try {
      api.runtime.sendNativeMessage(HOST_NAME, payload, (response) => {
        if (api.runtime.lastError) {
          resolve({ ok: false, error: api.runtime.lastError.message });
          return;
        }
        resolve(response || { ok: false, error: "empty reply" });
      });
    } catch (err) {
      resolve({ ok: false, error: String(err) });
    }
  });
}

function isHttpUrl(url) {
  return typeof url === "string" &&
    (url.startsWith("http://") || url.startsWith("https://"));
}

function scrapeLinksFromPage() {
  const urls = [];
  const push = (val) => {
    if (typeof val === "string" && (val.startsWith("http://") || val.startsWith("https://"))) {
      urls.push(val);
    }
  };
  for (const a of document.querySelectorAll("a[href]")) {
    push(a.href);
  }
  for (const el of document.querySelectorAll("video[src], audio[src], source[src]")) {
    push(el.src);
  }
  return Array.from(new Set(urls));
}

async function collectAndSendPageLinks(tab) {
  if (!tab || typeof tab.id !== "number" || !isHttpUrl(tab.url)) {
    return { ok: false, error: "Open an HTTP or HTTPS page first." };
  }
  if (!api.scripting || !api.scripting.executeScript) {
    return { ok: false, error: "Scripting permission unavailable." };
  }
  try {
    const results = await api.scripting.executeScript({
      target: { tabId: tab.id },
      func: scrapeLinksFromPage
    });
    const urls = results && results[0] && Array.isArray(results[0].result)
      ? results[0].result
      : [];
    if (urls.length === 0) {
      return { ok: false, error: "No HTTP/HTTPS links found on this page." };
    }
    const cookies = await collectCookies(tab.url);
    const batchText = Filters.formatEf2Batch(urls, tab.url, cookies);
    if (!batchText) {
      return { ok: false, error: "No valid links found on this page." };
    }
    const resp = await sendToRdm({ action: "batch", batch_text: batchText });
    if (!resp || !resp.ok) {
      return { ok: false, error: resp ? resp.error : "Failed to reach RDM." };
    }
    return { ok: true, count: urls.length };
  } catch (err) {
    return { ok: false, error: String(err) };
  }
}

function setupMenus() {
  if (!api.contextMenus) {
    return;
  }
  api.contextMenus.removeAll(() => {
    api.contextMenus.create({
      id: "rdm-download-link",
      title: "Download with Rapid Download Manager",
      contexts: ["link"]
    });
    api.contextMenus.create({
      id: "rdm-download-all",
      title: "Download all links with Rapid Download Manager",
      contexts: ["page"]
    });
  });
}

api.runtime.onInstalled.addListener(async () => {
  setupMenus();
  const s = await loadSettings();
  await syncBadge(s.enabled);
});

api.runtime.onStartup.addListener(async () => {
  const s = await loadSettings();
  await syncBadge(s.enabled);
});

if (api.contextMenus) {
  api.contextMenus.onClicked.addListener(async (info, tab) => {
    if (info.menuItemId === "rdm-download-all") {
      await collectAndSendPageLinks(tab);
      return;
    }
    if (info.menuItemId !== "rdm-download-link" || !isHttpUrl(info.linkUrl)) {
      return;
    }
    const cookies = await collectCookies(info.linkUrl);
    const resp = await sendToRdm({
      url: info.linkUrl,
      referer: info.pageUrl || "",
      cookies,
      auto_start: false
    });
    if (!resp || !resp.ok) {
      console.error("RDM native messaging error:", resp ? resp.error : "unknown");
    }
  });
}

if (api.downloads && api.downloads.onCreated) {
  api.downloads.onCreated.addListener(async (item) => {
    if (!item || item.byExtensionId || item.state !== "in_progress") {
      return;
    }
    const settings = await loadSettings();
    if (!Filters.shouldInterceptDownload(item, settings)) {
      return;
    }
    const targetUrl = item.finalUrl || item.url;
    try {
      await api.downloads.pause(item.id);
    } catch {
      // Ignore if download completed before pause ran.
    }
    const cookies = await collectCookies(targetUrl);
    const filename = item.filename ? item.filename.split(/[\\/]/).pop() : "";
    const resp = await sendToRdm({
      url: targetUrl,
      filename,
      referer: item.referrer || "",
      cookies,
      auto_start: false
    });
    if (resp && resp.ok) {
      try {
        await api.downloads.cancel(item.id);
        await api.downloads.erase({ id: item.id });
      } catch {
        // Ignore if download already finished or removed.
      }
    } else {
      console.error("RDM capture failed, resuming browser download:", resp ? resp.error : "unknown");
      try {
        await api.downloads.resume(item.id);
      } catch {
        // Ignore if download cannot be resumed.
      }
    }
  });
}

api.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
  if (!msg || typeof msg !== "object") {
    return false;
  }
  (async () => {
    if (msg.type === "getSettings") {
      sendResponse({ ok: true, settings: await loadSettings() });
    } else if (msg.type === "saveSettings") {
      sendResponse({ ok: true, settings: await saveSettings(msg.settings) });
    } else if (msg.type === "ping") {
      sendResponse(await sendToRdm({ action: "ping" }));
    } else if (msg.type === "openRdm") {
      sendResponse(await sendToRdm({ action: "show" }));
    } else if (msg.type === "collectPageLinks") {
      const tabs = await api.tabs.query({ active: true, currentWindow: true });
      sendResponse(await collectAndSendPageLinks(tabs[0]));
    } else {
      sendResponse({ ok: false, error: "Unknown message type" });
    }
  })();
  return true;
});
