const api = typeof browser !== "undefined" ? browser : chrome;
const Filters = globalThis.RdmFilters;

let currentSettings = Filters.normalizeSettings(null);
let activeHost = "";

function sendMsg(msg) {
  return new Promise((resolve) => {
    api.runtime.sendMessage(msg, (resp) => {
      if (api.runtime.lastError) {
        resolve({ ok: false, error: api.runtime.lastError.message });
        return;
      }
      resolve(resp || { ok: false, error: "No response" });
    });
  });
}

function showFeedback(text, isError) {
  const el = document.getElementById("feedback");
  if (!text) {
    el.hidden = true;
    el.textContent = "";
    el.classList.remove("error");
    return;
  }
  el.hidden = false;
  el.textContent = text;
  el.classList.toggle("error", Boolean(isError));
}

function renderBypassList() {
  const listEl = document.getElementById("bypassedList");
  listEl.innerHTML = "";
  if (currentSettings.bypassedHosts.length === 0) {
    const empty = document.createElement("div");
    empty.className = "empty-note";
    empty.textContent = "None";
    listEl.appendChild(empty);
    return;
  }
  for (const host of currentSettings.bypassedHosts) {
    const row = document.createElement("div");
    row.className = "bypass-item";
    const span = document.createElement("span");
    span.textContent = host;
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "bypass-remove";
    btn.textContent = "Remove";
    btn.addEventListener("click", async () => {
      currentSettings.bypassedHosts = currentSettings.bypassedHosts.filter((h) => h !== host);
      await persistSettings();
    });
    row.appendChild(span);
    row.appendChild(btn);
    listEl.appendChild(row);
  }
}

function renderSettings() {
  document.getElementById("captureToggle").checked = currentSettings.enabled;
  document.getElementById("minSizeInput").value = String(currentSettings.minSizeKib);
  document.getElementById("extModeSelect").value = currentSettings.extMode;
  document.getElementById("extListInput").value = currentSettings.extensions.join(", ");
  document.getElementById("extListInput").disabled = currentSettings.extMode === "all";

  const bypassRow = document.getElementById("bypassRow");
  if (activeHost) {
    bypassRow.hidden = false;
    document.getElementById("bypassLabel").textContent = "Bypass " + activeHost;
    document.getElementById("bypassToggle").checked =
      currentSettings.bypassedHosts.includes(activeHost);
  } else {
    bypassRow.hidden = true;
  }
  renderBypassList();
}

async function persistSettings() {
  const resp = await sendMsg({ type: "saveSettings", settings: currentSettings });
  if (resp && resp.ok && resp.settings) {
    currentSettings = resp.settings;
  }
  renderSettings();
}

async function refreshHostStatus() {
  const dot = document.getElementById("statusDot");
  const txt = document.getElementById("statusText");
  dot.className = "dot";
  txt.textContent = "Checking host...";
  const resp = await sendMsg({ type: "ping" });
  if (resp && resp.ok) {
    if (resp.app_running) {
      dot.className = "dot ok";
      txt.textContent = "Connected (" + (resp.version || "ready") + ")";
    } else {
      dot.className = "dot warn";
      txt.textContent = "App closed (host ready)";
    }
  } else {
    dot.className = "dot err";
    txt.textContent = "Host not registered";
  }
}

async function init() {
  const [settingsResp, tabs] = await Promise.all([
    sendMsg({ type: "getSettings" }),
    api.tabs.query({ active: true, currentWindow: true })
  ]);
  if (settingsResp && settingsResp.ok && settingsResp.settings) {
    currentSettings = settingsResp.settings;
  }
  if (tabs && tabs[0] && tabs[0].url) {
    activeHost = Filters.normalizeHost(tabs[0].url);
  }
  renderSettings();
  await refreshHostStatus();

  document.getElementById("captureToggle").addEventListener("change", async (e) => {
    currentSettings.enabled = e.target.checked;
    await persistSettings();
  });

  document.getElementById("bypassToggle").addEventListener("change", async (e) => {
    if (!activeHost) {
      return;
    }
    const set = new Set(currentSettings.bypassedHosts);
    if (e.target.checked) {
      set.add(activeHost);
    } else {
      set.delete(activeHost);
    }
    currentSettings.bypassedHosts = Array.from(set);
    await persistSettings();
  });

  document.getElementById("minSizeInput").addEventListener("change", async (e) => {
    const val = Number(e.target.value);
    currentSettings.minSizeKib = Number.isFinite(val) && val > 0 ? Math.floor(val) : 0;
    await persistSettings();
  });

  document.getElementById("extModeSelect").addEventListener("change", async (e) => {
    currentSettings.extMode = e.target.value;
    await persistSettings();
  });

  document.getElementById("extListInput").addEventListener("change", async (e) => {
    currentSettings.extensions = Filters.normalizeList(e.target.value.split(","));
    await persistSettings();
  });

  document.getElementById("openRdmBtn").addEventListener("click", async () => {
    const resp = await sendMsg({ type: "openRdm" });
    if (!resp || !resp.ok) {
      showFeedback(resp ? resp.error : "Could not open RDM.", true);
      return;
    }
    showFeedback("", false);
    await refreshHostStatus();
  });

  document.getElementById("collectBtn").addEventListener("click", async () => {
    const btn = document.getElementById("collectBtn");
    btn.disabled = true;
    showFeedback("Scanning page links...", false);
    const resp = await sendMsg({ type: "collectPageLinks" });
    btn.disabled = false;
    if (!resp || !resp.ok) {
      showFeedback(resp ? resp.error : "Could not collect links.", true);
      return;
    }
    showFeedback("Sent " + resp.count + " link(s) to Batch Download.", false);
  });
}

document.addEventListener("DOMContentLoaded", init);
