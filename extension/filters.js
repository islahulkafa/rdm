(function (root) {
  "use strict";

  const DEFAULT_SETTINGS = {
    enabled: true,
    minSizeKib: 0,
    extMode: "all",
    extensions: [
      "zip", "rar", "7z", "tar", "gz", "xz", "iso",
      "exe", "msi", "mp4", "mkv", "mp3", "flac", "pdf"
    ],
    bypassedHosts: []
  };

  function normalizeHost(rawUrl) {
    if (typeof rawUrl !== "string" || !rawUrl) {
      return "";
    }
    try {
      const u = new URL(rawUrl);
      if (u.protocol !== "http:" && u.protocol !== "https:") {
        return "";
      }
      return u.hostname.toLowerCase();
    } catch {
      return "";
    }
  }

  function extractExtension(filename, url) {
    let name = typeof filename === "string" ? filename.trim() : "";
    if (!name && typeof url === "string" && url) {
      try {
        const u = new URL(url);
        const seg = u.pathname.split("/").pop() || "";
        name = seg;
      } catch {
        name = "";
      }
    }
    const base = name.split(/[\\/]/).pop() || "";
    const dot = base.lastIndexOf(".");
    if (dot <= 0 || dot + 1 >= base.length) {
      return "";
    }
    return base.slice(dot + 1).toLowerCase();
  }

  function normalizeList(items) {
    if (!Array.isArray(items)) {
      return [];
    }
    const seen = new Set();
    const out = [];
    for (const raw of items) {
      const clean = String(raw).trim().replace(/^\.+/, "").toLowerCase();
      if (clean && !seen.has(clean)) {
        seen.add(clean);
        out.push(clean);
      }
    }
    return out;
  }

  function normalizeSettings(raw) {
    const s = raw && typeof raw === "object" ? raw : {};
    const minKib = Number(s.minSizeKib);
    const mode = s.extMode === "allow" || s.extMode === "block" ? s.extMode : "all";
    return {
      enabled: s.enabled !== false,
      minSizeKib: Number.isFinite(minKib) && minKib > 0 ? Math.floor(minKib) : 0,
      extMode: mode,
      extensions: Array.isArray(s.extensions)
        ? normalizeList(s.extensions)
        : DEFAULT_SETTINGS.extensions.slice(),
      bypassedHosts: Array.isArray(s.bypassedHosts)
        ? normalizeList(s.bypassedHosts)
        : []
    };
  }

  function shouldInterceptDownload(item, rawSettings) {
    const settings = normalizeSettings(rawSettings);
    if (!settings.enabled || !item) {
      return false;
    }
    const targetUrl = item.finalUrl || item.url || "";
    const host = normalizeHost(targetUrl);
    if (!host) {
      return false;
    }
    for (const bypassed of settings.bypassedHosts) {
      if (host === bypassed || host.endsWith("." + bypassed)) {
        return false;
      }
    }
    if (settings.minSizeKib > 0 && typeof item.totalBytes === "number" && item.totalBytes > 0) {
      if (item.totalBytes < settings.minSizeKib * 1024) {
        return false;
      }
    }
    if (settings.extMode !== "all") {
      const ext = extractExtension(item.filename, targetUrl);
      const listed = ext ? settings.extensions.includes(ext) : false;
      if (settings.extMode === "allow" && !listed) {
        return false;
      }
      if (settings.extMode === "block" && listed) {
        return false;
      }
    }
    return true;
  }

  function formatEf2Batch(urls, referer, cookies) {
    if (!Array.isArray(urls)) {
      return "";
    }
    const seen = new Set();
    const blocks = [];
    for (const raw of urls) {
      if (typeof raw !== "string") {
        continue;
      }
      const url = raw.trim();
      if ((!url.startsWith("http://") && !url.startsWith("https://")) || seen.has(url)) {
        continue;
      }
      seen.add(url);
      const lines = ["<", url];
      if (referer) {
        lines.push("referer: " + referer);
      }
      if (cookies) {
        lines.push("cookie: " + cookies);
      }
      lines.push(">");
      blocks.push(lines.join("\n"));
    }
    return blocks.length > 0 ? blocks.join("\n") + "\n" : "";
  }

  const exported = {
    DEFAULT_SETTINGS,
    normalizeHost,
    extractExtension,
    normalizeList,
    normalizeSettings,
    shouldInterceptDownload,
    formatEf2Batch
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = exported;
  } else {
    root.RdmFilters = exported;
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
