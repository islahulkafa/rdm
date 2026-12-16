const HOST_NAME = "com.rdm.host";
const api = typeof browser !== "undefined" ? browser : chrome;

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

api.runtime.onInstalled.addListener(() => {
  if (api.contextMenus) {
    api.contextMenus.removeAll(() => {
      api.contextMenus.create({
        id: "rdm-download-link",
        title: "Download with Rapid Download Manager",
        contexts: ["link"]
      });
    });
  }
});

if (api.contextMenus) {
  api.contextMenus.onClicked.addListener(async (info) => {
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
    const targetUrl = item.finalUrl || item.url;
    if (!isHttpUrl(targetUrl)) {
      return;
    }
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
