/* gramvanity Control Center frontend (ES2017 baseline, strict CSP, no inline code, no innerHTML). */
(function () {
  "use strict";

  var SVG_NS = "http://www.w3.org/2000/svg";
  var NNBSP = "\u202F";
  var EM_DASH = "\u2014";
  var MAX_EXPAND_VARIANTS = 256;
  var MAX_PATTERN_LEN = 10;
  var MAX_PER_VARIANT_TARGETS = 64;
  var VARIANTS_PAGE_SIZE = 5;

  var dict = {};
  var currentLang = "en";
  var currentSettings = null;
  var currentDevices = [];
  var currentView = null;
  var activeTab = "constructor";
  var prevNonSettingsTab = "constructor";

  var desiredDevice = 0;
  var selectedDeviceKeys = [];
  var defaultDeviceKeys = [];
  var selectedProfileDeviceIdx = 0;

  var targetsState = [];
  var selectedTargetIdx = 0;
  var selectedLiveTargetIdx = 0;
  var liveRightTab = "variants"; // "variants" | "hits"

  var estimateTimer = null;
  var estimateSeq = 0;
  var lastSpecMeta = [];
  var lastEstimateRes = null;
  var lastEstimateMeta = [];

  var activateSeq = 0;
  var activateBusy = false;
  var revealSeq = 0;
  var logsSeq = 0;
  var jobsSeq = 0;
  var devicesSeq = 0;
  var statusGen = 0;
  var livePowerSeq = 0;
  var powerToggleBusy = false;
  var resumeBusy = false;

  var activeEventSource = null;
  var sseRetryTimer = null;
  var sseBackoffMs = 1000;
  var pollTimer = null;
  var pollInFlight = false;

  var idleStatusCleared = false;

  var livePowerTimer = null;
  var lastSyncedPowerRun = "";
  var wasViewActive = false;

  var notifInit = false;
  var lastNotifRun = "";
  var lastNotifHits = 0;
  var lastNotifState = "";
  var baseTitle = "gramvanity";

  var activeStartedAt = 0;
  var activeRunStartedParsed = "";
  var timerTickId = null;
  var suppressFirstResumeHit = false;
  var lastShownErrorKey = "";
  var lastLiveTargetsSig = "";
  var lastLiveVariantsSig = "";
  var lastLiveHitsSig = "";
  var lastRunConfigSig = "";

  var historyJobs = [];
  var historyFilterText = "";
  var selectedJobId = "";
  var historyRightTab = "hits"; // "hits" | "variants"
  var historyResumeTries = 0;
  var historyResumeCount = 0;
  var mergeSelectMode = false;
  var selectedMergePaths = {};
  var pendingDeleteJob = null;

  var logViewMode = "feed";
  var selectedLogFile = "";
  var lastLogsData = null;
  var lastLogsRawText = "";

  var lastDoctorReport = null;
  var lastBenchOutput = "";
  var lastBenchTimestamps = null;
  var lastBenchRes = null;
  var lastBenchPayload = null;
  var lastBenchStatus = null; // { cls, key, vars }
  var lastSelftestOutput = "";
  var lastSelftestTs = "";
  var lastSelftestBanner = null; // { cls, key, raw }

  var currentRevealPhrase = "";
  var qrAddrs = { uq: "", eq: "" };
  var qrSelectedForm = "uq";
  var qrTransferMode = false;
  var activeActivateCtx = null;

  var modalStack = [];
  var activeTermBtn = null;
  var soundPopoverOpen = false;
  var settingsSaveTimer = null;
  var audioCtx = null;

  // Per-inspector filter & pagination state (preserved cleanly across refreshes)
  var inspectorState = {
    search: { query: "", page: 1 },
    live: { query: "", page: 1 },
    history: { query: "", page: 1 }
  };

  function $(id) { return document.getElementById(id); }

  function tr(key, vars) {
    var s = dict[key] || key;
    if (vars) {
      var ks = Object.keys(vars);
      for (var i = 0; i < ks.length; i++) {
        var val = String(vars[ks[i]]);
        s = s.replace("{" + ks[i] + "}", function () { return val; });
      }
    }
    return s;
  }

  function clearEl(node) {
    while (node && node.firstChild) node.removeChild(node.firstChild);
  }

  function el(tag, cls, text) {
    var node = document.createElement(tag);
    if (cls) node.className = cls;
    if (text !== undefined && text !== null) node.textContent = String(text);
    return node;
  }

  function svgIcon(id, cls) {
    var svg = document.createElementNS(SVG_NS, "svg");
    svg.setAttribute("class", cls || "ic ic-sm");
    svg.setAttribute("aria-hidden", "true");
    var use = document.createElementNS(SVG_NS, "use");
    use.setAttribute("href", "#" + id);
    svg.appendChild(use);
    return svg;
  }

  function makeInfoBtn(infoKey) {
    var btn = el("button", "info-btn");
    btn.type = "button";
    btn.setAttribute("data-info", infoKey);
    btn.setAttribute("data-i18n-aria", "aria_info");
    btn.setAttribute("aria-label", tr("aria_info"));
    btn.appendChild(svgIcon("ic-info", "ic ic-xs"));
    return btn;
  }

  function appendMetaSpans(node, items) {
    if (!node || !items) return;
    for (var i = 0; i < items.length; i++) {
      var it = items[i];
      if (!it) continue;
      if (typeof it === "string") {
        if (it !== "") node.appendChild(el("span", "", it));
      } else if (it.text !== undefined && it.text !== "") {
        node.appendChild(el("span", it.cls || "", it.text));
      }
    }
  }

  function makeMetaRow(items, extraCls) {
    var row = el("div", "meta-row" + (extraCls ? " " + extraCls : ""));
    appendMetaSpans(row, items);
    return row;
  }

  function makeEmptyState(titleKey, subKey) {
    var box = el("div", "empty-state");
    var t = el("div", "empty-title", tr(titleKey));
    t.setAttribute("data-i18n", titleKey);
    box.appendChild(t);
    if (subKey) {
      var s = el("div", "empty-sub", tr(subKey));
      s.setAttribute("data-i18n", subKey);
      box.appendChild(s);
    }
    return box;
  }

  function pushToast(msg, isErr) {
    var host = $("toastHost");
    if (!host || !msg) return;
    var node = el("div", "pill-toast" + (isErr ? " err" : ""));
    node.setAttribute("role", isErr ? "alert" : "status");
    node.appendChild(svgIcon(isErr ? "ic-alert" : "ic-check", "ic ic-sm toast-ic"));
    node.appendChild(el("span", "", msg));
    host.appendChild(node);
    while (host.childNodes.length > 3) host.removeChild(host.firstChild);
    setTimeout(function () {
      if (node.parentNode) node.parentNode.removeChild(node);
    }, isErr ? 4800 : 2800);
  }

  function showError(msg) { if (msg) pushToast(msg, true); }
  function showOk(msg) { if (msg) pushToast(msg, false); }

  /* ==================== STACKED MODAL SYSTEM (INDEPENDENT HELP LAYER) ==================== */
  function setOverlayOpen(node, open) {
    if (!node) return;
    var on = !!open;
    node.classList.toggle("is-open", on);
    node.setAttribute("aria-hidden", String(!on));
    node.inert = !on;
    if (on) node.removeAttribute("inert");
    else node.setAttribute("inert", "");
  }

  function syncModalInert() {
    var shell = document.querySelector(".app-shell");
    var hasModal = modalStack.length > 0;
    if (shell) {
      shell.inert = hasModal;
      if (hasModal) {
        shell.setAttribute("inert", "");
        shell.setAttribute("aria-hidden", "true");
      } else {
        shell.removeAttribute("inert");
        shell.removeAttribute("aria-hidden");
      }
    }
    var topId = hasModal ? modalStack[modalStack.length - 1].id : "";
    for (var i = 0; i < modalStack.length; i++) {
      var m = $(modalStack[i].id);
      if (!m) continue;
      var isTop = modalStack[i].id === topId;
      m.inert = !isTop;
      if (isTop) {
        m.removeAttribute("inert");
        m.setAttribute("aria-hidden", "false");
      } else {
        m.setAttribute("inert", "");
        m.setAttribute("aria-hidden", "true");
      }
    }
  }

  function getModalFocusables(modal) {
    if (!modal) return [];
    var all = modal.querySelectorAll('a[href], button:not([disabled]), input:not([disabled]):not([type="hidden"]), select:not([disabled]), textarea:not([disabled]), summary, [tabindex]:not([tabindex="-1"])');
    var out = [];
    for (var i = 0; i < all.length; i++) {
      var n = all[i];
      if (n.closest(".hidden")) continue;
      if (n.closest("[inert]")) continue;
      if (n.getAttribute("aria-hidden") === "true") continue;
      var det = n.closest("details");
      if (det && !det.open && n.tagName !== "SUMMARY") continue;
      out.push(n);
    }
    return out;
  }

  function openModal(id) {
    var modal = $(id);
    if (!modal) return;
    if (soundPopoverOpen) setSoundPopoverOpen(false, false);
    closeTermPopover(false);
    var prevFocus = (document.activeElement && document.activeElement !== document.body)
      ? document.activeElement : null;
    // Avoid duplicating if already on stack
    var idx = -1;
    for (var i = 0; i < modalStack.length; i++) {
      if (modalStack[i].id === id) { idx = i; break; }
    }
    if (idx >= 0) {
      modalStack.splice(idx, 1);
    }
    modalStack.push({ id: id, prevFocus: prevFocus });
    setOverlayOpen(modal, true);
    syncModalInert();
    var focusables = getModalFocusables(modal);
    if (focusables.length) {
      try { focusables[0].focus(); } catch (e) {}
    }
  }

  function closeModal(id) {
    var modal = $(id);
    if (modal) setOverlayOpen(modal, false);
    var restored = null;
    for (var i = modalStack.length - 1; i >= 0; i--) {
      if (modalStack[i].id === id) {
        restored = modalStack[i].prevFocus;
        modalStack.splice(i, 1);
        break;
      }
    }
    syncModalInert();
    if (restored && restored.isConnected && !restored.closest("[inert]")) {
      try { restored.focus(); } catch (e) {}
    }
  }

  function closeTopModal() {
    if (!modalStack.length) return false;
    var top = modalStack[modalStack.length - 1];
    if (top.id === "infoModal") closeInfoModal();
    else if (top.id === "revealModal") closeRevealModal();
    else if (top.id === "qrModal") closeQRModal();
    else if (top.id === "activateModal") closeActivateModal();
    else if (top.id === "confirmDeleteModal") closeDeleteModal();
    else if (top.id === "confirmMergeModal") closeMergeModal();
    else closeModal(top.id);
    return true;
  }

  /* ==================== NETWORK & CSRF ==================== */
  var cachedCSRFToken = "";
  var csrfFetchPromise = null;

  async function ensureCSRFToken() {
    if (cachedCSRFToken) return cachedCSRFToken;
    if (!csrfFetchPromise) {
      csrfFetchPromise = (async function () {
        try {
          var r = await fetch("/api/v1/auth/csrf", { credentials: "same-origin" });
          if (!r.ok) throw new Error("HTTP " + r.status);
          var d = await r.json();
          cachedCSRFToken = (d && d.csrf) ? String(d.csrf) : "";
          return cachedCSRFToken;
        } finally {
          csrfFetchPromise = null;
        }
      })();
    }
    return csrfFetchPromise;
  }

  async function api(method, path, body) {
    var m = String(method || "GET").toUpperCase();
    var opts = {
      method: m,
      credentials: "same-origin",
      headers: {}
    };
    if (m !== "GET" && m !== "HEAD" && m !== "OPTIONS") {
      var csrf = await ensureCSRFToken();
      if (csrf) opts.headers["X-CSRF"] = csrf;
    }
    if (body !== undefined) {
      opts.headers["Content-Type"] = "application/json";
      opts.body = JSON.stringify(body);
    }
    var res = await fetch(path, opts);
    var data = {};
    try { data = await res.json(); } catch (e) {}
    if (!res.ok) {
      throw new Error(data.error || ("HTTP " + res.status));
    }
    return data;
  }

  /* ==================== NUMBER & DATE FORMATTING ==================== */
  function formatIntString(str) {
    var s = String(str === undefined || str === null ? "" : str).trim();
    if (!/^\d+$/.test(s)) return s || "0";
    return s.replace(/\B(?=(\d{3})+(?!\d))/g, NNBSP);
  }

  function formatNumber(n) {
    if (typeof n !== "number" || !isFinite(n)) return EM_DASH;
    var rounded = Math.round(n);
    var sign = rounded < 0 ? "-" : "";
    return sign + String(Math.abs(rounded)).replace(/\B(?=(\d{3})+(?!\d))/g, NNBSP);
  }

  function formatCompactCount(n) {
    if (typeof n !== "number" || !isFinite(n) || n < 0) return EM_DASH;
    if (n < 1e6) return formatNumber(n);
    if (n >= 9.9995e14) return "10^" + Math.round(Math.log10(n));
    var ru = currentLang === "ru";
    if (n >= 1e12) return (n / 1e12).toFixed(1).replace(/\.0$/, "") + (ru ? " трлн" : "T");
    if (n >= 1e9) return (n / 1e9).toFixed(1).replace(/\.0$/, "") + (ru ? " млрд" : "B");
    return (n / 1e6).toFixed(1).replace(/\.0$/, "") + (ru ? " млн" : "M");
  }

  function formatCompactRate(rate) {
    if (typeof rate !== "number" || !isFinite(rate) || rate <= 0) return EM_DASH;
    var ru = currentLang === "ru";
    if (rate >= 1e9) return (rate / 1e9).toFixed(2).replace(/\.?0+$/, "") + (ru ? " млрд/с" : "B/s");
    if (rate >= 1e6) return (rate / 1e6).toFixed(2).replace(/\.?0+$/, "") + (ru ? " млн/с" : "M/s");
    if (rate >= 1e3) return (rate / 1e3).toFixed(1).replace(/\.0$/, "") + (ru ? " тыс/с" : "K/s");
    return formatNumber(rate) + (ru ? "/с" : "/s");
  }

  function formatPercent(ratio) {
    if (typeof ratio !== "number" || !isFinite(ratio)) return EM_DASH;
    var pct = Math.max(0, Math.min(100, ratio * 100));
    if (pct === 0) return "0%";
    if (pct < 0.1) return "< 0.1%";
    return pct.toFixed(1).replace(/\.0$/, "") + "%";
  }

  function ruYearWord(years, isFractional) {
    if (isFractional) return "года";
    var n = Math.abs(Math.round(years)) % 100;
    var n1 = n % 10;
    if (n > 10 && n < 20) return "лет";
    if (n1 === 1) return "год";
    if (n1 >= 2 && n1 <= 4) return "года";
    return "лет";
  }

  function formatDuration(sec) {
    if (typeof sec !== "number" || !isFinite(sec) || sec < 0) return EM_DASH;
    var ru = currentLang === "ru";
    if (sec === 0) return ru ? "0 с" : "0 s";
    if (sec < 1) return ru ? "< 1 с" : "< 1 s";
    if (sec < 60) return Math.round(sec) + (ru ? " с" : " s");
    if (sec < 600) {
      var mins = Math.floor(sec / 60);
      var remS = Math.round(sec % 60);
      if (remS === 60) { mins += 1; remS = 0; }
      if (remS === 0) return mins + (ru ? " мин" : "m");
      return ru ? (mins + " мин " + remS + " с") : (mins + "m " + remS + "s");
    }
    if (sec < 3600) return Math.round(sec / 60) + (ru ? " мин" : " min");
    if (sec < 172800) {
      var hrs = Math.floor(sec / 3600);
      var remM = Math.round((sec % 3600) / 60);
      if (remM === 60) { hrs += 1; remM = 0; }
      if (remM === 0 || hrs >= 10) return hrs + (ru ? " ч" : " h");
      return ru ? (hrs + " ч " + remM + " мин") : (hrs + "h " + remM + "m");
    }
    if (sec < 31557600) return Math.round(sec / 86400) + (ru ? " дн" : " d");
    var yrs = sec / 31557600;
    if (yrs > 1e6) return ru ? "> 1 млн лет" : "> 1M y";
    if (yrs >= 100) return formatNumber(yrs) + (ru ? (" " + ruYearWord(yrs, false)) : " y");
    var fixed = yrs.toFixed(1);
    var frac = !fixed.endsWith(".0");
    var clean = frac ? fixed : String(Math.round(yrs));
    return clean + (ru ? (" " + ruYearWord(yrs, frac)) : " y");
  }

  function formatCheckpointAge(sec) {
    if (typeof sec !== "number" || !isFinite(sec) || sec < 0) return EM_DASH;
    if (sec < 2) return tr("ckpt_just_now");
    return formatDuration(sec) + (currentLang === "ru" ? " назад" : " ago");
  }

  function formatClock(totalSec) {
    var s = Math.max(0, Math.floor(totalSec || 0));
    var h = Math.floor(s / 3600);
    var m = Math.floor((s % 3600) / 60);
    var r = s % 60;
    return (h < 10 ? "0" : "") + h + ":" + (m < 10 ? "0" : "") + m + ":" + (r < 10 ? "0" : "") + r;
  }

  function formatHumanDate(raw) {
    if (!raw) return EM_DASH;
    var s = String(raw);
    var d = null;
    var m = /^job-(?:merged-)?(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})/.exec(s);
    if (m) {
      d = new Date(Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3]), Number(m[4]), Number(m[5]), Number(m[6])));
    } else if (/^ui-(\d{4})(\d{2})(\d{2})[-T](\d{2})(\d{2})(\d{2})Z?/.test(s)) {
      var lm = /^ui-(\d{4})(\d{2})(\d{2})[-T](\d{2})(\d{2})(\d{2})Z?/.exec(s);
      d = new Date(Date.UTC(Number(lm[1]), Number(lm[2]) - 1, Number(lm[3]), Number(lm[4]), Number(lm[5]), Number(lm[6])));
    } else if (typeof raw === "number") {
      d = new Date(raw * 1000);
    } else {
      d = new Date(s);
    }
    if (!d || isNaN(d.getTime())) return s;
    try {
      return new Intl.DateTimeFormat(currentLang === "ru" ? "ru-RU" : "en-US", {
        day: "numeric",
        month: "short",
        hour: "2-digit",
        minute: "2-digit"
      }).format(d);
    } catch (e) {
      return s;
    }
  }

  function formatBytes(n) {
    var b = Number(n) || 0;
    var ru = currentLang === "ru";
    if (b >= 1048576) return (b / 1048576).toFixed(1).replace(/\.0$/, "") + (ru ? " МБ" : " MB");
    if (b >= 1024) return Math.max(1, Math.round(b / 1024)) + (ru ? " КБ" : " KB");
    return formatNumber(b) + (ru ? " Б" : " B");
  }

  function formatFormLabel(form) {
    var f = String(form || "uq").toLowerCase();
    if (f === "both" || f === "uq/eq") return "UQ/EQ";
    return f === "eq" ? "EQ" : "UQ";
  }

  function formatPrefixBase(form) {
    var f = String(form || "uq").toLowerCase();
    if (f === "both" || f === "uq/eq") return "";
    return f === "eq" ? "EQ" : "UQ";
  }

  function formatBackendName(be) {
    var low = String(be || "").trim().toLowerCase();
    if (low === "cuda") return "CUDA";
    if (low === "opencl") return "OpenCL";
    if (low === "cpu") return "CPU";
    if (low === "auto") return tr("val_auto");
    return String(be || "OpenCL");
  }

  function formatBackendsList(dev) {
    if (dev && dev.backends && dev.backends.length) {
      var out = [];
      for (var i = 0; i < dev.backends.length; i++) {
        out.push(formatBackendName(dev.backends[i]));
      }
      return out.join(" / ");
    }
    return formatBackendName(dev && dev.backend ? dev.backend : "opencl");
  }

  /* ==================== ANIMATION LEVEL & SOUND ENGINE ==================== */
  function applyAnimationLevel(level) {
    var v = (level === "fast" || level === "off") ? level : "full";
    document.documentElement.setAttribute("data-anim", v);
    try { window.localStorage.setItem("gv_anim", v); } catch (e) {}
  }

  function currentSoundEnabled() {
    if ($("sSound")) return !!$("sSound").checked;
    return !!(currentSettings && currentSettings.sound_enabled);
  }

  function currentSoundVolume() {
    if ($("sSoundVol")) {
      var v = parseInt($("sSoundVol").value, 10);
      if (!isNaN(v)) return Math.max(0, Math.min(100, v));
    }
    return (currentSettings && typeof currentSettings.sound_volume === "number") ? currentSettings.sound_volume : 65;
  }

  function syncSoundControlsUI(enabled, volume) {
    var on = !!enabled;
    var vol = Math.max(0, Math.min(100, isNaN(volume) ? 65 : volume));
    if (currentSettings) {
      currentSettings.sound_enabled = on;
      currentSettings.sound_volume = vol;
    }
    if ($("sSound")) $("sSound").checked = on;
    if ($("popSoundEnabled")) $("popSoundEnabled").checked = on;
    if ($("sSoundVol")) $("sSoundVol").value = String(vol);
    if ($("popSoundVol")) $("popSoundVol").value = String(vol);
    if ($("sSoundVolVal")) $("sSoundVolVal").textContent = String(vol) + "%";
    if ($("popSoundVolVal")) $("popSoundVolVal").textContent = String(vol) + "%";
    var btn = $("btnSoundPopover");
    var ic = $("btnSoundIcon");
    if (btn && ic) {
      var audible = on && vol > 0;
      btn.classList.toggle("accent-tint", audible);
      var use = ic.querySelector("use");
      if (use) use.setAttribute("href", audible ? "#ic-volume" : "#ic-volume-x");
    }
  }

  function setSoundPopoverOpen(open, restoreFocus) {
    var pop = $("soundPopover");
    var btn = $("btnSoundPopover");
    var hadFocus = !!(pop && pop.contains(document.activeElement));
    soundPopoverOpen = !!open;
    setOverlayOpen(pop, soundPopoverOpen);
    if (btn) btn.setAttribute("aria-expanded", String(soundPopoverOpen));
    if (soundPopoverOpen && pop) {
      var focusables = getModalFocusables(pop);
      if (focusables.length) {
        try { focusables[0].focus(); } catch (e) {}
      }
    } else if (!soundPopoverOpen && btn && btn.isConnected && !btn.closest("[inert]") && (restoreFocus === true || (hadFocus && restoreFocus !== false))) {
      try { btn.focus(); } catch (e) {}
    }
  }

  function playChime(forceTest) {
    if (!forceTest && !currentSoundEnabled()) return;
    var vol = currentSoundVolume() / 100;
    if (vol <= 0.005) {
      if (forceTest) vol = 0.25;
      else return;
    }
    try {
      var AC = window.AudioContext || window.webkitAudioContext;
      if (!AC) return;
      if (!audioCtx) audioCtx = new AC();
      if (audioCtx.state === "suspended") audioCtx.resume();
      var now = audioCtx.currentTime;
      var notes = [587.33, 880.0, 1174.66];
      for (var i = 0; i < notes.length; i++) {
        var osc = audioCtx.createOscillator();
        var gain = audioCtx.createGain();
        osc.type = "sine";
        var t0 = now + i * 0.075;
        osc.frequency.setValueAtTime(notes[i], t0);
        gain.gain.setValueAtTime(0.0001, t0);
        gain.gain.exponentialRampToValueAtTime(0.16 * vol, t0 + 0.02);
        gain.gain.exponentialRampToValueAtTime(0.0001, t0 + 0.40);
        osc.connect(gain);
        gain.connect(audioCtx.destination);
        osc.start(t0);
        osc.stop(t0 + 0.43);
      }
    } catch (e) {}
  }

  /* ==================== CONTROLS SYNC & ZERO-SHIFT HELPERS ==================== */
  function syncSegControls(selectId) {
    var sel = $(selectId);
    if (!sel) return;
    var groups = document.querySelectorAll('[data-seg-for="' + selectId + '"]');
    for (var i = 0; i < groups.length; i++) {
      var opts = groups[i].querySelectorAll(".seg-opt");
      for (var j = 0; j < opts.length; j++) {
        var on = opts[j].getAttribute("data-val") === sel.value;
        opts[j].classList.toggle("active", on);
        opts[j].setAttribute("aria-pressed", String(on));
      }
    }
    syncMultiFormControls(selectId);
  }

  function syncMultiFormControls(selectId) {
    var sel = $(selectId);
    if (!sel) return;
    var groups = document.querySelectorAll('[data-multiform-for="' + selectId + '"]');
    var val = String(sel.value || "uq").toLowerCase();
    var uqOn = val === "uq" || val === "both";
    var eqOn = val === "eq" || val === "both";
    for (var i = 0; i < groups.length; i++) {
      var uqBtn = groups[i].querySelector('[data-form-bit="uq"]');
      var eqBtn = groups[i].querySelector('[data-form-bit="eq"]');
      if (uqBtn) {
        uqBtn.classList.toggle("active", uqOn);
        uqBtn.setAttribute("aria-pressed", String(uqOn));
      }
      if (eqBtn) {
        eqBtn.classList.toggle("active", eqOn);
        eqBtn.setAttribute("aria-pressed", String(eqOn));
      }
    }
  }

  function syncSegLabels() {
    var opts = document.querySelectorAll(".seg-opt:not(.seg-opt-with-count), .seg-opt-label, .nav-pill-label, .form-pill");
    for (var i = 0; i < opts.length; i++) {
      opts[i].setAttribute("data-label", opts[i].textContent || "");
    }
  }

  function syncZeroChip(inputId) {
    var st = document.querySelector('[data-stepper-for="' + inputId + '"]');
    var inp = $(inputId);
    if (!inp) return;
    var raw = String(inp.value || "").trim();
    var v = raw === "" ? 0 : (parseInt(raw, 10) || 0);
    if (!st || !st.classList.contains("is-editing")) {
      inp._lastCommittedVal = v;
    }
    if (st && st.hasAttribute("data-zero-label")) {
      st.classList.toggle("is-zero", v === 0);
    }
  }

  function makeSwitch(checked, ariaKey, onChange) {
    var wrap = el("label", "switch");
    var cb = el("input");
    cb.type = "checkbox";
    cb.checked = !!checked;
    if (ariaKey) {
      cb.setAttribute("data-i18n-aria", ariaKey);
      cb.setAttribute("aria-label", tr(ariaKey));
    }
    cb.addEventListener("change", function () { onChange(cb.checked); });
    wrap.appendChild(cb);
    wrap.appendChild(el("span", "switch-track"));
    return wrap;
  }

  function makeStepper(value, min, max, step, ariaKey, onChange, zeroLabelKey) {
    var hasZero = !!zeroLabelKey;
    var initVal = parseInt(value, 10);
    if (isNaN(initVal) || initVal < min) initVal = min;
    if (initVal > max) initVal = max;
    var lastVal = initVal;

    var st = el("div", "stepper" + (hasZero ? (" has-zero-label" + (initVal === 0 ? " is-zero" : "")) : ""));
    var dec = el("button", "stepper-btn");
    dec.type = "button";
    dec.setAttribute("data-i18n-aria", "aria_dec");
    dec.setAttribute("aria-label", tr("aria_dec"));
    dec.appendChild(svgIcon("ic-minus", "ic ic-xs"));

    var inp = el("input", "stepper-input tabular" + (!hasZero && max >= 100000 ? " wide-step" : ""));
    inp.type = "number";
    inp.min = String(min);
    inp.max = String(max);
    inp.value = String(initVal);
    inp.setAttribute("data-i18n-aria", ariaKey);
    inp.setAttribute("aria-label", tr(ariaKey));

    var inc = el("button", "stepper-btn");
    inc.type = "button";
    inc.setAttribute("data-i18n-aria", "aria_inc");
    inc.setAttribute("aria-label", tr("aria_inc"));
    inc.appendChild(svgIcon("ic-plus", "ic ic-xs"));

    function syncZ(n) {
      if (hasZero) st.classList.toggle("is-zero", n === 0);
    }
    function commit(v) {
      var raw = String(v === undefined || v === null ? "" : v).trim();
      var n = raw === "" ? min : parseInt(raw, 10);
      if (isNaN(n) || n < min) n = min;
      if (n > max) n = max;
      inp.value = String(n);
      syncZ(n);
      if (n !== lastVal) {
        lastVal = n;
        onChange(n);
      }
    }
    function currentStepBase() {
      var raw = String(inp.value || "").trim();
      if (raw === "") return lastVal;
      var parsed = parseInt(raw, 10);
      return isNaN(parsed) ? lastVal : parsed;
    }
    dec.addEventListener("click", function () { commit(currentStepBase() - step); });
    inc.addEventListener("click", function () { commit(currentStepBase() + step); });
    inp.addEventListener("focus", function () {
      if (hasZero) {
        st.classList.add("is-editing");
        if (currentStepBase() === 0) {
          inp.value = "";
        }
      }
    });
    inp.addEventListener("input", function () {
      var raw = String(inp.value || "").trim();
      if (raw === "") {
        syncZ(min);
        return;
      }
      var n = parseInt(raw, 10);
      if (!isNaN(n) && n >= min && n <= max) {
        syncZ(n);
        if (n !== lastVal) {
          lastVal = n;
          onChange(n);
        }
      }
    });
    inp.addEventListener("keydown", function (ev) {
      if (ev.key === "Enter") {
        commit(inp.value);
      }
    });
    inp.addEventListener("blur", function () {
      if (hasZero) st.classList.remove("is-editing");
      commit(inp.value);
    });

    st.appendChild(dec);
    if (hasZero) {
      var mid = el("div", "stepper-mid");
      mid.appendChild(inp);
      var zLbl = el("span", "stepper-zero-label", tr(zeroLabelKey));
      zLbl.setAttribute("data-i18n", zeroLabelKey);
      zLbl.setAttribute("aria-hidden", "true");
      mid.appendChild(zLbl);
      st.appendChild(mid);
    } else {
      st.appendChild(inp);
    }
    st.appendChild(inc);
    return st;
  }

  /* ==================== I18N (IN-PLACE UPDATE, 0 LAYOUT SHIFT) ==================== */
  function applyI18nInPlace() {
    var nodes = document.querySelectorAll("[data-i18n]");
    for (var i = 0; i < nodes.length; i++) {
      var k = nodes[i].getAttribute("data-i18n");
      if (dict[k]) nodes[i].textContent = dict[k];
    }
    var ariaNodes = document.querySelectorAll("[data-i18n-aria]");
    for (var a = 0; a < ariaNodes.length; a++) {
      var ak = ariaNodes[a].getAttribute("data-i18n-aria");
      if (dict[ak]) ariaNodes[a].setAttribute("aria-label", dict[ak]);
    }
    var titleNodes = document.querySelectorAll("[data-i18n-title]");
    for (var t = 0; t < titleNodes.length; t++) {
      var tk = titleNodes[t].getAttribute("data-i18n-title");
      if (dict[tk]) titleNodes[t].setAttribute("title", dict[tk]);
    }
    var phNodes = document.querySelectorAll("[data-i18n-placeholder]");
    for (var p = 0; p < phNodes.length; p++) {
      var pk = phNodes[p].getAttribute("data-i18n-placeholder");
      if (dict[pk]) phNodes[p].setAttribute("placeholder", dict[pk]);
    }
    var titleBtns = document.querySelectorAll("[data-target-title-btn]");
    for (var tb = 0; tb < titleBtns.length; tb++) {
      var txtNode = titleBtns[tb].querySelector(".target-title-text");
      var nm = (txtNode && txtNode.textContent) || "";
      titleBtns[tb].setAttribute("aria-label", nm ? (nm + " \u2014 " + tr("aria_rename_target")) : tr("aria_rename_target"));
    }
    syncSegLabels();
  }

  async function loadLang(lang) {
    var scrollSnaps = [];
    var panes = document.querySelectorAll(".pane");
    for (var pi = 0; pi < panes.length; pi++) {
      scrollSnaps.push({ el: panes[pi], top: panes[pi].scrollTop, left: panes[pi].scrollLeft });
    }
    var winScrollY = window.scrollY || 0;
    var prevHistoryTries = historyResumeTries;
    var prevHistoryCount = historyResumeCount;
    var prevLimDet = $("jobDetailPane") ? $("jobDetailPane").querySelector("[data-resume-limits]") : null;
    var prevLimOpen = !!(prevLimDet && prevLimDet.open);

    currentLang = lang === "ru" ? "ru" : "en";
    document.documentElement.lang = currentLang;
    try {
      var res = await fetch("/i18n/" + currentLang + ".json", { credentials: "same-origin" });
      if (res.ok) {
        dict = await res.json();
        applyI18nInPlace();
      }
    } catch (e) {}
    try { window.localStorage.setItem("gv_lang", currentLang); } catch (e) {}
    lastLiveTargetsSig = "";
    lastLiveVariantsSig = "";
    lastLiveHitsSig = "";
    lastRunConfigSig = "";
    renderAllDevicePickers();
    renderDevicesTab();
    renderTargetsList();
    renderSelectedTargetEditor();
    updateAdvancedSummary();
    updateBenchParamsSummary();
    updateDeviceWarning();
    updateNotifPermLabel();
    updateOrbSummary();
    updateMergeButton();
    if (historyJobs.length) {
      renderHistoryList({
        preserveLimits: { tries: prevHistoryTries, count: prevHistoryCount, open: prevLimOpen }
      });
    }
    if (lastDoctorReport) renderDoctorChecks(lastDoctorReport);
    if (lastLogsData) renderMainLogs(lastLogsData);
    if (lastBenchRes && lastBenchPayload) renderBenchSummaryBar(lastBenchRes, lastBenchPayload);
    if (lastBenchStatus && $("benchStatusText")) {
      $("benchStatusText").className = lastBenchStatus.cls;
      $("benchStatusText").textContent = lastBenchStatus.key ? tr(lastBenchStatus.key, lastBenchStatus.vars) : "";
    }
    if (lastBenchOutput) renderStructuredLog($("benchFeed"), lastBenchOutput, { timestamps: lastBenchTimestamps });
    if (lastSelftestBanner && $("selftestResultBanner")) {
      $("selftestResultBanner").className = lastSelftestBanner.cls;
      $("selftestResultBanner").textContent = lastSelftestBanner.key ? tr(lastSelftestBanner.key) : (lastSelftestBanner.raw || "");
    }
    if (lastSelftestOutput) renderStructuredLog($("diagFeed"), lastSelftestOutput, { defaultTs: lastSelftestTs });
    if (currentView) renderView(currentView);
    for (var si = 0; si < scrollSnaps.length; si++) {
      scrollSnaps[si].el.scrollTop = scrollSnaps[si].top;
      scrollSnaps[si].el.scrollLeft = scrollSnaps[si].left;
    }
    try { window.scrollTo(0, winScrollY); } catch (e) {}
    scheduleEstimate();
  }

  /* ==================== EDITORIAL INFO MODAL (STACKED ON Z-INDEX 1200) ==================== */
  function openInfoModal(key) {
    $("infoModalTitle").textContent = tr("info_" + key + "_title");
    var bodyEl = $("infoModalBody");
    clearEl(bodyEl);
    var blocks = tr("info_" + key + "_body").split("\n\n");
    for (var i = 0; i < blocks.length; i++) {
      var chunk = blocks[i].trim();
      if (!chunk) continue;
      if (chunk.indexOf("> ") === 0) {
        bodyEl.appendChild(el("div", "info-ed-note", chunk.slice(2).trim()));
        continue;
      }
      var lines = chunk.split("\n");
      var isList = lines.length > 0 && lines[0].trim().indexOf("\u2022") === 0;
      if (isList) {
        var hasPairs = true;
        for (var c = 0; c < lines.length; c++) {
          var cl = lines[c].trim().replace(/^\u2022\s*/, "");
          if (cl && cl.indexOf(" \u2014 ") <= 0) { hasPairs = false; break; }
        }
        if (hasPairs) {
          var edList = el("div", "info-ed-list");
          for (var j = 0; j < lines.length; j++) {
            var line = lines[j].trim().replace(/^\u2022\s*/, "");
            if (!line) continue;
            var sep = line.indexOf(" \u2014 ");
            var row = el("div", "info-ed-row");
            row.appendChild(el("span", "info-ed-tok", line.slice(0, sep)));
            row.appendChild(el("span", "info-ed-desc", line.slice(sep + 3)));
            edList.appendChild(row);
          }
          bodyEl.appendChild(edList);
        } else {
          var ul = el("ul", "info-list");
          for (var u = 0; u < lines.length; u++) {
            var uline = lines[u].trim().replace(/^\u2022\s*/, "");
            if (!uline) continue;
            ul.appendChild(el("li", "", uline));
          }
          bodyEl.appendChild(ul);
        }
      } else {
        bodyEl.appendChild(el("p", "", chunk));
      }
    }
    openModal("infoModal");
  }

  function closeInfoModal() {
    closeModal("infoModal");
  }

  /* ==================== NAVIGATION TABS ==================== */
  function switchTab(name) {
    if (name === "dashboard") name = "constructor";
    if (activeTab && activeTab !== "settings" && name !== activeTab) {
      prevNonSettingsTab = activeTab;
    }
    activeTab = name;
    closeTermPopover(false);
    setSoundPopoverOpen(false, false);
    var btns = document.querySelectorAll(".tab");
    var rovingTab = name === "settings" ? (prevNonSettingsTab || "constructor") : name;
    for (var i = 0; i < btns.length; i++) {
      var bTab = btns[i].getAttribute("data-tab");
      var on = bTab === name;
      btns[i].classList.toggle("active", on);
      if (btns[i].getAttribute("role") === "tab") {
        btns[i].setAttribute("aria-selected", String(on));
        btns[i].setAttribute("tabindex", bTab === rovingTab ? "0" : "-1");
      } else {
        btns[i].setAttribute("aria-pressed", String(on));
      }
    }
    var panels = document.querySelectorAll(".tab-panel");
    for (var j = 0; j < panels.length; j++) {
      panels[j].classList.toggle("hidden", panels[j].id !== "tab-" + name);
    }
    if (name === "history") loadJobs();
    if (name === "diagnostics") {
      loadDevices(false);
      refreshBenchProfiles();
      renderDevicesTab();
    }
    if (name === "logs") refreshLogs(selectedLogFile);
    syncNavHitsBadge();
  }

  function syncNavHitsBadge() {
    var navBadge = $("navHitsBadge");
    if (!navBadge) return;
    var isActive = !!(currentView && currentView.active);
    var st = currentView && currentView.status ? currentView.status : null;
    var hitsCount = st ? (st.hits || 0) : 0;
    var show = isActive && hitsCount > 0 && activeTab !== "constructor";
    navBadge.textContent = formatNumber(hitsCount);
    navBadge.classList.toggle("hidden", !show);
  }

  function clearIdleRunStatus() {
    if (currentView && currentView.active) return;
    if (!idleStatusCleared) {
      idleStatusCleared = true;
      updateOrbSummary();
    }
  }

  /* ==================== COMPACT UNIFORM DEVICE ROWS & VISIBILITY RULES ==================== */
  function isCpuDevice(dev) {
    return !!(dev && (dev.kind === "cpu" || dev.type === "cpu" || String(dev.backend || "").toLowerCase() === "cpu"));
  }

  function getDeviceByIndex(idx) {
    for (var i = 0; i < currentDevices.length; i++) {
      if (currentDevices[i].index === idx) return currentDevices[i];
    }
    return null;
  }

  function resolveDeviceIndicesFromKeys(keysArr, fallbackInputId) {
    if (!currentDevices.length) return [];
    var out = [];
    if (keysArr && keysArr.length) {
      for (var i = 0; i < currentDevices.length; i++) {
        var d = currentDevices[i];
        if (d.device_key && keysArr.indexOf(d.device_key) >= 0) {
          out.push(d.index);
        }
      }
    }
    if (!out.length) {
      var curIdx = parseInt($(fallbackInputId) ? $(fallbackInputId).value : "0", 10);
      var found = false;
      for (var j = 0; j < currentDevices.length; j++) {
        if (currentDevices[j].index === curIdx) { found = true; break; }
      }
      out.push(found ? curIdx : currentDevices[0].index);
    }
    return out;
  }

  function resolveSelectedDeviceIndices() {
    return resolveDeviceIndicesFromKeys(selectedDeviceKeys, "fDevice");
  }

  function selectionDeviceFlags(indices, backendVal) {
    var hasCpu = backendVal === "cpu";
    var hasGpu = false;
    for (var i = 0; i < indices.length; i++) {
      var d = getDeviceByIndex(indices[i]);
      if (!d) continue;
      if (isCpuDevice(d)) hasCpu = true;
      else hasGpu = true;
    }
    if (backendVal === "cpu") {
      hasCpu = true;
      hasGpu = false;
    }
    if (!hasCpu && !hasGpu) hasGpu = true;
    return { hasCpu: hasCpu, hasGpu: hasGpu, cpuOnly: hasCpu && !hasGpu };
  }

  function syncHardwareVisibility() {
    var fIdxs = resolveSelectedDeviceIndices();
    syncBackendOptionStates(fIdxs, "fBackend");
    var fFlags = selectionDeviceFlags(fIdxs, $("fBackend") ? $("fBackend").value : "auto");
    if ($("fPowerIdleRow")) $("fPowerIdleRow").classList.toggle("hidden", fFlags.cpuOnly);
    if ($("fThreadsRow")) $("fThreadsRow").classList.toggle("hidden", !fFlags.hasCpu);

    var sIdxs = resolveDeviceIndicesFromKeys(defaultDeviceKeys, "sDevice");
    syncBackendOptionStates(sIdxs, "sBackend");
    var sFlags = selectionDeviceFlags(sIdxs, $("sBackend") ? $("sBackend").value : "auto");
    if ($("sPowerRow")) $("sPowerRow").classList.toggle("hidden", sFlags.cpuOnly);
    if ($("sThreadsRow")) $("sThreadsRow").classList.toggle("hidden", !sFlags.hasCpu);

    var profDev = getDeviceByIndex(selectedProfileDeviceIdx) || currentDevices[0] || null;
    if ($("bPowerRow")) $("bPowerRow").classList.toggle("hidden", isCpuDevice(profDev));
  }

  function isBip39SpeedFamily(mode) {
    return mode === "tg-wallet" || mode === "bip39-12" || mode === "bip39-24";
  }

  function modesShareSpeed(a, b) {
    if (!a || !b) return false;
    if (a === b) return true;
    return isBip39SpeedFamily(a) && isBip39SpeedFamily(b);
  }

  function normalizeProfileBackend(b) {
    var s = String(b || "").trim().toLowerCase();
    return (!s || s === "auto") ? "opencl" : s;
  }

  function clampPowerVal(raw) {
    var n = parseInt(raw, 10);
    if (isNaN(n)) return 65;
    return Math.max(1, Math.min(100, n));
  }

  function invalidateEstimateCache() {
    if (estimateTimer) {
      clearTimeout(estimateTimer);
      estimateTimer = null;
    }
    estimateSeq++;
    if (lastEstimateRes) {
      if (lastEstimateRes.error) {
        lastEstimateRes = null;
        lastEstimateMeta = [];
      } else {
        lastEstimateRes.estimate = null;
      }
    }
  }

  function clearEstimateState() {
    if (estimateTimer) {
      clearTimeout(estimateTimer);
      estimateTimer = null;
    }
    estimateSeq++;
    lastEstimateRes = null;
    lastEstimateMeta = [];
  }

  function resolveDeviceEffectiveBackend(dev, reqBackend) {
    if (!dev) return "opencl";
    if (isCpuDevice(dev)) return "cpu";
    var be = String(reqBackend || "auto").toLowerCase();
    if (be && be !== "auto" && deviceSupportsBackend(dev, be)) {
      return be;
    }
    return normalizeProfileBackend(dev.backend);
  }

  function scaleProfileRateForPower(p, wantMode, effBackend, wantPower) {
    var rate = p.rate;
    if (isBip39SpeedFamily(wantMode) && effBackend !== "cpu" &&
        p.power > 0 && wantPower > 0 && p.power !== wantPower) {
      return rate * (Math.min(100, wantPower) / p.power);
    }
    return rate;
  }

  function getProfilesForDevice(dev, effBackend) {
    var profs = (currentSettings && currentSettings.bench_profiles) ? currentSettings.bench_profiles : [];
    if (!dev || !dev.name) return [];
    var wantBe = effBackend ? normalizeProfileBackend(effBackend) : "";
    var out = [];
    for (var i = 0; i < profs.length; i++) {
      var p = profs[i];
      if (!p || !(p.rate > 0)) continue;
      if (String(p.gpu || "").toLowerCase() !== String(dev.name || "").toLowerCase()) continue;
      if (wantBe && normalizeProfileBackend(p.backend) !== wantBe) continue;
      out.push(p);
    }
    return out;
  }

  function averageDeviceRate(dev, wantMode, reqBackend, wantPower) {
    var effBe = resolveDeviceEffectiveBackend(dev, reqBackend);
    var all = getProfilesForDevice(dev, effBe);
    if (!all.length) return { rate: 0, count: 0, totalCount: 0, mode: wantMode || "", backend: effBe };
    var list = all;
    if (wantMode) {
      var byMode = [];
      for (var i = 0; i < all.length; i++) {
        if (modesShareSpeed(all[i].mode, wantMode)) byMode.push(all[i]);
      }
      if (!byMode.length) {
        return { rate: 0, count: 0, totalCount: all.length, mode: wantMode, backend: effBe };
      }
      list = byMode;
    }
    // Prefer exact-power measurements when available; otherwise use the closest power tier
    // (matching Go MatchBenchProfile) and scale proportionally for the BIP-39 family on GPU.
    var pwr = (effBe !== "cpu" && wantPower > 0) ? Math.min(100, wantPower) : 0;
    var useList = list;
    if (pwr > 0) {
      var minDiff = Infinity;
      for (var k = 0; k < list.length; k++) {
        if (list[k].power > 0) {
          var diff = Math.abs(list[k].power - pwr);
          if (diff < minDiff) minDiff = diff;
        }
      }
      if (isFinite(minDiff)) {
        var closest = [];
        for (var m = 0; m < list.length; m++) {
          if (list[m].power > 0 && Math.abs(list[m].power - pwr) === minDiff) {
            closest.push(list[m]);
          }
        }
        if (closest.length) useList = closest;
      }
    }
    var sum = 0;
    for (var j = 0; j < useList.length; j++) {
      sum += scaleProfileRateForPower(useList[j], wantMode || useList[j].mode, effBe, pwr);
    }
    return {
      rate: sum / useList.length,
      count: useList.length,
      totalCount: all.length,
      mode: wantMode || (useList[0].mode || ""),
      backend: effBe
    };
  }

  function averageDeviceRateWithFallback(dev, wantMode, reqBackend, wantPower) {
    var avg = averageDeviceRate(dev, wantMode, reqBackend, wantPower);
    if (avg.count > 0 || avg.totalCount === 0) return avg;
    var effBe = resolveDeviceEffectiveBackend(dev, reqBackend);
    var all = getProfilesForDevice(dev, effBe);
    if (!all.length) return avg;
    var best = all[0];
    for (var i = 1; i < all.length; i++) {
      if (String(all[i].measured_at || "") > String(best.measured_at || "")) {
        best = all[i];
      }
    }
    return averageDeviceRate(dev, best.mode || "", effBe, wantPower);
  }

  function findBestProfileRateForDevice(dev, isSettings) {
    var wantMode = isSettings
      ? (($("sMode") && $("sMode").value) || "tg-wallet")
      : (($("fMode") && $("fMode").value) || "tg-wallet");
    var reqBackend = isSettings
      ? (($("sBackend") && $("sBackend").value) || "auto")
      : (($("fBackend") && $("fBackend").value) || "auto");
    var wantPower = isSettings
      ? clampPowerVal($("sPower") && $("sPower").value)
      : clampPowerVal($("fPower") && $("fPower").value);
    var avg = averageDeviceRate(dev, wantMode, reqBackend, wantPower);
    return avg.rate || 0;
  }

  function totalSelectedEstimatedRate() {
    var selIdxs = resolveSelectedDeviceIndices();
    var sum = 0;
    for (var i = 0; i < selIdxs.length; i++) {
      var d = getDeviceByIndex(selIdxs[i]);
      if (d) sum += findBestProfileRateForDevice(d);
    }
    return sum;
  }

  function deviceSupportsBackend(dev, be) {
    if (!be || be === "auto") return true;
    if (!dev) return false;
    if (dev.backends && dev.backends.length) return dev.backends.indexOf(be) >= 0;
    if (dev.backend) return dev.backend === be;
    return isCpuDevice(dev) ? (be === "cpu") : (be === "opencl");
  }

  function syncBackendOptionStates(selIdxs, selectId) {
    if (!currentDevices.length || !selIdxs || !selIdxs.length) return;
    var seg = document.querySelector('[data-seg-for="' + selectId + '"]');
    if (!seg) return;
    var btns = seg.querySelectorAll(".seg-opt[data-val]");
    for (var i = 0; i < btns.length; i++) {
      var v = btns[i].getAttribute("data-val") || "auto";
      if (v === "auto") {
        btns[i].disabled = false;
        continue;
      }
      var supportedAll = true;
      for (var k = 0; k < selIdxs.length; k++) {
        var dev = getDeviceByIndex(selIdxs[k]);
        if (!dev || !deviceSupportsBackend(dev, v)) {
          supportedAll = false;
          break;
        }
      }
      btns[i].disabled = !supportedAll;
    }
  }

  function ensureBackendCompatibleForSelection(selIdxs, selectId, silent) {
    if (!selIdxs || !selIdxs.length) return false;
    var beEl = $(selectId);
    if (!beEl) return false;
    syncBackendOptionStates(selIdxs, selectId);
    var curBe = beEl.value || "auto";
    if (curBe === "auto") return false;
    for (var k = 0; k < selIdxs.length; k++) {
      var dev = getDeviceByIndex(selIdxs[k]);
      if (dev && !deviceSupportsBackend(dev, curBe)) {
        beEl.value = "auto";
        syncSegControls(selectId);
        if (!silent) showOk(tr(selIdxs.length > 1 ? "warn_backend_auto_mixed" : "warn_backend_auto_single"));
        return true;
      }
    }
    return false;
  }

  function ensureBackendCompatibleWithSelectedDevices(silent) {
    return ensureBackendCompatibleForSelection(resolveSelectedDeviceIndices(), "fBackend", silent);
  }

  function ensureSettingsBackendCompatible(silent) {
    return ensureBackendCompatibleForSelection(resolveDeviceIndicesFromKeys(defaultDeviceKeys, "sDevice"), "sBackend", silent);
  }

  function toggleDeviceRow(d, isSettings) {
    if (!d) return;
    var keysArr = isSettings ? defaultDeviceKeys : selectedDeviceKeys;
    var fallbackId = isSettings ? "sDevice" : "fDevice";
    // Prune stale and duplicate device_keys so unchecking the sole live device can never leave zero active devices.
    var seenLiveKeys = {};
    for (var pi = keysArr.length - 1; pi >= 0; pi--) {
      var key = keysArr[pi];
      var aliveKey = false;
      for (var ci = 0; ci < currentDevices.length; ci++) {
        if (currentDevices[ci].device_key === key) { aliveKey = true; break; }
      }
      if (!aliveKey || seenLiveKeys[key]) {
        keysArr.splice(pi, 1);
      } else {
        seenLiveKeys[key] = true;
      }
    }
    if (!keysArr.length) {
      var initIdxs = resolveDeviceIndicesFromKeys(keysArr, fallbackId);
      for (var k = 0; k < currentDevices.length; k++) {
        if (initIdxs.indexOf(currentDevices[k].index) >= 0 && currentDevices[k].device_key) {
          keysArr.push(currentDevices[k].device_key);
        }
      }
    }
    if (d.device_key) {
      var pos = keysArr.indexOf(d.device_key);
      if (pos >= 0) {
        if (keysArr.length <= 1) return;
        keysArr.splice(pos, 1);
      } else {
        keysArr.push(d.device_key);
      }
    }
    var idxs = resolveDeviceIndicesFromKeys(keysArr, fallbackId);
    if (idxs.length >= 1 && $(fallbackId)) $(fallbackId).value = String(idxs[0]);

    if (isSettings) {
      ensureSettingsBackendCompatible(false);
      syncHardwareVisibility();
      renderDeviceRowsInto("sDevicesRows", null, true);
      if (currentSettings) saveSettings();
    } else {
      ensureBackendCompatibleWithSelectedDevices(false);
      syncHardwareVisibility();
      invalidateEstimateCache();
      renderDeviceRowsInto("fDevicesRows", "fDevicesTotalSpeed", false);
      refreshTargetEstimateDisplays();
      updateDeviceWarning();
      updateAdvancedSummary();
      updateOrbSummary();
      scheduleEstimate();
    }
  }

  function renderDeviceRowsInto(containerId, showTotalId, isSettings) {
    var box = $(containerId);
    if (!box) return;
    clearEl(box);
    var totalEl = showTotalId ? $(showTotalId) : null;
    if (!currentDevices.length) {
      box.appendChild(el("div", "row-sub", tr("device_default")));
      if (totalEl) totalEl.classList.add("hidden");
      return;
    }
    var selIdxs = isSettings
      ? resolveDeviceIndicesFromKeys(defaultDeviceKeys, "sDevice")
      : resolveSelectedDeviceIndices();
    var sumRate = 0;
    for (var i = 0; i < currentDevices.length; i++) {
      (function (d) {
        var isOn = selIdxs.indexOf(d.index) >= 0;
        var rate = findBestProfileRateForDevice(d, !!isSettings);
        if (isOn && rate > 0) sumRate += rate;

        var row = el("button", "capsule-row compact clickable" + (isOn ? " selected" : ""));
        row.type = "button";
        row.setAttribute("aria-pressed", String(isOn));

        var left = el("div", "row-left-group");
        var ring = el("span", "check-ring" + (isOn ? " checked" : ""));
        ring.appendChild(svgIcon("ic-check", "ic ic-xs"));
        left.appendChild(ring);

        var main = el("div", "row-main");
        var title = el("div", "row-title");
        title.appendChild(el("span", "", d.name));
        main.appendChild(title);

        var beText = formatBackendsList(d);
        main.appendChild(makeMetaRow([
          beText,
          d.compute_units > 0 ? (String(d.compute_units) + " CU") : null
        ], "row-sub tabular"));
        left.appendChild(main);
        row.appendChild(left);

        var right = el("div", "row-right");
        if (d.warning === "low_cu_igpu") {
          right.appendChild(el("span", "tag warn", tr("device_warn_low_cu")));
        }
        if (rate > 0) {
          right.appendChild(el("span", "row-val accent tabular", "~" + formatCompactRate(rate)));
        }
        row.appendChild(right);

        row.addEventListener("click", function () { toggleDeviceRow(d, !!isSettings); });
        box.appendChild(row);
      })(currentDevices[i]);
    }
    if (totalEl) {
      if (selIdxs.length >= 2 && sumRate > 0) {
        totalEl.textContent = tr("devices_total_speed", { rate: formatCompactRate(sumRate) });
        totalEl.classList.remove("hidden");
      } else {
        totalEl.classList.add("hidden");
      }
    }
  }

  function renderAllDevicePickers() {
    renderDeviceRowsInto("fDevicesRows", "fDevicesTotalSpeed", false);
    renderDeviceRowsInto("sDevicesRows", null, true);
    syncHardwareVisibility();
  }

  function updateDeviceWarning() {
    var warn = $("deviceWarn");
    if (!warn) return;
    var selIdxs = resolveSelectedDeviceIndices();
    var lowDev = null;
    var hasFastDgpu = false;
    var hasCpu = false;
    for (var k = 0; k < selIdxs.length; k++) {
      var dev = getDeviceByIndex(selIdxs[k]);
      if (!dev) continue;
      if (isCpuDevice(dev)) hasCpu = true;
      else if ((dev.kind === "dgpu" || dev.type === "dgpu") && dev.compute_units >= 20) hasFastDgpu = true;
      if (dev.warning === "low_cu_igpu" && !lowDev) {
        lowDev = dev;
      }
    }
    if (lowDev) {
      warn.textContent = tr("warn_low_cu", { cu: lowDev.compute_units });
      warn.classList.remove("hidden");
    } else if (selIdxs.length >= 2 && hasFastDgpu && hasCpu) {
      warn.textContent = tr("warn_mixed_dgpu_cpu");
      warn.classList.remove("hidden");
    } else {
      warn.textContent = "";
      warn.classList.add("hidden");
    }
  }

  function updateAdvancedSummary() {
    var node = $("advancedSummary");
    if (!node) return;
    var be = ($("fBackend") && $("fBackend").value) || "auto";
    var pwr = parseInt(($("fPower") && $("fPower").value) || "65", 10) || 65;
    var th = parseInt(($("fThreads") && $("fThreads").value) || "0", 10) || 0;
    var tries = parseInt(($("fTries") && $("fTries").value) || "0", 10) || 0;
    var stop = parseInt(($("fStopAfter") && $("fStopAfter").value) || "0", 10) || 0;
    var flags = selectionDeviceFlags(resolveSelectedDeviceIndices(), be);
    var parts = [formatBackendName(be)];
    if (!flags.cpuOnly) parts.push(String(pwr) + "%");
    if (flags.hasCpu) parts.push(th > 0 ? (formatNumber(th) + " CPU") : tr("val_auto"));
    if (tries > 0) parts.push(tr("field_tries_short") + " " + formatCompactCount(tries));
    if (stop > 0) parts.push(tr("field_stop_short") + " " + formatCompactCount(stop));
    node.textContent = parts.join(", ");
  }

  async function loadDevices(forceRefresh) {
    var seq = ++devicesSeq;
    try {
      var data = await api("GET", "/api/v1/devices" + (forceRefresh ? "?refresh=1" : ""));
      if (seq !== devicesSeq) return;
      currentDevices = data.devices || [];
      if (currentDevices.length > 0) {
        var exists = false;
        for (var i = 0; i < currentDevices.length; i++) {
          if (currentDevices[i].index === selectedProfileDeviceIdx) { exists = true; break; }
        }
        if (!exists) {
          var selIdxs = resolveSelectedDeviceIndices();
          selectedProfileDeviceIdx = selIdxs.length ? selIdxs[0] : currentDevices[0].index;
        }
      }
      // Mirror C's auto-remap for default single-device settings (device=0 with explicit cpu/opencl/cuda
      // when device 0 does not support that backend, e.g. GPU+CPU or CPU>iGPU or AMD+NVIDIA hosts).
      function remapLegacyBackendDefault(keysArr, devInputId, beSelectId) {
        if (keysArr.length || !currentDevices.length) return;
        var devEl = $(devInputId);
        var beEl = $(beSelectId);
        if (!devEl || !beEl || parseInt(devEl.value || "0", 10) !== 0) return;
        var be = String(beEl.value || "").toLowerCase();
        if (!be || be === "auto" || deviceSupportsBackend(currentDevices[0], be)) return;
        for (var ci = 0; ci < currentDevices.length; ci++) {
          if (deviceSupportsBackend(currentDevices[ci], be)) {
            devEl.value = String(currentDevices[ci].index);
            if (currentDevices[ci].device_key) keysArr.push(currentDevices[ci].device_key);
            break;
          }
        }
      }
      remapLegacyBackendDefault(selectedDeviceKeys, "fDevice", "fBackend");
      remapLegacyBackendDefault(defaultDeviceKeys, "sDevice", "sBackend");

      ensureBackendCompatibleWithSelectedDevices(true);
      ensureSettingsBackendCompatible(true);
      renderAllDevicePickers();
      renderDevicesTab();
      updateDeviceWarning();
      updateAdvancedSummary();
      updateOrbSummary();
    } catch (e) {
      if (seq !== devicesSeq) return;
      renderDevicesList(e.message);
    }
  }

  /* ==================== SMART PATTERN ENGINE (100% C-ENGINE ACCURATE) ==================== */
  function defaultTarget() {
    return {
      label: "",
      prefixes: "",
      suffixes: "",
      match: "and",
      count: 1,
      ignore_case: false,
      all_patterns: false,
      variantOverrides: {}
    };
  }

  function splitPatterns(str) {
    var raw = String(str || "").split(/[\n,]+/);
    var out = [];
    for (var i = 0; i < raw.length; i++) {
      var s = raw[i].trim();
      if (s) out.push(s);
    }
    return out;
  }

  // EN: Cyrillic transliteration matching opencl/src/pattern.c:translit_cp so Russian target names
  // EN: produce readable, safe ASCII identifiers within the 63-byte C label limit.
  // RU: Транслитерация кириллицы в паритете с opencl/src/pattern.c:translit_cp для безопасных ASCII-имён целей.
  var TRANSLIT_UPPER = [
    "A", "B", "V", "G", "D", "E", "Zh", "Z", "I", "Y", "K", "L", "M", "N", "O", "P",
    "R", "S", "T", "U", "F", "Kh", "Ts", "Ch", "Sh", "Shch", "", "Y", "", "E", "Yu", "Ya"
  ];
  var TRANSLIT_LOWER = [
    "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
    "r", "s", "t", "u", "f", "kh", "ts", "ch", "sh", "shch", "", "y", "", "e", "yu", "ya"
  ];
  var TRANSLIT_EXTRA = {
    0x0401: "Yo", 0x0451: "yo",
    0x0404: "Ye", 0x0454: "ye",
    0x0406: "I",  0x0456: "i",
    0x0407: "Yi", 0x0457: "yi",
    0x0490: "G",  0x0491: "g",
    0x040E: "U",  0x045E: "u"
  };

  function translitCyrillic(str) {
    var out = "";
    for (var i = 0; i < str.length; i++) {
      var cp = str.charCodeAt(i);
      if (cp >= 0x0410 && cp <= 0x042F) out += TRANSLIT_UPPER[cp - 0x0410];
      else if (cp >= 0x0430 && cp <= 0x044F) out += TRANSLIT_LOWER[cp - 0x0430];
      else if (TRANSLIT_EXTRA[cp] !== undefined) out += TRANSLIT_EXTRA[cp];
      else out += str.charAt(i);
    }
    return out;
  }

  function sanitizeTargetLabel(raw, fallback) {
    var s = translitCyrillic(String(raw || "").trim())
      .replace(/[^A-Za-z0-9_-]+/g, "_")
      .replace(/^[-_]+/, "")
      .replace(/_+$/, "");
    if (!/[A-Za-z0-9]/.test(s)) return fallback;
    if (s.length > 56) s = s.slice(0, 56).replace(/_+$/, "");
    if (!/[A-Za-z0-9]/.test(s)) return fallback;
    return s;
  }

  function autoLabelForTarget(t, idx) {
    var raw = String((t && t.label) || "").trim();
    if (raw) return sanitizeTargetLabel(raw, "t" + (idx + 1));
    var prefs = splitPatterns(t && t.prefixes);
    var sufs = splitPatterns(t && t.suffixes);
    var seed = (sufs[0] || prefs[0] || "").replace(/[\[\]]+/g, "");
    return sanitizeTargetLabel(seed, "t" + (idx + 1));
  }

  function isB64CharCode(c) {
    return (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || (c >= 48 && c <= 57) || c === 45 || c === 95;
  }

  function parsePatternTokens(pat, ignoreCase) {
    var slots = [];
    var rawTokens = [];
    var total = 1;
    var i = 0;
    var n = pat.length;
    while (i < n) {
      var choices = [];
      var seen = {};
      function pushChar(ch) {
        var code = ch.charCodeAt(0);
        if (!isB64CharCode(code)) return false;
        var k = ignoreCase ? ch.toLowerCase() : ch;
        if (!seen[k]) {
          seen[k] = true;
          choices.push(ch);
        }
        return true;
      }
      if (pat[i] === "[") {
        var close = pat.indexOf("]", i + 1);
        if (close === -1 || close === i + 1) return { ok: false };
        var j = i + 1;
        while (j < close) {
          if (j + 2 < close && pat[j + 1] === "-") {
            var a = pat.charCodeAt(j);
            var b = pat.charCodeAt(j + 2);
            if (a > b) return { ok: false };
            for (var c = a; c <= b; c++) {
              if (isB64CharCode(c)) pushChar(String.fromCharCode(c));
            }
            j += 3;
          } else {
            if (!pushChar(pat[j])) return { ok: false };
            j++;
          }
        }
        if (!choices.length) return { ok: false };
        rawTokens.push(pat.slice(i, close + 1));
        i = close + 1;
      } else {
        if (!pushChar(pat[i])) return { ok: false };
        rawTokens.push(pat[i]);
        i++;
      }
      slots.push(choices);
      if (slots.length > MAX_PATTERN_LEN) return { ok: false, reason: "too_long" };
      total = Math.min(total * choices.length, 1e9);
    }
    if (!slots.length) return { ok: false, reason: "syntax" };
    return { ok: true, slots: slots, rawTokens: rawTokens, total: total };
  }

  function compactCharClass(chars) {
    var seen = {};
    var uniq = [];
    for (var i = 0; i < chars.length; i++) {
      if (!seen[chars[i]]) {
        seen[chars[i]] = true;
        uniq.push(chars[i]);
      }
    }
    uniq.sort(function (a, b) { return a.charCodeAt(0) - b.charCodeAt(0); });
    if (uniq.length === 1) return uniq[0];
    var out = "";
    var idx = 0;
    while (idx < uniq.length) {
      var j = idx;
      while (j + 1 < uniq.length && uniq[j + 1].charCodeAt(0) === uniq[j].charCodeAt(0) + 1 &&
        ((/[0-9]/.test(uniq[j]) && /[0-9]/.test(uniq[j + 1])) ||
         (/[A-Z]/.test(uniq[j]) && /[A-Z]/.test(uniq[j + 1])) ||
         (/[a-z]/.test(uniq[j]) && /[a-z]/.test(uniq[j + 1])))) {
        j++;
      }
      if (j - idx >= 2) {
        out += uniq[idx] + "-" + uniq[j];
      } else {
        for (var k = idx; k <= j; k++) out += uniq[k];
      }
      idx = j + 1;
    }
    return "[" + out + "]";
  }

  function tryMergePatternSeries(patterns, ignoreCase) {
    if (patterns.length < 2) return null;
    var parsed = [];
    for (var i = 0; i < patterns.length; i++) {
      var p = parsePatternTokens(patterns[i], ignoreCase);
      if (!p.ok) return null;
      parsed.push(p);
    }
    // Check for exact duplicates first
    var uniqStrs = [];
    var seenS = {};
    for (var d = 0; d < patterns.length; d++) {
      var dk = ignoreCase ? patterns[d].toLowerCase() : patterns[d];
      if (!seenS[dk]) { seenS[dk] = true; uniqStrs.push(patterns[d]); }
    }
    if (uniqStrs.length < patterns.length) {
      return uniqStrs.join(", ");
    }

    var len = parsed[0].slots.length;
    for (var k = 1; k < parsed.length; k++) {
      if (parsed[k].slots.length !== len) return null;
    }
    function slotCompareKey(arr) {
      var norm = [];
      for (var si = 0; si < arr.length; si++) {
        norm.push(ignoreCase ? arr[si].toLowerCase() : arr[si]);
      }
      norm.sort();
      return norm.join("");
    }
    var diffPos = -1;
    for (var pos = 0; pos < len; pos++) {
      var refKey = slotCompareKey(parsed[0].slots[pos]);
      var differs = false;
      for (var m = 1; m < parsed.length; m++) {
        var curKey = slotCompareKey(parsed[m].slots[pos]);
        if (curKey !== refKey) { differs = true; break; }
      }
      if (differs) {
        if (diffPos !== -1) return null;
        diffPos = pos;
      }
    }
    if (diffPos === -1) return patterns[0];
    var allChars = [];
    for (var c = 0; c < parsed.length; c++) {
      var sc = parsed[c].slots[diffPos];
      for (var s = 0; s < sc.length; s++) allChars.push(sc[s]);
    }
    var merged = "";
    for (var outPos = 0; outPos < len; outPos++) {
      merged += (outPos === diffPos) ? compactCharClass(allChars) : parsed[0].rawTokens[outPos];
    }
    return merged;
  }

  function prefixPatternPossible(pat, ignoreCase) {
    var p = parsePatternTokens(pat, ignoreCase);
    if (!p.ok || !p.slots.length) return true;
    var first = p.slots[0];
    for (var i = 0; i < first.length; i++) {
      var ch = first[i];
      if (ignoreCase ? /^[A-Da-d]$/.test(ch) : /^[A-D]$/.test(ch)) return true;
    }
    return false;
  }

  function analyzeSmartHint(target) {
    var prefs = splitPatterns(target.prefixes);
    var sufs = splitPatterns(target.suffixes);
    var ic = !!target.ignore_case;

    // 1. Check impossible prefixes (first char after UQ/EQ must allow A-D)
    var hasImpossiblePref = false;
    var allPrefsValidForFix = true;
    for (var i = 0; i < prefs.length; i++) {
      var parsedPref = parsePatternTokens(prefs[i], ic);
      if (!parsedPref.ok) {
        allPrefsValidForFix = false;
        break;
      }
      if (!prefixPatternPossible(prefs[i], ic)) {
        if (parsedPref.slots.length + 1 > MAX_PATTERN_LEN) {
          allPrefsValidForFix = false;
          break;
        }
        hasImpossiblePref = true;
      }
    }
    if (hasImpossiblePref && allPrefsValidForFix) {
      var fixed = [];
      for (var f = 0; f < prefs.length; f++) {
        fixed.push(prefixPatternPossible(prefs[f], ic) ? prefs[f] : ("[A-D]" + prefs[f]));
      }
      var mergedFixed = tryMergePatternSeries(fixed, ic);
      var sug = mergedFixed || fixed.join(", ");
      return {
        field: "prefixes",
        suggested: sug,
        messageKey: "hint_prefix_ad_fix"
      };
    }

    // 2. Merge similar prefixes (e.g. [A-D]x, [A-D]y -> [A-D][xy], ATON, BTON, CTON, DTON -> [A-D]TON)
    if (prefs.length >= 2) {
      var mp = tryMergePatternSeries(prefs, ic);
      if (mp && mp !== String(target.prefixes || "").trim()) {
        return {
          field: "prefixes",
          suggested: mp,
          messageKey: "hint_merge_prefixes"
        };
      }
    }

    // 3. Merge similar suffixes (e.g. VIP7, VIP8, VIP9 -> VIP[7-9])
    if (sufs.length >= 2) {
      var ms = tryMergePatternSeries(sufs, ic);
      if (ms && ms !== String(target.suffixes || "").trim()) {
        return {
          field: "suffixes",
          suggested: ms,
          messageKey: "hint_merge_suffixes"
        };
      }
    }

    return null;
  }

  function expandPatternList(rawList, ignoreCase, maxVariants) {
    var parsed = [];
    var rawTotal = 0;
    for (var i = 0; i < rawList.length; i++) {
      var p = parsePatternTokens(rawList[i], ignoreCase);
      if (!p.ok) return { ok: false, reason: p.reason || "syntax", overflow: false, total: 0, items: [] };
      parsed.push(p);
      rawTotal = Math.min(rawTotal + p.total, 1e9);
    }
    if (rawTotal > maxVariants) {
      return { ok: true, overflow: true, total: rawTotal, items: [] };
    }
    var items = [];
    var seen = {};
    for (var m = 0; m < parsed.length; m++) {
      var acc = [""];
      var slots = parsed[m].slots;
      for (var s = 0; s < slots.length; s++) {
        var next = [];
        var chs = slots[s];
        for (var a = 0; a < acc.length; a++) {
          for (var b = 0; b < chs.length; b++) {
            next.push(acc[a] + chs[b]);
          }
        }
        acc = next;
      }
      for (var k = 0; k < acc.length; k++) {
        var val = acc[k];
        var dk = ignoreCase ? val.toLowerCase() : val;
        if (!seen[dk]) {
          seen[dk] = true;
          items.push(val);
        }
      }
    }
    return { ok: true, overflow: false, total: items.length, items: items };
  }

  function variantKey(kind, pref, suf, ignoreCase) {
    var p = ignoreCase ? String(pref || "").toLowerCase() : String(pref || "");
    var s = ignoreCase ? String(suf || "").toLowerCase() : String(suf || "");
    if (kind === "prefix") return "P:" + p;
    if (kind === "suffix") return "S:" + s;
    return "B:" + p + "|" + s;
  }

  function expandTargetVariants(target) {
    var prefs = Array.isArray(target.prefixes) ? target.prefixes : splitPatterns(target.prefixes);
    var sufs = Array.isArray(target.suffixes) ? target.suffixes : splitPatterns(target.suffixes);
    var ic = !!target.ignore_case;
    var match = target.match || "and";

    if (!prefs.length && !sufs.length) {
      return { ok: true, overflow: false, total: 0, variants: [] };
    }
    var pExp = prefs.length ? expandPatternList(prefs, ic, MAX_EXPAND_VARIANTS) : { ok: true, overflow: false, total: 0, items: [] };
    var sExp = sufs.length ? expandPatternList(sufs, ic, MAX_EXPAND_VARIANTS) : { ok: true, overflow: false, total: 0, items: [] };
    if (!pExp.ok || !sExp.ok) {
      return { ok: false, reason: (!pExp.ok ? pExp.reason : sExp.reason) || "syntax", overflow: false, total: 0, variants: [] };
    }

    if (prefs.length && !sufs.length) {
      if (pExp.overflow) return { ok: true, overflow: true, total: pExp.total, variants: [] };
      var pv = [];
      for (var i = 0; i < pExp.items.length; i++) {
        pv.push({ key: variantKey("prefix", pExp.items[i], "", ic), kind: "prefix", prefix: pExp.items[i], suffix: "" });
      }
      return { ok: true, overflow: false, total: pv.length, variants: pv };
    }

    if (!prefs.length && sufs.length) {
      if (sExp.overflow) return { ok: true, overflow: true, total: sExp.total, variants: [] };
      var sv = [];
      for (var j = 0; j < sExp.items.length; j++) {
        sv.push({ key: variantKey("suffix", "", sExp.items[j], ic), kind: "suffix", prefix: "", suffix: sExp.items[j] });
      }
      return { ok: true, overflow: false, total: sv.length, variants: sv };
    }

    if (match === "and") {
      if (pExp.overflow || sExp.overflow || pExp.items.length * sExp.items.length > MAX_EXPAND_VARIANTS) {
        var estTotal = Math.min((pExp.overflow ? pExp.total : pExp.items.length) * (sExp.overflow ? sExp.total : sExp.items.length), 1e9);
        return { ok: true, overflow: true, total: estTotal, variants: [] };
      }
      var bv = [];
      for (var pi = 0; pi < pExp.items.length; pi++) {
        for (var si = 0; si < sExp.items.length; si++) {
          bv.push({
            key: variantKey("both", pExp.items[pi], sExp.items[si], ic),
            kind: "both",
            prefix: pExp.items[pi],
            suffix: sExp.items[si]
          });
        }
      }
      return { ok: true, overflow: false, total: bv.length, variants: bv };
    }

    if (pExp.overflow || sExp.overflow || pExp.items.length + sExp.items.length > MAX_EXPAND_VARIANTS) {
      var orTotal = Math.min((pExp.overflow ? pExp.total : pExp.items.length) + (sExp.overflow ? sExp.total : sExp.items.length), 1e9);
      return { ok: true, overflow: true, total: orTotal, variants: [] };
    }
    var uv = [];
    for (var up = 0; up < pExp.items.length; up++) {
      uv.push({ key: variantKey("prefix", pExp.items[up], "", ic), kind: "prefix", prefix: pExp.items[up], suffix: "" });
    }
    for (var us = 0; us < sExp.items.length; us++) {
      uv.push({ key: variantKey("suffix", "", sExp.items[us], ic), kind: "suffix", prefix: "", suffix: sExp.items[us] });
    }
    return { ok: true, overflow: false, total: uv.length, variants: uv };
  }

  function getVariantOverride(target, key) {
    if (!target.variantOverrides) target.variantOverrides = {};
    return target.variantOverrides[key] || null;
  }

  function setVariantOverride(target, key, patch) {
    if (!target.variantOverrides) target.variantOverrides = {};
    var cur = target.variantOverrides[key] || { muted: false, count: null };
    if (patch.muted !== undefined) cur.muted = !!patch.muted;
    if (patch.count !== undefined) cur.count = patch.count;
    if (!cur.muted && cur.count === null) delete target.variantOverrides[key];
    else target.variantOverrides[key] = cur;
  }

  function estimateVariantPhrasesLocal(v, ignoreCase, formVal) {
    var pref = v.prefix || "";
    var suf = v.suffix || "";
    if (pref) {
      var c0 = pref.charAt(0);
      var okFirst = ignoreCase ? /^[A-Da-d]$/.test(c0) : /^[A-D]$/.test(c0);
      if (!okFirst) return { possible: false, expected: 0 };
    }
    var mult = 1;
    for (var i = 0; i < pref.length; i++) {
      var ch = pref.charAt(i);
      if (i === 0) mult *= 4;
      else if (ignoreCase && /[A-Za-z]/.test(ch)) mult *= 32;
      else mult *= 64;
    }
    for (var j = 0; j < suf.length; j++) {
      var sc = suf.charAt(j);
      if (ignoreCase && /[A-Za-z]/.test(sc)) mult *= 32;
      else mult *= 64;
    }
    if (suf && formVal === "both") {
      mult = Math.max(1, mult / 2);
    }
    return { possible: true, expected: mult };
  }

  function fillVariantPattern(node, v, formVal) {
    clearEl(node);
    var formTag = formatPrefixBase(formVal || ($("fForm") && $("fForm").value) || "uq");
    if (v.kind === "prefix") {
      node.appendChild(el("span", "base", formTag));
      node.appendChild(el("span", "hl", v.prefix));
      node.appendChild(document.createTextNode("\u00B7\u00B7\u00B7"));
    } else if (v.kind === "suffix") {
      node.appendChild(document.createTextNode("\u00B7\u00B7\u00B7"));
      node.appendChild(el("span", "hl", v.suffix));
    } else {
      node.appendChild(el("span", "base", formTag));
      node.appendChild(el("span", "hl", v.prefix));
      node.appendChild(document.createTextNode("\u00B7\u00B7\u00B7"));
      node.appendChild(el("span", "hl", v.suffix));
    }
  }

  function makeTargetPatInline(specTarget, formVal, prefixLabel) {
    var prefs = (specTarget && specTarget.prefixes) ? (Array.isArray(specTarget.prefixes) ? specTarget.prefixes : splitPatterns(specTarget.prefixes)) : [];
    var sufs = (specTarget && specTarget.suffixes) ? (Array.isArray(specTarget.suffixes) ? specTarget.suffixes : splitPatterns(specTarget.suffixes)) : [];
    var span = el("span", "pat-inline");
    var p0 = prefs[0] || "";
    var s0 = sufs[0] || "";
    var pAuto = p0 ? sanitizeTargetLabel(p0.replace(/[\[\]]+/g, ""), "") : "";
    var sAuto = s0 ? sanitizeTargetLabel(s0.replace(/[\[\]]+/g, ""), "") : "";
    var psAuto = (p0 && s0) ? sanitizeTargetLabel((p0 + "_" + s0).replace(/[\[\]]+/g, ""), "") : "";
    var dupLabel = prefixLabel && (
      prefixLabel === p0 ||
      prefixLabel === s0 ||
      (pAuto && prefixLabel === pAuto) ||
      (sAuto && prefixLabel === sAuto) ||
      (psAuto && prefixLabel === psAuto) ||
      (p0 && s0 && (prefixLabel === p0 + "..." + s0 || prefixLabel === p0 + "\u2026" + s0))
    );
    if (prefixLabel && !dupLabel) {
      span.appendChild(document.createTextNode(prefixLabel + ": "));
    }
    var formPref = formatPrefixBase(formVal || "uq");
    if (p0) {
      if (formPref) span.appendChild(el("span", "base", formPref));
      span.appendChild(el("span", "hl", p0));
    }
    span.appendChild(document.createTextNode("\u00B7\u00B7\u00B7"));
    if (s0) span.appendChild(el("span", "hl", s0));
    var extra = Math.max(0, prefs.length - 1) + Math.max(0, sufs.length - 1);
    if (extra > 0) {
      span.appendChild(el("span", "row-count-more tabular", " +" + String(extra)));
    }
    return span;
  }

  function isAnyOfAndLocked(target) {
    if (!target || target.all_patterns) return false;
    var prefs = Array.isArray(target.prefixes) ? target.prefixes : splitPatterns(target.prefixes);
    var sufs = Array.isArray(target.suffixes) ? target.suffixes : splitPatterns(target.suffixes);
    return prefs.length > 0 && sufs.length > 0 && (target.match || "and") === "and";
  }

  function hasAnyInvalidTargetSyntax() {
    for (var i = 0; i < targetsState.length; i++) {
      var t = targetsState[i];
      var prefs = splitPatterns(t.prefixes);
      var sufs = splitPatterns(t.suffixes);
      if (!prefs.length && !sufs.length) continue;
      if (!expandTargetVariants(t).ok) return true;
    }
    return false;
  }

  function hasActiveSearchPattern() {
    var formVal = ($("fForm") && $("fForm").value) || "uq";
    var foundValid = false;
    for (var i = 0; i < targetsState.length; i++) {
      var t = targetsState[i];
      var prefs = splitPatterns(t.prefixes);
      var sufs = splitPatterns(t.suffixes);
      if (!prefs.length && !sufs.length) continue;
      var exp = expandTargetVariants(t);
      if (!exp.ok) return false;
      if (exp.overflow) {
        if (!prefs.length) {
          foundValid = true;
        } else {
          for (var p = 0; p < prefs.length; p++) {
            if (prefixPatternPossible(prefs[p], !!t.ignore_case)) {
              foundValid = true;
              break;
            }
          }
        }
        continue;
      }
      var multi = exp.variants.length > 1;
      var lockMute = isAnyOfAndLocked(t);
      for (var v = 0; v < exp.variants.length; v++) {
        var ov = (multi && !lockMute) ? getVariantOverride(t, exp.variants[v].key) : null;
        if (ov && (ov.muted || ov.count === 0)) continue;
        if (estimateVariantPhrasesLocal(exp.variants[v], !!t.ignore_case, formVal).possible) {
          foundValid = true;
          break;
        }
      }
    }
    return foundValid;
  }

  /* ==================== UNIFIED VARIANTS INSPECTOR (SEARCH / LIVE / HISTORY) ==================== */
  function renderVariantsInspector(container, opts) {
    clearEl(container);
    var scope = opts.scope || "search";
    var target = opts.target;
    var editable = !!opts.editable;
    var formVal = opts.form || ($("fForm") && $("fForm").value) || "uq";
    var estRate = opts.rate || 0;
    if (!estRate && scope === "search") {
      estRate = (lastEstimateRes && lastEstimateRes.estimate && lastEstimateRes.estimate.rate > 0)
        ? lastEstimateRes.estimate.rate
        : totalSelectedEstimatedRate();
    }

    var stateRef = inspectorState[scope] || (inspectorState[scope] = { query: "", page: 1 });
    var box = el("div", "inspector-box");
    container.appendChild(box);

    if (!target) {
      box.appendChild(makeEmptyState("variants_empty_hint"));
      return;
    }

    var exp = expandTargetVariants(target);
    var multi = !exp.overflow && exp.variants.length > 1;
    var lockAnyAndMute = editable && isAnyOfAndLocked(target);

    // Open section header: Title + active count tag + (i) on left, inline summary on right (no footer box!)
    var head = el("div", "sec-head");
    var leftG = el("div", "sec-title");
    var titleSp = el("span", "", tr("variants_title"));
    titleSp.setAttribute("data-i18n", "variants_title");
    leftG.appendChild(titleSp);

    var activeKeysTop = (!editable && opts.activeVariantKeys) ? opts.activeVariantKeys : null;
    var activeCount = 0;
    var totalVariantsShown = 0;
    for (var ac = 0; ac < exp.variants.length; ac++) {
      if (activeKeysTop && !activeKeysTop[exp.variants[ac].key]) continue;
      totalVariantsShown++;
      var ov0 = (editable && multi && !lockAnyAndMute) ? getVariantOverride(target, exp.variants[ac].key) : null;
      if (!ov0 || (!ov0.muted && ov0.count !== 0)) activeCount++;
    }

    if (exp.overflow) {
      leftG.appendChild(el("span", "variants-count tabular", formatNumber(exp.total)));
    } else if (totalVariantsShown > 0) {
      var cTxt = activeCount === totalVariantsShown
        ? String(totalVariantsShown)
        : (String(activeCount) + " / " + String(totalVariantsShown));
      leftG.appendChild(el("span", "variants-count tabular", cTxt));
    }
    if (!editable && target.ignore_case) leftG.appendChild(el("span", "tag", "Aa"));
    if (editable) leftG.appendChild(makeInfoBtn("target_variants"));
    head.appendChild(leftG);

    if (editable) {
      var sumNode = el("div", "inspector-summary tabular");
      sumNode.setAttribute("data-target-summary-idx", String(opts.targetIdx));
      fillInspectorSummary(sumNode, opts.targetIdx, estRate);
      head.appendChild(sumNode);
    } else {
      var localComb = (!target.all_patterns && opts.expected > 0)
        ? opts.expected
        : computeLocalCombinedExpected(exp, target, formVal, opts.variantProgress, opts.activeVariantKeys);
      if (localComb > 0) {
        var roSumNode = el("div", "inspector-summary tabular");
        if (scope === "live") roSumNode.setAttribute("data-live-summary-expected", String(localComb));
        fillReadOnlyInspectorSummary(roSumNode, localComb, estRate);
        head.appendChild(roSumNode);
      }
    }
    box.appendChild(head);

    if (!exp.ok) {
      var errKey = exp.reason === "too_long" ? "variants_too_long_error" : "variants_syntax_error";
      box.appendChild(el("div", "banner error", tr(errKey, { max: MAX_PATTERN_LEN })));
      return;
    }

    if (!exp.overflow && exp.variants.length === 0) {
      box.appendChild(makeEmptyState("variants_empty_hint"));
      return;
    }

    if (exp.overflow) {
      box.appendChild(el("div", "banner warn", tr("variants_overflow", { n: formatNumber(exp.total) })));
      return;
    }

    // Filter input (shown when > 5 variants or user already typed a query)
    var listHost = el("div", "inspector-list");
    var pagerHost = el("div", "inspector-pager hidden");

    if (exp.variants.length > VARIANTS_PAGE_SIZE || stateRef.query) {
      var sw = el("div", "input-search-wrap");
      sw.appendChild(svgIcon("ic-search", "ic ic-sm input-search-ic"));
      var fInp = el("input", "input pill");
      fInp.type = "text";
      fInp.value = stateRef.query;
      fInp.setAttribute("data-i18n-placeholder", "variants_search_ph");
      fInp.placeholder = tr("variants_search_ph");
      fInp.setAttribute("data-i18n-aria", "variants_search_ph");
      fInp.setAttribute("aria-label", tr("variants_search_ph"));
      fInp.addEventListener("input", function () {
        stateRef.query = fInp.value;
        stateRef.page = 1;
        renderVariantPage();
      });
      sw.appendChild(fInp);
      box.appendChild(sw);
    }

    box.appendChild(listHost);
    box.appendChild(pagerHost);

    var baseCount = (target.count && target.count > 0) ? target.count : 1;

    function renderVariantPage() {
      clearEl(listHost);
      clearEl(pagerHost);
      if (editable && activeCount === 0 && exp.variants.length > 0) {
        listHost.appendChild(el("div", "banner warn", tr("variants_all_muted")));
      }
      var activeKeys = (!editable && opts.activeVariantKeys) ? opts.activeVariantKeys : null;
      var q = String(stateRef.query || "").trim().toLowerCase();
      var filtered = [];
      for (var i = 0; i < exp.variants.length; i++) {
        var v = exp.variants[i];
        if (activeKeys && !activeKeys[v.key]) continue;
        var hay = (v.prefix + " " + v.suffix).toLowerCase();
        if (!q || hay.indexOf(q) >= 0) filtered.push(v);
      }

      if (!filtered.length) {
        listHost.appendChild(makeEmptyState("variants_no_match"));
        pagerHost.classList.add("hidden");
        return;
      }

      var totalPages = Math.max(1, Math.ceil(filtered.length / VARIANTS_PAGE_SIZE));
      if (stateRef.page > totalPages) stateRef.page = totalPages;
      if (stateRef.page < 1) stateRef.page = 1;
      var start = (stateRef.page - 1) * VARIANTS_PAGE_SIZE;
      var end = Math.min(filtered.length, start + VARIANTS_PAGE_SIZE);

      for (var j = start; j < end; j++) {
        (function (v) {
          var ov = (editable && multi && !lockAnyAndMute) ? getVariantOverride(target, v.key) : null;
          var isMuted = editable && multi && !lockAnyAndMute && !!(ov && (ov.muted || ov.count === 0));
          var effCount = isMuted ? 0 : ((ov && ov.count != null && ov.count > 0) ? ov.count : baseCount);
          var isCustomCount = editable && !isMuted && !!(ov && ov.count != null && ov.count !== baseCount);
          var vEst = estimateVariantPhrasesLocal(v, !!target.ignore_case, formVal);
          var vp = (!editable && opts.variantProgress && opts.variantProgress[v.key]) ? opts.variantProgress[v.key] : null;
          var isDoneVar = !!(vp && vp.done);
          if (vp && vp.count > 0) effCount = vp.count;

          var row = el("div", "variant-row" + (isMuted ? " is-muted" : "") + (isDoneVar ? " is-done" : "") + (!vEst.possible ? " is-impossible" : ""));
          var patEl = el("div", "variant-pattern");
          fillVariantPattern(patEl, v, formVal);
          row.appendChild(patEl);

          var right = el("div", "variant-right");
          var estSpan = null;
          function fillRowEst(countForRow, rateForRow) {
            if (!estSpan) return;
            clearEl(estSpan);
            var mc = (target.all_patterns || !multi) ? Math.max(1, countForRow) : 1;
            var ewc = vEst.expected * mc;
            estSpan.setAttribute("data-variant-expected", String(ewc));
            if (rateForRow > 0) {
              estSpan.appendChild(el("strong", "", "~" + formatDuration(ewc / rateForRow)));
              estSpan.appendChild(el("span", "", formatCompactCount(ewc)));
            } else {
              estSpan.appendChild(el("span", "", "~" + formatCompactCount(ewc) + " " + tr("unit_phrases")));
            }
            estSpan.title = (ewc >= 1e15 ? formatCompactCount(ewc) : formatNumber(ewc)) + " " + tr("unit_phrases");
          }
          if (isDoneVar) {
            var doneNode = buildTargetProgressNode({ hits: vp.hits, count: vp.countStr || String(effCount || 1), done: true }, true);
            right.appendChild(doneNode);
          } else if (!vEst.possible) {
            right.appendChild(el("span", "tag danger", tr("estimate_impossible_short")));
          } else {
            estSpan = el("span", "variant-est tabular");
            estSpan.setAttribute("data-variant-est-key", v.key);
            var remCount = (vp && vp.count > 1 && vp.hits > 0 && vp.hits < vp.count) ? (vp.count - vp.hits) : effCount;
            fillRowEst(remCount, estRate);
            right.appendChild(estSpan);
            if (vp && vp.count > 1) {
              right.appendChild(buildTargetProgressNode({ hits: vp.hits, count: vp.countStr || String(vp.count), done: false }, true));
            }
          }

          if (editable && multi && target.all_patterns) {
            var st = makeStepper(effCount, 0, 10000, 1, "aria_variant_count", function (n) {
              clearEstimateState();
              if (n === 0) {
                setVariantOverride(target, v.key, { muted: true, count: 0 });
                renderVariantsInspector(container, opts);
                renderTargetsList();
                updateOrbSummary();
              } else {
                var wasMuted = isMuted;
                setVariantOverride(target, v.key, { muted: false, count: n === baseCount ? null : n });
                if (wasMuted) {
                  renderVariantsInspector(container, opts);
                  renderTargetsList();
                  updateOrbSummary();
                } else {
                  st.classList.toggle("is-custom", n !== baseCount);
                  var curRate = (lastEstimateRes && lastEstimateRes.estimate && lastEstimateRes.estimate.rate > 0)
                    ? lastEstimateRes.estimate.rate : totalSelectedEstimatedRate();
                  fillRowEst(n, curRate);
                  var sumNodeNow = container.querySelector("[data-target-summary-idx]");
                  if (sumNodeNow) fillInspectorSummary(sumNodeNow, opts.targetIdx, curRate);
                }
              }
              scheduleEstimate();
            });
            st.classList.add("compact");
            if (isCustomCount) st.classList.add("is-custom");
            right.appendChild(st);
          }

          if (editable && multi && !target.all_patterns) {
            var muteBtn = el("button", "icon-btn xs");
            muteBtn.type = "button";
            if (lockAnyAndMute) {
              muteBtn.disabled = true;
              muteBtn.setAttribute("aria-pressed", "false");
              muteBtn.setAttribute("aria-label", tr("variants_and_mute_disabled"));
              muteBtn.title = tr("variants_and_mute_disabled");
              muteBtn.appendChild(svgIcon("ic-eye", "ic ic-xs"));
            } else {
              muteBtn.setAttribute("aria-pressed", String(isMuted));
              var ariaKey = isMuted ? "aria_unmute_variant" : "aria_mute_variant";
              muteBtn.setAttribute("aria-label", tr(ariaKey));
              muteBtn.title = tr(ariaKey);
              muteBtn.appendChild(svgIcon(isMuted ? "ic-eye-off" : "ic-eye", "ic ic-xs"));
              muteBtn.addEventListener("click", function () {
                clearEstimateState();
                if (isMuted) setVariantOverride(target, v.key, { muted: false, count: null });
                else setVariantOverride(target, v.key, { muted: true, count: 0 });
                renderVariantsInspector(container, opts);
                renderTargetsList();
                updateOrbSummary();
                scheduleEstimate();
              });
            }
            right.appendChild(muteBtn);
          }

          row.appendChild(right);
          listHost.appendChild(row);
        })(filtered[j]);
      }

      if (totalPages > 1) {
        pagerHost.classList.remove("hidden");
        var prevBtn = el("button", "pill-btn sm");
        prevBtn.type = "button";
        prevBtn.disabled = stateRef.page <= 1;
        prevBtn.appendChild(svgIcon("ic-chevron-left", "ic ic-xs"));
        prevBtn.appendChild(el("span", "", tr("btn_prev")));
        prevBtn.addEventListener("click", function () {
          if (stateRef.page > 1) { stateRef.page--; renderVariantPage(); }
        });

        var info = el("span", "row-sub tabular",
          tr("pager_info", { page: stateRef.page, pages: totalPages, total: formatNumber(filtered.length) }));

        var nextBtn = el("button", "pill-btn sm");
        nextBtn.type = "button";
        nextBtn.disabled = stateRef.page >= totalPages;
        nextBtn.appendChild(el("span", "", tr("btn_next")));
        nextBtn.appendChild(svgIcon("ic-chevron-right", "ic ic-xs"));
        nextBtn.addEventListener("click", function () {
          if (stateRef.page < totalPages) { stateRef.page++; renderVariantPage(); }
        });

        pagerHost.appendChild(prevBtn);
        pagerHost.appendChild(info);
        pagerHost.appendChild(nextBtn);
      } else {
        pagerHost.classList.add("hidden");
      }
    }

    renderVariantPage();
  }

  function approxErf(x) {
    var sign = x < 0 ? -1 : 1;
    var ax = Math.abs(x);
    var t = 1 / (1 + 0.3275911 * ax);
    var y = 1 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * Math.exp(-ax * ax);
    return sign * y;
  }

  function gammaCdf(c, x) {
    if (x <= 0) return 0;
    if (c <= 1) return 1 - Math.exp(-x);
    if (c <= 32) {
      if (x > c + 35 * Math.sqrt(c)) return 1;
      var term = 1;
      var sum = 1;
      for (var r = 1; r < c; r++) {
        term *= x / r;
        sum += term;
        if (!isFinite(sum)) return 1;
      }
      var surv = Math.exp(-x) * sum;
      if (surv <= 0) return 1;
      if (surv >= 1) return 0;
      return 1 - surv;
    }
    // Wilson-Hilferty normal approximation for Gamma(c, 1) when c > 32
    var inv9c = 1 / (9 * c);
    var z = (Math.pow(x / c, 1 / 3) - (1 - inv9c)) / Math.sqrt(inv9c);
    var p = 0.5 * (1 + approxErf(z * Math.SQRT1_2));
    return p < 0 ? 0 : (p > 1 ? 1 : p);
  }

  // EN: Expected time E[max_i T_i] for independent Gamma(c_i, 1/E_i) completion times via
  // EN: numerical integration of 1 - prod_i F_i(t) over u = t / (t + S) in (0, 1).
  // RU: Ожидаемое время E[max_i T_i] для независимых Gamma(c_i, 1/E_i) через численное интегрирование.
  function estimateAllVariantsExpected(items) {
    if (!items || !items.length) return 0;
    var entries = [];
    var maxMu = 0;
    for (var i = 0; i < items.length; i++) {
      var it = items[i];
      var e = (typeof it === "number") ? it : (it && it.expected);
      var c = (typeof it === "number") ? 1 : Math.max(1, (it && it.count) || 1);
      if (e > 0 && isFinite(e)) {
        var mu = e * c;
        entries.push({ e: e, c: c });
        if (mu > maxMu) maxMu = mu;
      }
    }
    if (!entries.length) return 0;
    if (entries.length === 1) return entries[0].e * entries[0].c;
    var steps = 64;
    var du = 1 / steps;
    var total = 0;
    for (var s = 0; s < steps; s++) {
      var u = (s + 0.5) * du;
      var oneMinusU = 1 - u;
      var t = maxMu * u / oneMinusU;
      var prod = 1;
      for (var j = 0; j < entries.length; j++) {
        prod *= gammaCdf(entries[j].c, t / entries[j].e);
        if (prod < 1e-12) { prod = 0; break; }
      }
      total += (1 - prod) * (maxMu / (oneMinusU * oneMinusU)) * du;
    }
    return Math.max(maxMu, total);
  }

  function computeLocalCombinedExpected(exp, target, formVal, variantProgress, activeVariantKeys) {
    if (!exp || !exp.ok || exp.overflow || !exp.variants || !exp.variants.length) return 0;
    var baseCount = (target && target.count > 0) ? target.count : 1;
    var ic = !!(target && target.ignore_case);
    var allPat = !!(target && target.all_patterns);
    var lockMute = isAnyOfAndLocked(target);
    if (allPat) {
      var items = [];
      for (var i = 0; i < exp.variants.length; i++) {
        var v = exp.variants[i];
        if (activeVariantKeys && !activeVariantKeys[v.key]) continue;
        var ov = (target && target.variantOverrides) ? getVariantOverride(target, v.key) : null;
        if (ov && (ov.muted || ov.count === 0)) continue;
        var vp = (variantProgress && variantProgress[v.key]) ? variantProgress[v.key] : null;
        if (vp && vp.done) continue;
        var c = (ov && ov.count != null && ov.count > 0) ? ov.count : ((vp && vp.count > 0) ? vp.count : baseCount);
        if (vp && vp.hits > 0 && vp.hits < c) c = c - vp.hits;
        var ve = estimateVariantPhrasesLocal(v, ic, formVal);
        if (ve.possible && ve.expected > 0) items.push({ expected: ve.expected, count: c });
      }
      return estimateAllVariantsExpected(items);
    }
    var rateSum = 0;
    for (var j = 0; j < exp.variants.length; j++) {
      var v2 = exp.variants[j];
      if (activeVariantKeys && !activeVariantKeys[v2.key]) continue;
      var ov2 = (!lockMute && target && target.variantOverrides) ? getVariantOverride(target, v2.key) : null;
      if (ov2 && (ov2.muted || ov2.count === 0)) continue;
      var v2e = estimateVariantPhrasesLocal(v2, ic, formVal);
      if (v2e.possible && v2e.expected > 0) rateSum += 1 / v2e.expected;
    }
    return rateSum > 0 ? (baseCount / rateSum) : 0;
  }

  function fillReadOnlyInspectorSummary(sumNode, expectedPhrases, rate) {
    clearEl(sumNode);
    if (!(expectedPhrases > 0)) return;
    if (rate > 0) {
      sumNode.appendChild(el("span", "", "~" + formatCompactCount(expectedPhrases) + " " + tr("unit_phrases")));
      sumNode.appendChild(el("strong", "", "~" + formatDuration(expectedPhrases / rate)));
    } else {
      sumNode.appendChild(el("strong", "", "~" + formatCompactCount(expectedPhrases) + " " + tr("unit_phrases")));
    }
  }

  function fillInspectorSummary(sumNode, targetIdx, fallbackRate) {
    clearEl(sumNode);
    var uiT = targetsState[targetIdx] || null;
    if (lastEstimateRes && lastEstimateRes.error) {
      sumNode.appendChild(el("span", "danger-txt", lastEstimateRes.error));
      return;
    }
    var formVal = ($("fForm") && $("fForm").value) || "uq";
    if (!lastEstimateRes) {
      if (!uiT) return;
      var localExp0 = expandTargetVariants(uiT);
      if (!localExp0.ok || localExp0.overflow || !localExp0.variants.length) return;
      var localComb0 = computeLocalCombinedExpected(localExp0, uiT, formVal);
      if (!(localComb0 > 0)) return;
      if (fallbackRate > 0) {
        sumNode.appendChild(el("span", "", "~" + formatCompactCount(localComb0) + " " + tr("unit_phrases")));
        sumNode.appendChild(el("strong", "", "~" + formatDuration(localComb0 / fallbackRate)));
      } else {
        sumNode.appendChild(el("strong", "", "~" + formatCompactCount(localComb0) + " " + tr("unit_phrases")));
        sumNode.appendChild(el("span", "muted", tr("estimate_unknown_speed")));
      }
      return;
    }
    var est = lastEstimateRes.estimate || { quality: "unknown" };
    var comb = null;
    if (uiT && uiT.all_patterns) {
      var items = [];
      if (lastEstimateRes.targets && lastEstimateMeta.length === lastEstimateRes.targets.length) {
        var matchedChild = 0;
        for (var ak = 0; ak < lastEstimateRes.targets.length; ak++) {
          if (lastEstimateMeta[ak].uiTargetIdx !== targetIdx) continue;
          matchedChild++;
          var art = lastEstimateRes.targets[ak];
          var ac = (lastEstimateMeta[ak].count > 0) ? lastEstimateMeta[ak].count : 1;
          if (art && art.possible && art.expected > 0) items.push({ expected: art.expected, count: ac });
        }
        if (matchedChild >= 1 && items.length) {
          comb = estimateAllVariantsExpected(items);
        }
      }
      if (comb === null) {
        var localExp = computeLocalCombinedExpected(expandTargetVariants(uiT), uiT, formVal);
        if (localExp > 0) comb = localExp;
      }
    }
    if (comb === null) {
      if (targetsState.length <= 1) {
        comb = lastEstimateRes.combined_expected;
      } else if (lastEstimateRes.targets && lastEstimateMeta.length === lastEstimateRes.targets.length) {
        var rateSum = 0;
        var matchedAny = false;
        for (var k = 0; k < lastEstimateRes.targets.length; k++) {
          if (lastEstimateMeta[k].uiTargetIdx !== targetIdx) continue;
          matchedAny = true;
          var rt = lastEstimateRes.targets[k];
          if (rt && rt.possible && rt.expected > 0) rateSum += 1 / rt.expected;
        }
        if (matchedAny && rateSum > 0) comb = 1 / rateSum;
      }
      if (comb !== null && comb !== undefined && uiT && !uiT.all_patterns) {
        comb = comb * Math.max(1, uiT.count || 1);
      }
    }
    if (comb === null || comb === undefined) return;
    var effRate = (est.quality !== "unknown" && est.rate > 0) ? est.rate : (fallbackRate || 0);
    if (effRate > 0) {
      var sec = comb / effRate;
      sumNode.appendChild(el("span", "", "~" + formatCompactCount(comb) + " " + tr("unit_phrases")));
      sumNode.appendChild(el("strong", "", "~" + formatDuration(sec)));
    } else {
      sumNode.appendChild(el("strong", "", "~" + formatCompactCount(comb) + " " + tr("unit_phrases")));
      sumNode.appendChild(el("span", "muted", tr("estimate_unknown_speed")));
    }
  }

  /* ==================== TARGETS LIST (LEFT PANE) & EDITOR (RIGHT PANE) ==================== */
  function renderTargetsList() {
    var box = $("targetsList");
    if (!box) return;
    clearEl(box);
    if (selectedTargetIdx >= targetsState.length) selectedTargetIdx = Math.max(0, targetsState.length - 1);
    var formVal = ($("fForm") && $("fForm").value) || "uq";

    for (var i = 0; i < targetsState.length; i++) {
      (function (idx) {
        var t = targetsState[idx];
        var isSel = idx === selectedTargetIdx;
        var exp = expandTargetVariants(t);
        var prefs = splitPatterns(t.prefixes);
        var sufs = splitPatterns(t.suffixes);

        var hasDel = targetsState.length > 1;
        var row = el("div", "capsule-row compact target-list-row" + (isSel ? " selected" : "") + (hasDel ? "" : " no-delete"));
        row.setAttribute("data-target-row-idx", String(idx));

        var pickBtn = el("button", "target-row-select");
        pickBtn.type = "button";
        pickBtn.setAttribute("aria-pressed", String(isSel));

        var left = el("div", "row-main");
        var title = el("div", "row-title");
        var listTitleSpan = el("span", "", t.label || autoLabelForTarget(t, idx));
        listTitleSpan.setAttribute("data-target-list-title", String(idx));
        title.appendChild(listTitleSpan);
        left.appendChild(title);

        var subTxt = "";
        var hasPatText = false;
        if (prefs.length && sufs.length) {
          var pPart = formatPrefixBase(formVal) + prefs[0] + (prefs.length > 1 ? (" +" + (prefs.length - 1)) : "");
          var sPart = sufs[0] + (sufs.length > 1 ? (" +" + (sufs.length - 1)) : "");
          subTxt = pPart + "\u00B7\u00B7\u00B7" + sPart;
          hasPatText = true;
        } else if (prefs.length) {
          subTxt = formatPrefixBase(formVal) + prefs.join(", ") + "\u00B7\u00B7\u00B7";
          hasPatText = true;
        } else if (sufs.length) {
          subTxt = "\u00B7\u00B7\u00B7" + sufs.join(", ");
          hasPatText = true;
        } else {
          subTxt = tr("target_empty_sub");
        }
        left.appendChild(el("div", hasPatText ? "row-sub mono" : "row-sub", subTxt));
        pickBtn.appendChild(left);

        var right = el("div", "row-right");
        if (exp.total > 0) {
          right.appendChild(el("span", "row-val tabular", tr("estimate_variants_toggle", { n: formatCompactCount(exp.total) })));
        }
        right.appendChild(svgIcon("ic-chevron-right", "ic ic-xs row-chev"));
        pickBtn.appendChild(right);
        pickBtn.addEventListener("click", function () {
          if (selectedTargetIdx === idx) return;
          selectedTargetIdx = idx;
          inspectorState.search.query = "";
          inspectorState.search.page = 1;
          var rows = box.querySelectorAll("[data-target-row-idx]");
          for (var ri = 0; ri < rows.length; ri++) {
            var isRowSel = rows[ri].getAttribute("data-target-row-idx") === String(idx);
            rows[ri].classList.toggle("selected", isRowSel);
            var pb = rows[ri].querySelector(".target-row-select");
            if (pb) pb.setAttribute("aria-pressed", String(isRowSel));
          }
          renderSelectedTargetEditor();
        });
        row.appendChild(pickBtn);

        if (hasDel) {
          var actsWrap = el("div", "target-row-actions");
          var delBtn = el("button", "icon-btn xs danger");
          delBtn.type = "button";
          delBtn.setAttribute("aria-label", tr("btn_remove_target"));
          delBtn.title = tr("btn_remove_target");
          delBtn.appendChild(svgIcon("ic-trash", "ic ic-xs"));
          delBtn.addEventListener("click", function (ev) {
            ev.stopPropagation();
            targetsState.splice(idx, 1);
            if (selectedTargetIdx >= targetsState.length) selectedTargetIdx = Math.max(0, targetsState.length - 1);
            inspectorState.search.page = 1;
            clearEstimateState();
            renderTargetsList();
            renderSelectedTargetEditor();
            updateOrbSummary();
            scheduleEstimate();
          });
          actsWrap.appendChild(delBtn);
          row.appendChild(actsWrap);
        }
        box.appendChild(row);
      })(i);
    }
  }

  function renderSelectedTargetEditor() {
    var pane = $("targetEditorPane");
    if (!pane) return;
    clearEl(pane);
    if (!targetsState.length) targetsState = [defaultTarget()];
    if (selectedTargetIdx >= targetsState.length) selectedTargetIdx = 0;

    var idx = selectedTargetIdx;
    var t = targetsState[idx];

    // Open Header directly on #000000: Inline-editable Target Title (36px fixed slot, 0px shift)
    var head = el("div", "sec-head");
    var titleSlot = el("div", "target-title-slot");

    var titleBtn = el("button", "sec-title-lg target-title-btn");
    titleBtn.type = "button";
    titleBtn.setAttribute("data-target-title-btn", "1");
    titleBtn.setAttribute("data-i18n-title", "aria_rename_target");
    titleBtn.title = tr("aria_rename_target");

    var initDisplayTitle = t.label || autoLabelForTarget(t, idx);
    titleBtn.setAttribute("aria-label", initDisplayTitle + " \u2014 " + tr("aria_rename_target"));

    var titleSpan = el("span", "target-title-text", initDisplayTitle);
    titleSpan.setAttribute("data-target-header-title", "1");
    titleBtn.appendChild(titleSpan);

    var editIc = el("span", "target-edit-ic");
    editIc.setAttribute("aria-hidden", "true");
    editIc.appendChild(svgIcon("ic-edit", "ic ic-xs"));
    titleBtn.appendChild(editIc);

    var titleInput = el("input", "input target-title-input hidden");
    titleInput.type = "text";
    titleInput.maxLength = 63;
    titleInput.setAttribute("data-i18n-placeholder", "target_label_auto_ph");
    titleInput.placeholder = tr("target_label_auto_ph");
    titleInput.setAttribute("data-i18n-aria", "target_label");
    titleInput.setAttribute("aria-label", tr("target_label"));

    var renameInitialShown = "";
    var renameCancelled = false;

    function syncTitleDisplay() {
      var curDisplay = t.label || autoLabelForTarget(t, idx);
      titleSpan.textContent = curDisplay;
      titleBtn.setAttribute("aria-label", curDisplay + " \u2014 " + tr("aria_rename_target"));
      var listTitle = document.querySelector('[data-target-list-title="' + idx + '"]');
      if (listTitle) listTitle.textContent = curDisplay;
    }

    function startInlineRename() {
      renameInitialShown = t.label || autoLabelForTarget(t, idx);
      renameCancelled = false;
      titleInput.value = renameInitialShown;
      titleBtn.classList.add("hidden");
      titleInput.classList.remove("hidden");
      try {
        titleInput.focus();
        titleInput.select();
      } catch (e) {}
    }

    function finishInlineRename(save) {
      if (titleInput.classList.contains("hidden")) return;
      if (save) {
        var raw = String(titleInput.value || "").trim();
        var prevLabel = t.label;
        if (!raw) {
          t.label = "";
        } else if (raw === renameInitialShown && !t.label) {
          t.label = "";
        } else {
          t.label = raw;
        }
        syncTitleDisplay();
        if (t.label !== prevLabel) {
          scheduleEstimate();
        }
      }
      titleInput.classList.add("hidden");
      titleBtn.classList.remove("hidden");
    }

    titleBtn.addEventListener("click", startInlineRename);
    titleInput.addEventListener("keydown", function (ev) {
      if (ev.key === "Enter") {
        ev.preventDefault();
        finishInlineRename(true);
        try { titleBtn.focus(); } catch (e) {}
      } else if (ev.key === "Escape") {
        ev.preventDefault();
        ev.stopPropagation();
        renameCancelled = true;
        finishInlineRename(false);
        try { titleBtn.focus(); } catch (e) {}
      }
    });
    titleInput.addEventListener("blur", function () {
      if (renameCancelled) {
        renameCancelled = false;
        return;
      }
      finishInlineRename(true);
    });

    titleSlot.appendChild(titleBtn);
    titleSlot.appendChild(titleInput);
    head.appendChild(titleSlot);
    pane.appendChild(head);

    // Prefix, Suffix & Count in 3-column grid (1fr 1fr auto, wraps cleanly on narrow panes)
    var grid = el("div", "target-editor-grid");

    var prefField = el("div", "field");
    var prefHead = el("div", "field-head");
    var prefCap = el("span", "field-caption");
    var prefSp = el("span", "", tr("target_prefixes"));
    prefSp.setAttribute("data-i18n", "target_prefixes");
    prefCap.appendChild(prefSp);
    prefCap.appendChild(makeInfoBtn("target_prefixes"));
    prefHead.appendChild(prefCap);
    prefField.appendChild(prefHead);

    var inpPref = el("input", "input mono");
    inpPref.type = "text";
    inpPref.value = t.prefixes;
    inpPref.placeholder = "[A-D]TON";
    inpPref.setAttribute("data-i18n-aria", "target_prefixes");
    inpPref.setAttribute("aria-label", tr("target_prefixes"));
    prefField.appendChild(inpPref);
    grid.appendChild(prefField);

    var sufField = el("div", "field");
    var sufHead = el("div", "field-head");
    var sufCap = el("span", "field-caption");
    var sufSp = el("span", "", tr("target_suffixes"));
    sufSp.setAttribute("data-i18n", "target_suffixes");
    sufCap.appendChild(sufSp);
    sufCap.appendChild(makeInfoBtn("target_suffixes"));
    sufHead.appendChild(sufCap);
    sufField.appendChild(sufHead);

    var inpSuf = el("input", "input mono");
    inpSuf.type = "text";
    inpSuf.value = t.suffixes;
    inpSuf.placeholder = "VIP[7-9], GRAM";
    inpSuf.setAttribute("data-i18n-aria", "target_suffixes");
    inpSuf.setAttribute("aria-label", tr("target_suffixes"));
    sufField.appendChild(inpSuf);
    grid.appendChild(sufField);

    var cntField = el("div", "field target-count-field");
    var cntHead = el("div", "field-head");
    var cntLbl = el("span", "field-caption", tr("target_count"));
    cntLbl.setAttribute("data-i18n", "target_count");
    cntHead.appendChild(cntLbl);
    cntField.appendChild(cntHead);

    var cntStepper = makeStepper(t.count || 1, 1, 10000, 1, "target_count", function (n) {
      t.count = n;
      clearEstimateState();
      updateVariantsAndHints();
      scheduleEstimate();
    });
    cntStepper.classList.add("field-stepper");
    cntField.appendChild(cntStepper);
    grid.appendChild(cntField);
    pane.appendChild(grid);

    // Smart Hint Host right beneath Prefix/Suffix/Count
    var hintHost = el("div", "");
    pane.appendChild(hintHost);

    // Open Toggles Row directly on #000000 (no wrapping gray box):
    // Ignore case + fixed Any of/Per variant + fixed AND/OR
    var togglesRow = el("div", "target-toggles-row");

    var icItem = el("div", "target-ctrl-item");
    var icLbl = el("span", "field-caption", tr("target_ignore_case"));
    icLbl.setAttribute("data-i18n", "target_ignore_case");
    icItem.appendChild(icLbl);
    icItem.appendChild(makeSwitch(t.ignore_case, "target_ignore_case", function (v) {
      t.ignore_case = v;
      clearEstimateState();
      updateVariantsAndHints();
      renderTargetsList();
      updateOrbSummary();
      scheduleEstimate();
    }));
    togglesRow.appendChild(icItem);

    var modeSeg = el("div", "seg-control");
    var anyBtn = el("button", "seg-opt" + (!t.all_patterns ? " active" : ""), tr("variants_mode_any"));
    anyBtn.type = "button";
    anyBtn.setAttribute("data-i18n", "variants_mode_any");
    anyBtn.setAttribute("data-label", tr("variants_mode_any"));
    anyBtn.setAttribute("aria-pressed", String(!t.all_patterns));
    var eachBtn = el("button", "seg-opt" + (t.all_patterns ? " active" : ""), tr("variants_mode_each"));
    eachBtn.type = "button";
    eachBtn.setAttribute("data-i18n", "variants_mode_each");
    eachBtn.setAttribute("data-label", tr("variants_mode_each"));
    eachBtn.setAttribute("aria-pressed", String(!!t.all_patterns));
    anyBtn.addEventListener("click", function () {
      if (anyBtn.disabled || !t.all_patterns) return;
      t.all_patterns = false;
      clearEstimateState();
      anyBtn.classList.add("active");
      anyBtn.setAttribute("aria-pressed", "true");
      eachBtn.classList.remove("active");
      eachBtn.setAttribute("aria-pressed", "false");
      updateVariantsAndHints();
      renderTargetsList();
      updateOrbSummary();
      scheduleEstimate();
    });
    eachBtn.addEventListener("click", function () {
      if (eachBtn.disabled || t.all_patterns) return;
      t.all_patterns = true;
      clearEstimateState();
      eachBtn.classList.add("active");
      eachBtn.setAttribute("aria-pressed", "true");
      anyBtn.classList.remove("active");
      anyBtn.setAttribute("aria-pressed", "false");
      updateVariantsAndHints();
      renderTargetsList();
      updateOrbSummary();
      scheduleEstimate();
    });
    modeSeg.appendChild(anyBtn);
    modeSeg.appendChild(eachBtn);
    togglesRow.appendChild(modeSeg);

    // Fixed AND / OR segmented control — NEVER hides, explicitly disabled when <2 fields filled
    var matchItem = el("div", "target-ctrl-item");
    var matchLbl = el("span", "field-caption");
    var mSp = el("span", "", tr("target_match"));
    mSp.setAttribute("data-i18n", "target_match");
    matchLbl.appendChild(mSp);
    matchLbl.appendChild(makeInfoBtn("target_match"));
    matchItem.appendChild(matchLbl);

    var matchSeg = el("div", "seg-control");
    var matchBtns = [];
    ["and", "or"].forEach(function (val) {
      var lblKey = val === "and" ? "match_and" : "match_or";
      var isOn = (t.match || "and") === val;
      var b = el("button", "seg-opt" + (isOn ? " active" : ""), tr(lblKey));
      b.type = "button";
      b.setAttribute("data-i18n", lblKey);
      b.setAttribute("data-label", tr(lblKey));
      b.setAttribute("aria-pressed", String(isOn));
      b.addEventListener("click", function () {
        if (b.disabled) return;
        t.match = val;
        clearEstimateState();
        for (var k = 0; k < matchBtns.length; k++) {
          var activeK = matchBtns[k] === b;
          matchBtns[k].classList.toggle("active", activeK);
          matchBtns[k].setAttribute("aria-pressed", String(activeK));
        }
        updateVariantsAndHints();
        renderTargetsList();
        updateOrbSummary();
        scheduleEstimate();
      });
      matchBtns.push(b);
      matchSeg.appendChild(b);
    });
    matchItem.appendChild(matchSeg);
    togglesRow.appendChild(matchItem);
    pane.appendChild(togglesRow);

    // Inspector Host
    var inspectorHost = el("div", "");
    inspectorHost.setAttribute("data-search-inspector-host", "1");
    pane.appendChild(inspectorHost);

    function syncPrefixAndMatchState() {
      var prefs = splitPatterns(t.prefixes);
      var sufs = splitPatterns(t.suffixes);
      var bothFilled = prefs.length > 0 && sufs.length > 0;
      matchSeg.classList.toggle("disabled-seg", !bothFilled);
      for (var k = 0; k < matchBtns.length; k++) {
        matchBtns[k].disabled = !bothFilled;
      }
      var expCur = expandTargetVariants(t);
      var canMultiMode = expCur.ok && !expCur.overflow && expCur.variants.length > 1;
      var canPerVariant = canMultiMode && expCur.variants.length <= MAX_PER_VARIANT_TARGETS;
      if (t.all_patterns && !canPerVariant) {
        t.all_patterns = false;
        if (expCur.ok && (expCur.overflow || expCur.variants.length > MAX_PER_VARIANT_TARGETS)) {
          showOk(tr("variants_per_variant_limit", { max: MAX_PER_VARIANT_TARGETS }));
        }
      }
      anyBtn.classList.toggle("active", !t.all_patterns);
      anyBtn.setAttribute("aria-pressed", String(!t.all_patterns));
      eachBtn.classList.toggle("active", !!t.all_patterns);
      eachBtn.setAttribute("aria-pressed", String(!!t.all_patterns));
      modeSeg.classList.toggle("disabled-seg", !canMultiMode);
      anyBtn.disabled = !canMultiMode;
      eachBtn.disabled = !canPerVariant;
      if (expCur.ok && (expCur.overflow || expCur.variants.length > MAX_PER_VARIANT_TARGETS)) {
        eachBtn.title = tr("variants_per_variant_limit", { max: MAX_PER_VARIANT_TARGETS });
      } else {
        eachBtn.removeAttribute("title");
      }

      var hasBadPref = false;
      for (var p = 0; p < prefs.length; p++) {
        var pp = parsePatternTokens(prefs[p], !!t.ignore_case);
        if (!pp.ok || !prefixPatternPossible(prefs[p], !!t.ignore_case)) {
          hasBadPref = true;
          break;
        }
      }
      var hasBadSuf = false;
      for (var s = 0; s < sufs.length; s++) {
        if (!parsePatternTokens(sufs[s], !!t.ignore_case).ok) {
          hasBadSuf = true;
          break;
        }
      }
      inpPref.classList.toggle("is-invalid", hasBadPref);
      inpSuf.classList.toggle("is-invalid", hasBadSuf);
      syncTitleDisplay();
    }

    function renderSmartHint() {
      clearEl(hintHost);
      var hint = analyzeSmartHint(t);
      if (!hint) return;
      var bar = el("div", "smart-hint");
      var body = el("div", "smart-hint-body");
      body.appendChild(svgIcon("ic-spark", "ic ic-sm smart-hint-ic"));
      var txt = el("div", "smart-hint-text");
      txt.appendChild(document.createTextNode(tr(hint.messageKey)));
      txt.appendChild(el("code", "smart-hint-code", hint.suggested));
      body.appendChild(txt);
      bar.appendChild(body);

      var applyBtn = el("button", "pill-btn sm primary", tr("btn_apply_hint"));
      applyBtn.type = "button";
      applyBtn.addEventListener("click", function () {
        if (hint.field === "prefixes") {
          t.prefixes = hint.suggested;
          inpPref.value = hint.suggested;
        } else {
          t.suffixes = hint.suggested;
          inpSuf.value = hint.suggested;
        }
        inspectorState.search.page = 1;
        clearEstimateState();
        updateVariantsAndHints();
        renderTargetsList();
        updateOrbSummary();
        scheduleEstimate();
      });
      bar.appendChild(applyBtn);
      hintHost.appendChild(bar);
    }

    function updateVariantsAndHints() {
      syncPrefixAndMatchState();
      renderSmartHint();
      renderVariantsInspector(inspectorHost, {
        scope: "search",
        target: t,
        targetIdx: idx,
        editable: true,
        form: ($("fForm") && $("fForm").value) || "uq"
      });
    }

    inpPref.addEventListener("input", function () {
      t.prefixes = inpPref.value;
      clearIdleRunStatus();
      clearEstimateState();
      inspectorState.search.page = 1;
      updateVariantsAndHints();
      renderTargetsList();
      updateOrbSummary();
      scheduleEstimate();
    });

    inpSuf.addEventListener("input", function () {
      t.suffixes = inpSuf.value;
      clearIdleRunStatus();
      clearEstimateState();
      inspectorState.search.page = 1;
      updateVariantsAndHints();
      renderTargetsList();
      updateOrbSummary();
      scheduleEstimate();
    });

    updateVariantsAndHints();
  }

  function refreshTargetEstimateDisplays() {
    var formVal = ($("fForm") && $("fForm").value) || "uq";
    var formPref = formatPrefixBase(formVal);

    var host = document.querySelector("[data-search-inspector-host]");
    if (host) {
      var bases = host.querySelectorAll(".variant-pattern .base");
      for (var b = 0; b < bases.length; b++) bases[b].textContent = formPref;

      var estRate = (lastEstimateRes && lastEstimateRes.estimate && lastEstimateRes.estimate.rate > 0)
        ? lastEstimateRes.estimate.rate
        : totalSelectedEstimatedRate();
      var estNodes = host.querySelectorAll("[data-variant-est-key]");
      for (var e = 0; e < estNodes.length; e++) {
        var node = estNodes[e];
        var expVal = parseFloat(node.getAttribute("data-variant-expected") || "0");
        if (!(expVal > 0)) continue;
        clearEl(node);
        if (estRate > 0) {
          node.appendChild(el("strong", "", "~" + formatDuration(expVal / estRate)));
          node.appendChild(el("span", "", formatCompactCount(expVal)));
        } else {
          node.appendChild(el("span", "", "~" + formatCompactCount(expVal) + " " + tr("unit_phrases")));
        }
        node.title = (expVal >= 1e15 ? formatCompactCount(expVal) : formatNumber(expVal)) + " " + tr("unit_phrases");
      }

      var sumNode = host.querySelector("[data-target-summary-idx]");
      if (sumNode) {
        fillInspectorSummary(sumNode, selectedTargetIdx, estRate);
      }
    }
    updateOrbSummary();
  }

  /* ==================== BUILD SEARCH SPEC & LIVE ESTIMATE ==================== */
  function makeVariantTargetLabel(ev, baseLabel, idx, usedLabels) {
    var raw = "";
    if (ev.prefix && ev.suffix) raw = ev.prefix + "_" + ev.suffix;
    else if (ev.suffix) raw = ev.suffix;
    else if (ev.prefix) raw = ev.prefix;
    var cand = sanitizeTargetLabel(raw, baseLabel + "_" + (idx + 1));
    if (!usedLabels[cand]) {
      usedLabels[cand] = true;
      return cand;
    }
    var n = 2;
    while (usedLabels[cand + "_" + n]) n++;
    var uniq = cand + "_" + n;
    usedLabels[uniq] = true;
    return uniq;
  }

  function buildSpec() {
    var targets = [];
    var uiTargets = [];
    var meta = [];
    var usedLabels = {};
    for (var i = 0; i < targetsState.length; i++) {
      var t = targetsState[i];
      var prefs = splitPatterns(t.prefixes);
      var sufs = splitPatterns(t.suffixes);
      if (!prefs.length && !sufs.length) continue;
      var baseLabel = autoLabelForTarget(t, i);
      var baseCount = (t.count && t.count > 0) ? t.count : 1;
      var uiIdx = uiTargets.length;
      uiTargets.push({
        label: baseLabel,
        prefixes: prefs,
        suffixes: sufs,
        match: t.match || "and",
        count: baseCount,
        ignore_case: !!t.ignore_case,
        all_patterns: !!t.all_patterns
      });

      var exp = expandTargetVariants(t);
      var effAllPatterns = !!t.all_patterns && exp.ok && !exp.overflow &&
        exp.variants.length > 1 && exp.variants.length <= MAX_PER_VARIANT_TARGETS;
      var lockAnyAndMute = !effAllPatterns && prefs.length > 0 && sufs.length > 0 && (t.match || "and") === "and";
      uiTargets[uiIdx].all_patterns = effAllPatterns;

      var hasOverrides = false;
      if (exp.ok && !exp.overflow && exp.variants.length > 1 && !lockAnyAndMute) {
        for (var vi = 0; vi < exp.variants.length; vi++) {
          var ov = getVariantOverride(t, exp.variants[vi].key);
          if (ov && (ov.muted || ov.count === 0 || (effAllPatterns && ov.count != null && ov.count !== baseCount))) {
            hasOverrides = true;
            break;
          }
        }
      }

      // Expand per-variant targets into literal C targets (capped at MAX_PER_VARIANT_TARGETS = 64 so
      // each variant gets its own label in Found addresses and per-variant live progress within SNAP_TARGETS).
      var needsPerVariantExpand = effAllPatterns;

      if (!hasOverrides && !needsPerVariantExpand) {
        var singleLabel = baseLabel;
        if (usedLabels[singleLabel]) {
          var sn = 2;
          while (usedLabels[singleLabel + "_" + sn]) sn++;
          singleLabel = singleLabel + "_" + sn;
        }
        usedLabels[singleLabel] = true;
        targets.push({
          label: singleLabel,
          prefixes: prefs,
          suffixes: sufs,
          match: t.match || "and",
          count: baseCount,
          ignore_case: !!t.ignore_case,
          all_patterns: false,
          group: uiIdx
        });
        meta.push({ uiTargetIdx: i, parentLabel: baseLabel, prefixes: prefs, suffixes: sufs, count: baseCount });
        continue;
      }

      var active = [];
      var hasCustomCount = false;
      for (var ai = 0; ai < exp.variants.length; ai++) {
        var av = exp.variants[ai];
        var aov = getVariantOverride(t, av.key);
        if (aov && (aov.muted || aov.count === 0)) continue;
        var ec = (effAllPatterns && aov && aov.count != null && aov.count > 0) ? aov.count : baseCount;
        if (ec !== baseCount) hasCustomCount = true;
        active.push({ v: av, count: ec });
      }
      if (!active.length) {
        uiTargets.pop();
        continue;
      }

      if (!hasCustomCount && !effAllPatterns) {
        var ap = [];
        var as = [];
        var seenP = {};
        var seenS = {};
        var hasBothKind = false;
        for (var k = 0; k < active.length; k++) {
          var item = active[k].v;
          if (item.kind === "both") hasBothKind = true;
          if (item.prefix && !seenP[item.prefix]) { seenP[item.prefix] = true; ap.push(item.prefix); }
          if (item.suffix && !seenS[item.suffix]) { seenS[item.suffix] = true; as.push(item.suffix); }
        }
        var canCollapse = !hasBothKind || (active.length === ap.length * as.length);
        var colLabel = baseLabel;
        if (usedLabels[colLabel]) {
          var cn = 2;
          while (usedLabels[colLabel + "_" + cn]) cn++;
          colLabel = colLabel + "_" + cn;
        }
        usedLabels[colLabel] = true;
        if (canCollapse) {
          uiTargets[uiIdx].prefixes = ap;
          uiTargets[uiIdx].suffixes = as;
          uiTargets[uiIdx].match = hasBothKind ? "and" : (t.match || "or");
          targets.push({
            label: colLabel,
            prefixes: ap,
            suffixes: as,
            match: hasBothKind ? "and" : (t.match || "or"),
            count: baseCount,
            ignore_case: !!t.ignore_case,
            all_patterns: false,
            group: uiIdx
          });
          meta.push({ uiTargetIdx: i, parentLabel: baseLabel, prefixes: ap, suffixes: as, count: baseCount });
        } else {
          // Defense-in-depth: never silently turn an Any-of target into K separate targets.
          targets.push({
            label: colLabel,
            prefixes: prefs,
            suffixes: sufs,
            match: t.match || "and",
            count: baseCount,
            ignore_case: !!t.ignore_case,
            all_patterns: false,
            group: uiIdx
          });
          meta.push({ uiTargetIdx: i, parentLabel: baseLabel, prefixes: prefs, suffixes: sufs, count: baseCount });
        }
        continue;
      }

      if (active.length === 1) {
        var solo = active[0].v;
        uiTargets[uiIdx].prefixes = solo.prefix ? [solo.prefix] : [];
        uiTargets[uiIdx].suffixes = solo.suffix ? [solo.suffix] : [];
        uiTargets[uiIdx].match = solo.kind === "both" ? "and" : "or";
        uiTargets[uiIdx].count = active[0].count;
        uiTargets[uiIdx].all_patterns = false;
      }

      for (var ei = 0; ei < active.length; ei++) {
        var ev = active[ei].v;
        var elabel;
        if (active.length === 1) {
          elabel = baseLabel;
          if (usedLabels[elabel]) {
            var en = 2;
            while (usedLabels[elabel + "_" + en]) en++;
            elabel = elabel + "_" + en;
          }
          usedLabels[elabel] = true;
        } else {
          elabel = makeVariantTargetLabel(ev, baseLabel, ei, usedLabels);
        }
        var ep = ev.prefix ? [ev.prefix] : [];
        var es = ev.suffix ? [ev.suffix] : [];
        targets.push({
          label: elabel,
          prefixes: ep,
          suffixes: es,
          match: ev.kind === "both" ? "and" : "or",
          count: active[ei].count,
          ignore_case: !!t.ignore_case,
          all_patterns: false,
          group: uiIdx
        });
        meta.push({ uiTargetIdx: i, parentLabel: baseLabel, prefixes: ep, suffixes: es, count: active[ei].count });
      }
    }
    lastSpecMeta = meta;
    var tries = parseInt(($("fTries") && $("fTries").value) || "0", 10) || 0;
    var stopAfter = parseInt(($("fStopAfter") && $("fStopAfter").value) || "0", 10) || 0;
    var threads = parseInt(($("fThreads") && $("fThreads").value) || "0", 10) || 0;
    var selIdxs = resolveSelectedDeviceIndices();
    var primaryDev = selIdxs.length > 0 ? selIdxs[0] : (parseInt($("fDevice").value, 10) || 0);
    var backendVal = $("fBackend") ? $("fBackend").value : "auto";
    var flags = selectionDeviceFlags(selIdxs, backendVal);

    var specObj = {
      mode: $("fMode").value,
      form: $("fForm").value,
      net: "mainnet",
      power: clampPowerVal($("fPower") && $("fPower").value),
      threads: flags.cpuOnly ? threads : 0,
      device: primaryDev,
      backend: backendVal,
      verify: true,
      tries: tries > 0 ? tries : 0,
      stop_after: stopAfter > 0 ? stopAfter : 0,
      lang: currentLang,
      targets: targets,
      ui_targets: uiTargets
    };
    if (selIdxs.length > 1) {
      specObj.devices = selIdxs;
      if (flags.hasCpu && threads > 0) specObj.cpu_threads = threads;
    }
    return specObj;
  }

  function scheduleEstimate() {
    if (estimateTimer) clearTimeout(estimateTimer);
    estimateTimer = setTimeout(runEstimate, 350);
  }

  async function runEstimate() {
    var seq = ++estimateSeq;
    if (hasAnyInvalidTargetSyntax()) {
      lastEstimateRes = null;
      lastEstimateMeta = [];
      refreshTargetEstimateDisplays();
      return;
    }
    var spec = buildSpec();
    var metaSnap = lastSpecMeta.slice();
    if (!spec.targets.length) {
      lastEstimateRes = null;
      lastEstimateMeta = [];
      refreshTargetEstimateDisplays();
      return;
    }
    try {
      var res = await api("POST", "/api/v1/pattern-info", spec);
      if (seq !== estimateSeq) return;
      lastEstimateRes = res;
      lastEstimateMeta = metaSnap;
      refreshTargetEstimateDisplays();
    } catch (e) {
      if (seq !== estimateSeq) return;
      lastEstimateRes = { error: e.message };
      lastEstimateMeta = [];
      refreshTargetEstimateDisplays();
    }
  }

  /* ==================== CLIPBOARD, NOTIFICATIONS, MODALS ==================== */
  function flashCopyButton(btn) {
    if (!btn) return;
    var hint = btn.querySelector("span:last-child");
    var prev = hint ? hint.textContent : btn.textContent;
    if (btn.getAttribute("data-copy-busy") === "1") return;
    btn.setAttribute("data-copy-busy", "1");
    btn.classList.add("copied-flash");
    if (hint) hint.textContent = tr("btn_copied");
    else btn.textContent = tr("btn_copied");
    setTimeout(function () {
      btn.removeAttribute("data-copy-busy");
      btn.classList.remove("copied-flash");
      if (hint) hint.textContent = prev;
      else btn.textContent = prev;
    }, 1500);
  }

  function flashIconCopy(btn) {
    if (!btn) return;
    var use = btn.querySelector("use");
    if (!use) return;
    if (btn._copyTimer) clearTimeout(btn._copyTimer);
    use.setAttribute("href", "#ic-check");
    btn.classList.add("ok-txt");
    btn._copyTimer = setTimeout(function () {
      use.setAttribute("href", "#ic-copy");
      btn.classList.remove("ok-txt");
      btn._copyTimer = null;
    }, 1100);
  }

  async function copyText(text, triggerBtn) {
    if (!text) return false;
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) {
        await navigator.clipboard.writeText(text);
        if (triggerBtn) flashCopyButton(triggerBtn);
        return true;
      }
    } catch (e) {}
    var ta = null;
    try {
      ta = document.createElement("textarea");
      ta.className = "sr-only";
      ta.value = text;
      ta.setAttribute("readonly", "readonly");
      document.body.appendChild(ta);
      ta.select();
      var ok = document.execCommand("copy");
      if (ok && triggerBtn) flashCopyButton(triggerBtn);
      return !!ok;
    } catch (e) {
      return false;
    } finally {
      if (ta) {
        ta.value = "";
        if (ta.parentNode) ta.parentNode.removeChild(ta);
      }
    }
  }

  function emitNotification(title, body, withSound) {
    if (document.hidden) document.title = "* " + title;
    showOk(title + " — " + body);
    if (withSound) playChime(false);
    if (currentSettings && currentSettings.notifications_enabled && typeof Notification !== "undefined" && Notification.permission === "granted") {
      try {
        var n = new Notification(title, { body: body, icon: "/icon-192.png" });
        n.onclick = function () {
          try { window.focus(); } catch (e) {}
          closeRevealModal();
          switchTab("constructor");
        };
      } catch (e) {}
    }
  }

  function checkNotifications(v) {
    var st = v && v.status ? v.status : null;
    var runKey = (v && v.launch_id) || (v && v.run) || (v && v.job_id) || "";
    var state = (v && v.overlay_state) || (st && st.state) || (v && v.phase) || "idle";
    var hits = st ? (st.hits || 0) : 0;

    if (!notifInit) {
      notifInit = true;
      lastNotifRun = runKey;
      lastNotifHits = hits;
      lastNotifState = state;
      return;
    }
    if (runKey !== lastNotifRun) {
      lastNotifRun = runKey;
      if (runKey !== "") {
        var firedHitNew = false;
        if (st && suppressFirstResumeHit) {
          suppressFirstResumeHit = false;
        } else if (hits > 0) {
          emitNotification(tr("notif_hit_title"), tr("notif_hit_body", { hits: formatNumber(hits) }), true);
          firedHitNew = true;
        }
        if (!firedHitNew && state === "completed") {
          emitNotification(tr("notif_done_title"), tr("notif_done_body", { hits: formatNumber(hits) }), true);
        } else if (state === "failed") {
          var initReason = (v && v.overlay_reason) || (st && st.reason) || "failed";
          emitNotification(tr("notif_fail_title"), tr("notif_fail_body", { reason: initReason }), false);
        }
      }
      lastNotifHits = hits;
      lastNotifState = state;
      return;
    }
    if (st && suppressFirstResumeHit) {
      suppressFirstResumeHit = false;
      lastNotifHits = hits;
      lastNotifState = state;
      return;
    }
    var firedHit = false;
    if (hits > lastNotifHits) {
      emitNotification(tr("notif_hit_title"), tr("notif_hit_body", { hits: formatNumber(hits) }), true);
      firedHit = true;
    }
    if (state !== lastNotifState) {
      if (!firedHit && state === "completed") {
        emitNotification(tr("notif_done_title"), tr("notif_done_body", { hits: formatNumber(hits) }), true);
      } else if (state === "failed") {
        var reason = (v && v.overlay_reason) || (st && st.reason) || "failed";
        emitNotification(tr("notif_fail_title"), tr("notif_fail_body", { reason: reason }), false);
      }
    }
    lastNotifHits = hits;
    lastNotifState = state;
  }

  /* ==================== QR, ACTIVATE, REVEAL MODALS ==================== */
  function closeQRModal() {
    qrAddrs = { uq: "", eq: "" };
    qrSelectedForm = "uq";
    qrTransferMode = false;
    clearEl($("qrStage"));
    $("qrTextValue").textContent = "";
    closeModal("qrModal");
  }

  function syncQRControls() {
    var modeBtns = $("qrModeSeg").querySelectorAll(".seg-opt");
    for (var i = 0; i < modeBtns.length; i++) {
      var on = (modeBtns[i].getAttribute("data-qrmode") === "transfer") === qrTransferMode;
      modeBtns[i].classList.toggle("active", on);
      modeBtns[i].setAttribute("aria-pressed", String(on));
    }
    var formSeg = $("qrFormSeg");
    var hasBoth = !!(qrAddrs.uq && qrAddrs.eq);
    formSeg.classList.toggle("hidden", !hasBoth);
    if (hasBoth) {
      var fBtns = formSeg.querySelectorAll(".seg-opt");
      for (var j = 0; j < fBtns.length; j++) {
        var fon = fBtns[j].getAttribute("data-qrform") === qrSelectedForm;
        fBtns[j].classList.toggle("active", fon);
        fBtns[j].setAttribute("aria-pressed", String(fon));
      }
    }
  }

  function renderQRInto(stage, payload, size) {
    clearEl(stage);
    var img = el("img", "qr-img");
    img.width = size;
    img.height = size;
    img.alt = tr("qr_alt");
    img.addEventListener("error", function () {
      clearEl(stage);
      stage.appendChild(el("span", "muted", tr("qr_error")));
    });
    img.src = "/api/v1/qr?text=" + encodeURIComponent(payload);
    stage.appendChild(img);
  }

  function updateQRDisplay() {
    var base = (qrSelectedForm === "eq" ? qrAddrs.eq : qrAddrs.uq) || qrAddrs.uq || qrAddrs.eq;
    if (!base) return;
    syncQRControls();
    var payload = qrTransferMode ? ("ton://transfer/" + base) : base;
    renderQRInto($("qrStage"), payload, 224);
    $("qrTextValue").textContent = payload;
  }

  function openQRModal(addrUQ, addrEQ, formHint) {
    var uq = addrUQ || "";
    var eq = addrEQ || "";
    if (!uq && !eq) return;
    qrAddrs = { uq: uq, eq: eq };
    var prefForm = String(formHint || ($("fForm") && $("fForm").value) || "uq").toLowerCase();
    qrSelectedForm = (prefForm === "eq" && eq) ? "eq" : (uq ? "uq" : "eq");
    qrTransferMode = false;
    updateQRDisplay();
    openModal("qrModal");
  }

  function setActivateFunded(checked) {
    var on = !!checked;
    $("chkActivateFunded").checked = on;
    $("btnActivateFundedCheck").setAttribute("aria-checked", String(on));
    $("btnActivateFundedCheck").classList.toggle("selected", on);
    if ($("activateCheckRing")) $("activateCheckRing").classList.toggle("checked", on);
    $("btnActivateSend").disabled = activateBusy || !on;
  }

  function closeActivateModal() {
    activateSeq++;
    activateBusy = false;
    activeActivateCtx = null;
    $("activateAddrUQ").textContent = "";
    $("btnActivateFundedCheck").disabled = false;
    setActivateFunded(false);
    clearEl($("activateQRStage"));
    $("activateStatusBanner").textContent = "";
    $("activateStatusBanner").className = "banner hidden";
    $("activateOutput").textContent = "";
    $("activateDetails").classList.add("hidden");
    $("activateDetails").open = false;
    $("btnActivateCheck").disabled = false;
    closeModal("activateModal");
  }

  function openActivateModal(ckpt, idx, addrUQ, netVal) {
    if (!ckpt || idx === undefined || idx === "") return;
    activateSeq++;
    activateBusy = false;
    activeActivateCtx = { checkpoint: ckpt, index: String(idx), uq: addrUQ || "", net: netVal || "" };
    $("activateAddrUQ").textContent = addrUQ || "";
    $("btnActivateFundedCheck").disabled = false;
    setActivateFunded(false);
    $("btnActivateCheck").disabled = false;
    clearEl($("activateQRStage"));
    if (addrUQ) {
      renderQRInto($("activateQRStage"), "ton://transfer/" + addrUQ + "?amount=100000000", 104);
    }
    $("activateStatusBanner").textContent = "";
    $("activateStatusBanner").className = "banner hidden";
    $("activateOutput").textContent = "";
    $("activateDetails").classList.add("hidden");
    $("activateDetails").open = false;
    openModal("activateModal");
  }

  async function runActivate(action) {
    var ctx = activeActivateCtx;
    if (!ctx || activateBusy) return;
    var seq = ++activateSeq;
    activateBusy = true;
    var outBox = $("activateOutput");
    var stBanner = $("activateStatusBanner");
    var det = $("activateDetails");
    stBanner.className = "banner warn";
    stBanner.textContent = tr("activate_running");
    outBox.textContent = tr("activate_running");
    det.classList.remove("hidden");
    $("btnActivateCheck").disabled = true;
    $("btnActivateSend").disabled = true;
    $("btnActivateFundedCheck").disabled = true;
    try {
      var res = await api("POST", "/api/v1/activate", {
        checkpoint: ctx.checkpoint,
        index: ctx.index,
        action: action,
        net: ctx.net || "",
        confirm_funded: !!$("chkActivateFunded").checked
      });
      if (seq !== activateSeq || activeActivateCtx !== ctx) return;
      outBox.textContent = res.output || res.error || "";
      if (res.ok) {
        var okMsg = action === "check" ? tr("activate_check_ok_toast") : tr("activate_ok_toast");
        stBanner.className = "banner ok";
        stBanner.textContent = okMsg;
        showOk(okMsg);
      } else {
        stBanner.className = "banner error";
        stBanner.textContent = res.error || tr("err_activation_failed");
        det.open = true;
        showError(res.error || tr("err_activation_failed"));
      }
    } catch (e) {
      if (seq !== activateSeq || activeActivateCtx !== ctx) return;
      outBox.textContent = e.message;
      stBanner.className = "banner error";
      stBanner.textContent = e.message;
      det.open = true;
      showError(e.message);
    } finally {
      if (seq === activateSeq && activeActivateCtx === ctx) {
        activateBusy = false;
        $("btnActivateFundedCheck").disabled = false;
        $("btnActivateCheck").disabled = false;
        $("btnActivateSend").disabled = !$("chkActivateFunded").checked;
      }
    }
  }

  function closeRevealModal() {
    revealSeq++;
    currentRevealPhrase = "";
    clearEl($("revealPhraseGrid"));
    clearEl($("revealMeta"));
    closeModal("revealModal");
  }

  async function openRevealModal(checkpointPath, indexStr, formVal) {
    var seq = ++revealSeq;
    try {
      var data = await api("POST", "/api/v1/reveal", {
        checkpoint: checkpointPath || "",
        index: String(indexStr)
      });
      var phrase = String((data && data.phrase) || "").trim();
      if (data) data.phrase = "";
      if (seq !== revealSeq) {
        phrase = "";
        return;
      }
      var meta = $("revealMeta");
      clearEl(meta);
      if (data.mode) meta.appendChild(el("span", "tag accent", data.mode));
      if (data.index !== undefined && data.index !== "") {
        meta.appendChild(el("span", "tag tabular", "#" + formatIntString(data.index)));
      }
      var fLow = String(formVal || "uq").toLowerCase();
      if ((fLow === "both" || fLow === "uq/eq") && data.uq && data.eq) {
        meta.appendChild(el("span", "mono muted", data.uq));
        meta.appendChild(el("span", "mono muted", data.eq));
      } else if (fLow === "eq" && data.eq) {
        meta.appendChild(el("span", "mono muted", data.eq));
      } else if (data.uq || data.eq) {
        meta.appendChild(el("span", "mono muted", data.uq || data.eq));
      }

      currentRevealPhrase = phrase;
      var grid = $("revealPhraseGrid");
      clearEl(grid);
      var words = currentRevealPhrase ? currentRevealPhrase.split(/\s+/) : [];
      for (var i = 0; i < words.length; i++) {
        var cell = el("div", "seed-word");
        cell.appendChild(el("span", "seed-idx", String(i + 1)));
        cell.appendChild(el("span", "seed-txt", words[i]));
        grid.appendChild(cell);
      }
      openModal("revealModal");
    } catch (e) {
      if (seq !== revealSeq) return;
      showError(e.message);
    }
  }

  async function openFolder(path) {
    if (!path) return;
    try {
      await api("POST", "/api/v1/open-folder", { path: path });
    } catch (e) {
      showError(e.message);
    }
  }

  /* ==================== SHARED HIT CARD RENDERER ==================== */
  function formatHitTimestamp(ts) {
    if (ts === null || ts === undefined || ts === "") return "";
    var d = (typeof ts === "number") ? new Date(ts * 1000) : new Date(String(ts));
    if (!isNaN(d.getTime())) {
      try {
        return d.toLocaleTimeString(currentLang === "ru" ? "ru-RU" : "en-US", { hour: "2-digit", minute: "2-digit" });
      } catch (e) {
        return d.toLocaleTimeString();
      }
    }
    return String(ts);
  }

  function makeShortAddrButton(fullAddr, isSecondary, onCopied) {
    var btn = el("button", "hit-addr-btn" + (isSecondary ? " secondary-addr" : ""));
    btn.type = "button";
    btn.title = fullAddr;
    btn.setAttribute("aria-label", tr("aria_copy_addr"));
    if (fullAddr.length > 26) {
      btn.appendChild(el("span", "", fullAddr.slice(0, 14)));
      btn.appendChild(el("span", "hit-addr-ellipsis", "\u00B7\u00B7\u00B7"));
      btn.appendChild(el("span", "", fullAddr.slice(-10)));
    } else {
      btn.appendChild(el("span", "", fullAddr));
    }
    var copyIc = svgIcon("ic-copy", "ic hit-addr-copy-ic");
    btn.appendChild(copyIc);
    var copyTimer = null;
    btn.addEventListener("click", function () {
      copyText(fullAddr).then(function (ok) {
        if (!ok) return;
        if (copyTimer) clearTimeout(copyTimer);
        btn.classList.add("copied");
        var use = copyIc.querySelector("use");
        if (use) use.setAttribute("href", "#ic-check");
        copyTimer = setTimeout(function () {
          copyTimer = null;
          btn.classList.remove("copied");
          if (use) use.setAttribute("href", "#ic-copy");
        }, 1200);
        if (onCopied) onCopied();
      });
    });
    return btn;
  }

  function resolveHitDisplayTargets(h, ctx) {
    var raw = (h.targets && h.targets.length) ? h.targets : [];
    var stList = (ctx && ctx.specTargets && ctx.specTargets.length) ? ctx.specTargets : null;
    if (!stList || raw.length !== 1) return raw;
    var formLow = String((ctx && ctx.form) || "uq").toLowerCase();
    var resolved = [];
    for (var i = 0; i < stList.length; i++) {
      var st = stList[i];
      if (!st) continue;
      if (st.label && raw[0] !== st.label) continue;
      var exp = expandTargetVariants(st);
      if (!exp || !exp.ok || exp.overflow || exp.variants.length <= 1) continue;
      var ic = !!st.ignore_case;
      for (var vi = 0; vi < exp.variants.length; vi++) {
        var vv = exp.variants[vi];
        var okH = (formLow !== "eq" && variantMatchesAddr(vv, h.uq, ic)) ||
                  (formLow !== "uq" && variantMatchesAddr(vv, h.eq, ic));
        if (okH) {
          var lbl = (vv.prefix && vv.suffix) ? (vv.prefix + "_" + vv.suffix) : (vv.suffix || vv.prefix);
          if (lbl && resolved.indexOf(lbl) < 0) resolved.push(lbl);
        }
      }
    }
    return resolved.length ? resolved : raw;
  }

  function buildHitCard(h, ctx) {
    var extVerified = !!(h.verified && ctx.verify === true);
    var wrap = el("div", "hit-item-wrap");
    if (!extVerified) {
      wrap.appendChild(el("div", "banner error", tr("unverified_banner")));
    }

    var formLow = String(ctx.form || "uq").toLowerCase();
    var showBoth = formLow === "both" || formLow === "uq/eq";
    var primaryAddr = (formLow === "eq" ? (h.eq || h.uq) : (h.uq || h.eq)) || "";

    var row = el("div", "capsule-row compact" + (extVerified ? "" : " hit-unverified"));

    var main = el("div", "row-main");
    if (showBoth && h.uq && h.eq) {
      var addrLine1 = el("div", "hit-addr-line");
      if (extVerified) {
        var vDot1 = el("span", "hit-verified-dot");
        vDot1.setAttribute("role", "img");
        vDot1.title = tr("badge_verified");
        vDot1.setAttribute("aria-label", tr("badge_verified"));
        addrLine1.appendChild(vDot1);
      }
      addrLine1.appendChild(makeShortAddrButton(h.uq, false));
      main.appendChild(addrLine1);
      main.appendChild(makeShortAddrButton(h.eq, true));
    } else if (primaryAddr) {
      var addrLine = el("div", "hit-addr-line");
      if (extVerified) {
        var vDot = el("span", "hit-verified-dot");
        vDot.setAttribute("role", "img");
        vDot.title = tr("badge_verified");
        vDot.setAttribute("aria-label", tr("badge_verified"));
        addrLine.appendChild(vDot);
      }
      addrLine.appendChild(makeShortAddrButton(primaryAddr, false));
      main.appendChild(addrLine);
    }

    var metaItems = [];
    var dispTargets = resolveHitDisplayTargets(h, ctx);
    if (dispTargets.length) {
      metaItems.push({ text: dispTargets.join(", "), cls: "" });
    }
    if (!extVerified) {
      metaItems.push({ text: tr("badge_unverified"), cls: "danger-txt" });
    }
    if (h.saved === false) {
      metaItems.push({ text: tr("badge_unsaved"), cls: "warn-txt" });
    }
    metaItems.push({ text: "#" + formatIntString(h.index || "0"), cls: "" });
    var tsStr = formatHitTimestamp(h.ts);
    if (tsStr) metaItems.push({ text: tsStr, cls: "" });
    main.appendChild(makeMetaRow(metaItems, "row-sub tabular"));
    row.appendChild(main);

    var acts = el("div", "hit-actions-icons");
    if (h.uq || h.eq) {
      var qrBtn = el("button", "icon-btn sm");
      qrBtn.type = "button";
      qrBtn.title = tr("btn_qr");
      qrBtn.setAttribute("aria-label", tr("btn_qr"));
      qrBtn.appendChild(svgIcon("ic-qr", "ic ic-sm"));
      qrBtn.addEventListener("click", function () { openQRModal(h.uq, h.eq, ctx.form); });
      acts.appendChild(qrBtn);
    }
    if (ctx.checkpoint && h.index !== undefined && h.index !== "") {
      var revBtn = el("button", "icon-btn sm");
      revBtn.type = "button";
      revBtn.title = tr("btn_reveal");
      revBtn.setAttribute("aria-label", tr("btn_reveal"));
      revBtn.appendChild(svgIcon("ic-key", "ic ic-sm"));
      revBtn.addEventListener("click", function () { openRevealModal(ctx.checkpoint, h.index, ctx.form); });
      acts.appendChild(revBtn);
    }
    if (ctx.jobDir) {
      var fBtn = el("button", "icon-btn sm");
      fBtn.type = "button";
      fBtn.title = h.file || tr("btn_open_folder");
      fBtn.setAttribute("aria-label", tr("btn_open_folder"));
      fBtn.appendChild(svgIcon("ic-folder", "ic ic-sm"));
      fBtn.addEventListener("click", function () { openFolder(ctx.jobDir); });
      acts.appendChild(fBtn);
    }
    // Activate is hidden outside tg-wallet (and requires verified hit)
    if (extVerified && ctx.mode === "tg-wallet" && ctx.checkpoint && h.index !== undefined && h.index !== "") {
      var actBtn = el("button", "icon-btn sm accent-tint");
      actBtn.type = "button";
      actBtn.title = tr("btn_activate");
      actBtn.setAttribute("aria-label", tr("btn_activate"));
      actBtn.appendChild(svgIcon("ic-bolt", "ic ic-sm"));
      actBtn.addEventListener("click", function () { openActivateModal(ctx.checkpoint, h.index, h.uq || h.eq, ctx.net || ""); });
      acts.appendChild(actBtn);
    }

    row.appendChild(acts);
    wrap.appendChild(row);
    return wrap;
  }

  /* ==================== LIVE VIEW, ORB & TIMER ==================== */
  function updateOrbTimer() {
    var head = $("heroHeadline");
    if (!head) return;
    if (currentView && currentView.active) {
      head.textContent = formatClock(activeStartedAt > 0 ? ((Date.now() - activeStartedAt) / 1000) : 0);
    }
  }

  function parseRunStartMs(runId) {
    var m = /^(\d{4})(\d{2})(\d{2})T(\d{2})(\d{2})(\d{2})Z/.exec(String(runId || ""));
    if (!m) return 0;
    var ms = Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3]), Number(m[4]), Number(m[5]), Number(m[6]));
    return isNaN(ms) ? 0 : ms;
  }

  function setTimerRunning(running, runId) {
    if (running) {
      if (runId && runId !== activeRunStartedParsed) {
        var parsedMs = parseRunStartMs(runId);
        if (parsedMs > 0) {
          if (!activeStartedAt || Math.abs(parsedMs - activeStartedAt) > 3000) {
            activeStartedAt = parsedMs;
          }
          activeRunStartedParsed = runId;
        }
      }
      if (!activeStartedAt) activeStartedAt = Date.now();
      if (!timerTickId) timerTickId = setInterval(updateOrbTimer, 1000);
      updateOrbTimer();
    } else {
      activeStartedAt = 0;
      activeRunStartedParsed = "";
      if (timerTickId) { clearInterval(timerTickId); timerTickId = null; }
    }
  }

  function resetLiveUIState() {
    liveRightTab = "variants";
    selectedLiveTargetIdx = 0;
    inspectorState.live = { query: "", page: 1 };
    lastLiveTargetsSig = "";
    lastLiveVariantsSig = "";
    lastLiveHitsSig = "";
    lastRunConfigSig = "";
  }

  function parseUintBig(raw) {
    var s = String(raw === undefined || raw === null ? "" : raw).trim();
    if (!/^\d+$/.test(s)) return null;
    if (typeof BigInt !== "undefined") {
      try { return BigInt(s); } catch (e) {}
    }
    var f = parseFloat(s);
    return isFinite(f) ? f : null;
  }

  function updateOrbSummary() {
    var st = currentView && currentView.status ? currentView.status : null;
    var isActive = !!(currentView && currentView.active);
    var rawState = (currentView && currentView.overlay_state) || (st && st.state) || (currentView && currentView.phase) || "idle";
    var hasPat = hasActiveSearchPattern();
    var state = rawState;
    if (!isActive && (!hasPat || idleStatusCleared)) {
      state = "idle";
    }
    var isStopping = state === "stopping";

    var dot = $("orbStatusDot");
    var statusEl = $("orbStatusText");
    var headEl = $("heroHeadline");
    var subEl = $("heroSubText");

    if (dot) {
      dot.className = "dot" + (isStopping ? " warn" : (isActive ? " accent" : (state === "failed" ? " danger" : "")));
    }
    if (statusEl) {
      statusEl.textContent = tr("status_" + state);
    }

    var mode = (isActive && ((st && st.mode) || (currentView && currentView.spec && currentView.spec.mode))) || ($("fMode") && $("fMode").value) || "tg-wallet";
    var form = formatFormLabel((isActive && ((st && st.form) || (currentView && currentView.spec && currentView.spec.form))) || ($("fForm") && $("fForm").value) || "uq");

    if (isActive) {
      if (headEl) {
        headEl.classList.add("num");
        headEl.classList.remove("is-empty");
        headEl.textContent = formatClock(activeStartedAt > 0 ? ((Date.now() - activeStartedAt) / 1000) : 0);
      }
      var multiDevLabel = (st && st.devices && st.devices.length > 1)
        ? (String(st.devices.length) + " " + tr("unit_devices_short"))
        : null;
      if (subEl) {
        clearEl(subEl);
        appendMetaSpans(subEl, [multiDevLabel, mode, form]);
      }
    } else {
      var estRate = (lastEstimateRes && lastEstimateRes.estimate && lastEstimateRes.estimate.rate > 0)
        ? lastEstimateRes.estimate.rate
        : totalSelectedEstimatedRate();
      if (headEl) {
        headEl.classList.remove("num");
        headEl.classList.toggle("is-empty", !hasPat);
        headEl.textContent = hasPat ? tr("hero_idle_hint") : tr("hero_idle_empty");
      }
      if (subEl) {
        clearEl(subEl);
        if (estRate > 0) {
          appendMetaSpans(subEl, ["~" + formatCompactRate(estRate)]);
        }
      }
    }
  }

  function findSpecTarget(v, t, idx) {
    var stargets = (v && v.spec && v.spec.targets) ? v.spec.targets : null;
    if (!stargets || !stargets.length) return null;
    if (stargets[idx] && (!t.label || stargets[idx].label === t.label)) return stargets[idx];
    for (var i = 0; i < stargets.length; i++) {
      if (stargets[i].label && (stargets[i].label === t.label || stargets[i].label === t.id)) return stargets[i];
    }
    return stargets[idx] || null;
  }

  function syncLiveRightTabs() {
    var seg = $("liveRightSeg");
    if (seg) {
      var btns = seg.querySelectorAll("[data-live-right]");
      for (var i = 0; i < btns.length; i++) {
        var on = btns[i].getAttribute("data-live-right") === liveRightTab;
        btns[i].classList.toggle("active", on);
        btns[i].setAttribute("aria-pressed", String(on));
      }
    }
    if ($("liveVariantsWrap")) $("liveVariantsWrap").classList.toggle("hidden", liveRightTab !== "variants");
    if ($("liveHitsWrap")) $("liveHitsWrap").classList.toggle("hidden", liveRightTab !== "hits");
  }

  function normalizeTargetCountStr(raw) {
    if (raw === null || raw === undefined) return "";
    var s = String(raw).trim();
    if (!/^\d+$/.test(s)) return "";
    s = s.replace(/^0+/, "");
    return s;
  }

  function parseTargetCount(raw) {
    var s = normalizeTargetCountStr(raw);
    if (!s) return 0;
    var n = Number(s);
    return (isFinite(n) && n > 0) ? Math.floor(n) : 0;
  }

  function decStringGte(aStr, bStr) {
    if (aStr.length !== bStr.length) return aStr.length > bStr.length;
    return aStr >= bStr;
  }

  function buildTargetProgressNode(tItem, strictDone) {
    var hits = Math.max(0, Math.floor(Number(tItem && tItem.hits) || 0));
    var countStr = normalizeTargetCountStr(tItem && tItem.count);
    var isDone = strictDone
      ? !!(tItem && tItem.done)
      : !!(tItem && (tItem.done || (countStr && decStringGte(String(hits), countStr))));

    if (countStr === "1") {
      if (isDone) return el("span", "row-val ok", tr("target_found"));
      return el("span", "row-val muted tabular", formatNumber(hits));
    }
    if (countStr) {
      if (isDone) {
        var doneLabel = hits > 0 ? formatNumber(hits) : formatIntString(countStr);
        return el("span", "row-val ok tabular", tr("target_found_n", { n: doneLabel }));
      }
      var wrap = el("span", "row-val tabular " + (hits > 0 ? "bright" : "muted"));
      wrap.appendChild(document.createTextNode(formatNumber(hits)));
      wrap.appendChild(el("span", "row-val-denom", "/" + formatIntString(countStr)));
      return wrap;
    }
    return el("span", "row-val tabular " + (hits > 0 ? "bright" : "muted"), formatNumber(hits));
  }

  function tryCollapseLegacyExpandedTargets(targets) {
    if (!targets || targets.length <= 1) return null;
    var first = targets[0];
    var m0 = /^(.*)_1$/.exec(String(first.label || ""));
    if (!m0 || !m0[1]) return null;
    var base = m0[1];
    var uPrefs = [];
    var uSufs = [];
    var seenP = {};
    var seenS = {};
    var hasP = false;
    var hasS = false;
    var baseCount = (first.count && first.count > 0) ? first.count : 1;
    var baseIC = !!first.ignore_case;
    for (var i = 0; i < targets.length; i++) {
      var t = targets[i];
      if (String(t.label || "") !== (base + "_" + (i + 1))) return null;
      if (!!t.ignore_case !== baseIC) return null;
      if (((t.count && t.count > 0) ? t.count : 1) !== baseCount) return null;
      var ps = t.prefixes || [];
      var ss = t.suffixes || [];
      if (ps.length > 1 || ss.length > 1 || (ps.length === 0 && ss.length === 0)) return null;
      if (ps.length === 1) {
        hasP = true;
        if (!seenP[ps[0]]) { seenP[ps[0]] = true; uPrefs.push(ps[0]); }
      }
      if (ss.length === 1) {
        hasS = true;
        if (!seenS[ss[0]]) { seenS[ss[0]] = true; uSufs.push(ss[0]); }
      }
    }
    if (hasP && hasS) {
      if (uPrefs.length * uSufs.length !== targets.length) return null;
      return [{
        label: base,
        prefixes: uPrefs,
        suffixes: uSufs,
        match: "and",
        count: baseCount,
        ignore_case: baseIC,
        all_patterns: true
      }];
    }
    if (hasP && uPrefs.length === targets.length) {
      return [{
        label: base,
        prefixes: uPrefs,
        suffixes: [],
        match: "or",
        count: baseCount,
        ignore_case: baseIC,
        all_patterns: true
      }];
    }
    if (hasS && uSufs.length === targets.length) {
      return [{
        label: base,
        prefixes: [],
        suffixes: uSufs,
        match: "or",
        count: baseCount,
        ignore_case: baseIC,
        all_patterns: true
      }];
    }
    return null;
  }

  function getDisplaySpecTargets(spec) {
    if (!spec) return null;
    if (spec.ui_targets && spec.ui_targets.length) return spec.ui_targets;
    if (spec.targets && spec.targets.length) {
      var collapsed = tryCollapseLegacyExpandedTargets(spec.targets);
      if (collapsed) return collapsed;
      return spec.targets;
    }
    return null;
  }

  function variantMatchesAddr(v, addr, ignoreCase) {
    if (!addr || addr.length < 3) return false;
    var a = ignoreCase ? addr.toLowerCase() : addr;
    var p = v.prefix ? (ignoreCase ? v.prefix.toLowerCase() : v.prefix) : "";
    var s = v.suffix ? (ignoreCase ? v.suffix.toLowerCase() : v.suffix) : "";
    var pOk = !p || a.slice(2, 2 + p.length) === p;
    var sOk = !s || a.slice(-s.length) === s;
    if (v.kind === "both") return pOk && sOk;
    if (p) return pOk;
    if (s) return sOk;
    return false;
  }

  function buildLiveTargetGroups(v, st) {
    var tlist = (st && st.targets) ? st.targets : [];
    var rawSpecTargets = (v && v.spec && v.spec.targets) ? v.spec.targets : [];
    var uiSpecTargets = (v && v.spec && v.spec.ui_targets && v.spec.ui_targets.length) ? v.spec.ui_targets : null;
    var legacyCollapsed = (!uiSpecTargets && rawSpecTargets.length > 1) ? tryCollapseLegacyExpandedTargets(rawSpecTargets) : null;
    var formVal = (v && v.spec && v.spec.form) || (st && st.form) || "uq";

    var groups = [];
    if (uiSpecTargets && rawSpecTargets.length) {
      var hasExplicitGroups = false;
      for (var gi = 0; gi < rawSpecTargets.length; gi++) {
        if (typeof rawSpecTargets[gi].group === "number") { hasExplicitGroups = true; break; }
      }
      if (hasExplicitGroups) {
        for (var u = 0; u < uiSpecTargets.length; u++) {
          groups.push({ spec: uiSpecTargets[u], children: [], childSpecs: [] });
        }
        for (var ci = 0; ci < rawSpecTargets.length; ci++) {
          var gIdx = typeof rawSpecTargets[ci].group === "number" ? rawSpecTargets[ci].group : 0;
          if (gIdx < 0 || gIdx >= groups.length) gIdx = 0;
          groups[gIdx].childSpecs.push(rawSpecTargets[ci]);
          if (tlist[ci]) groups[gIdx].children.push(tlist[ci]);
        }
      }
    } else if (legacyCollapsed && rawSpecTargets.length) {
      groups.push({ spec: legacyCollapsed[0], children: tlist.slice(0), childSpecs: rawSpecTargets.slice(0) });
    }

    if (!groups.length) {
      var len = tlist.length || rawSpecTargets.length;
      for (var i = 0; i < len; i++) {
        var t = tlist[i] || null;
        var sp = t ? findSpecTarget(v, t, i) : rawSpecTargets[i];
        groups.push({ spec: sp || null, children: t ? [t] : [], childSpecs: sp ? [sp] : [] });
      }
    }

    var hitsList = (st && st.recent_hits) ? st.recent_hits : [];
    for (var k = 0; k < groups.length; k++) {
      var g = groups[k];
      var exp = g.spec ? expandTargetVariants(g.spec) : null;
      var totalHits = 0;
      var totalCountNum = 0;
      var anyUnlimited = false;
      var allDone = g.children.length > 0;
      var variantProgress = {};
      var activeVariantKeys = null;
      var icGroup = !!(g.spec && g.spec.ignore_case);

      if (g.children.length > 1 || (g.childSpecs.length > 1)) {
        activeVariantKeys = {};
        var childLimit = Math.max(g.children.length, g.childSpecs.length);
        for (var c = 0; c < childLimit; c++) {
          var ch = g.children[c] || null;
          var csp = g.childSpecs[c] || null;
          var chHits = ch ? Math.max(0, Math.floor(Number(ch.hits) || 0)) : 0;
          var chCountStr = ch ? normalizeTargetCountStr(ch.count) : (csp && csp.unlimited ? "" : String((csp && csp.count > 0) ? csp.count : 1));
          var chCount = parseTargetCount(chCountStr);
          totalHits += chHits;
          if (!chCountStr) anyUnlimited = true;
          else totalCountNum += chCount;
          if (!ch || !ch.done) allDone = false;
          if (csp) {
            var cPref = (csp.prefixes && csp.prefixes[0]) || "";
            var cSuf = (csp.suffixes && csp.suffixes[0]) || "";
            var cKind = (cPref && cSuf) ? "both" : (cPref ? "prefix" : "suffix");
            var vpKey = variantKey(cKind, cPref, cSuf, icGroup);
            activeVariantKeys[vpKey] = true;
            if (ch) {
              variantProgress[vpKey] = { hits: chHits, count: chCount, countStr: chCountStr, done: !!ch.done };
            }
          }
        }
        g.hits = totalHits;
        g.countStr = anyUnlimited ? "" : (totalCountNum > 0 ? String(totalCountNum) : "");
        g.done = allDone && g.children.length >= g.childSpecs.length;
      } else if (g.children.length === 1) {
        var single = g.children[0];
        var sHits = Math.max(0, Math.floor(Number(single.hits) || 0));
        var sCountStr = normalizeTargetCountStr(single.count);
        var sCount = parseTargetCount(sCountStr);
        var isAllPat = !!(g.spec && g.spec.all_patterns);
        var varCount = (exp && exp.ok && !exp.overflow && exp.variants.length > 1) ? exp.variants.length : 1;
        if (isAllPat && varCount > 1 && sCount > 0) {
          g.countStr = String(sCount * varCount);
        } else {
          g.countStr = sCountStr;
        }
        g.hits = sHits;
        g.done = !!single.done;
        if (isAllPat && exp && exp.ok && !exp.overflow && hitsList.length) {
          var ic = !!(g.spec && g.spec.ignore_case);
          for (var vi = 0; vi < exp.variants.length; vi++) {
            var vv = exp.variants[vi];
            var matched = 0;
            for (var hi = 0; hi < hitsList.length; hi++) {
              var hh = hitsList[hi];
              var okH = (formVal !== "eq" && variantMatchesAddr(vv, hh.uq, ic)) ||
                        (formVal !== "uq" && variantMatchesAddr(vv, hh.eq, ic));
              if (okH) matched++;
            }
            variantProgress[vv.key] = {
              hits: matched,
              count: sCount || 1,
              countStr: sCountStr || "1",
              done: !!(single.done || (sCount > 0 && matched >= sCount))
            };
          }
        }
      } else {
        g.hits = 0;
        g.countStr = "";
        g.done = false;
      }

      g.variantProgress = variantProgress;
      g.activeVariantKeys = activeVariantKeys;
      if (g.spec && g.spec.all_patterns && exp) {
        g.expected = computeLocalCombinedExpected(exp, g.spec, formVal, variantProgress, activeVariantKeys);
      } else if (g.children.length === 1 && g.children[0].expected > 0) {
        g.expected = g.children[0].expected;
      } else if (exp) {
        g.expected = computeLocalCombinedExpected(exp, g.spec, formVal, variantProgress, activeVariantKeys);
      } else {
        g.expected = 0;
      }
      g.label = (g.spec && g.spec.label) || (g.children[0] && (g.children[0].label || g.children[0].id)) || ("#" + (k + 1));
    }
    return groups;
  }

  function renderDashTargetsAndLiveVariants(v, st) {
    var box = $("dashTargets");
    var varHost = $("liveVariantsWrap");
    var groups = buildLiveTargetGroups(v, st);

    if (!groups.length) {
      if (lastLiveTargetsSig !== "empty") {
        lastLiveTargetsSig = "empty";
        clearEl(box);
        box.appendChild(makeEmptyState("empty_targets_title", "empty_targets_sub"));
      }
      if (varHost && lastLiveVariantsSig !== "empty") {
        lastLiveVariantsSig = "empty";
        clearEl(varHost);
      }
      return;
    }

    var countLen = groups.length;
    if (selectedLiveTargetIdx >= countLen) selectedLiveTargetIdx = 0;
    var formVal = (v && v.spec && v.spec.form) || (st && st.form) || "uq";

    var runSig = (v && (v.launch_id || v.run || v.job_id)) || "";
    var structParts = [runSig, currentLang, formVal, String(selectedLiveTargetIdx), String(!!(st && st.targets_truncated))];
    for (var si = 0; si < countLen; si++) {
      var gg = groups[si];
      var patSig = gg.spec ? ((gg.spec.prefixes || []).join(",") + "/" + (gg.spec.suffixes || []).join(",")) : "";
      structParts.push(gg.label + ":" + patSig + ":" + Math.round(gg.expected || 0) + ":" + gg.countStr);
    }
    var targetsSig = structParts.join("|");

    if (targetsSig !== lastLiveTargetsSig) {
      lastLiveTargetsSig = targetsSig;
      clearEl(box);
      for (var i = 0; i < countLen; i++) {
        (function (idx) {
          var g = groups[idx];
          var stSpec = g.spec;
          var isSel = idx === selectedLiveTargetIdx;

          var row = el("button", "capsule-row compact clickable" + (isSel ? " selected" : ""));
          row.type = "button";
          row.setAttribute("data-live-target-row", String(idx));

          var main = el("div", "row-main");
          var title = el("div", "row-title");
          if (stSpec && ((stSpec.prefixes && stSpec.prefixes.length) || (stSpec.suffixes && stSpec.suffixes.length))) {
            title.appendChild(makeTargetPatInline(stSpec, formVal, g.label));
          } else {
            title.appendChild(el("span", "", g.label));
          }
          main.appendChild(title);

          if (g.expected > 0) {
            main.appendChild(el("div", "row-sub tabular", "~" + formatCompactCount(g.expected) + " " + tr("unit_phrases")));
          }
          var tCount = parseTargetCount(g.countStr);
          if (tCount > 1) {
            var prog = el("progress", "thin-progress");
            prog.max = tCount;
            prog.value = Math.min(tCount, g.hits || 0);
            prog.setAttribute("data-live-target-progress", String(idx));
            main.appendChild(prog);
          }
          row.appendChild(main);

          var right = el("div", "row-right tabular");
          var rightValWrap = el("span", "row-right");
          rightValWrap.setAttribute("data-live-target-right", String(idx));
          right.appendChild(rightValWrap);
          right.appendChild(svgIcon("ic-chevron-right", "ic ic-xs row-chev"));
          row.appendChild(right);

          row.addEventListener("click", function () {
            if (selectedLiveTargetIdx === idx) return;
            selectedLiveTargetIdx = idx;
            inspectorState.live.query = "";
            inspectorState.live.page = 1;
            lastLiveTargetsSig = "";
            lastLiveVariantsSig = "";
            renderDashTargetsAndLiveVariants(v, st);
          });
          box.appendChild(row);
        })(i);
      }

      if (st && st.targets_truncated) {
        box.appendChild(el("div", "inst-pos-row", tr("targets_truncated_note")));
      }
    }

    // Update target hit counts, progress bars & done labels in place without rebuilding rows
    for (var ui = 0; ui < countLen; ui++) {
      var gItem = groups[ui];
      var gCount = parseTargetCount(gItem.countStr);
      var pNode = box.querySelector('[data-live-target-progress="' + ui + '"]');
      if (pNode && gCount > 1) {
        pNode.max = gCount;
        pNode.value = Math.min(gCount, gItem.hits || 0);
      }
      var rNode = box.querySelector('[data-live-target-right="' + ui + '"]');
      if (!rNode) continue;
      var nextKey = currentLang + "|" + String(gItem.hits || 0) + "|" + gItem.countStr + "|" + String(!!gItem.done);
      if (rNode.getAttribute("data-val-sig") === nextKey) continue;
      rNode.setAttribute("data-val-sig", nextKey);
      clearEl(rNode);
      if (gItem.children.length > 0) {
        rNode.appendChild(buildTargetProgressNode({ hits: gItem.hits, count: gItem.countStr, done: gItem.done }, true));
      }
    }

    // Rebuild live variants inspector ONLY when selected target spec/progress/form/lang changes
    if (varHost) {
      var activeG = groups[selectedLiveTargetIdx] || null;
      var activeSpecT = activeG ? activeG.spec : null;
      var liveRate = (st && st.rate > 0) ? st.rate : 0;
      var liveExpected = activeG ? (activeG.expected || 0) : 0;
      var vpSig = activeG ? JSON.stringify(activeG.variantProgress || {}) : "";
      var vSig = currentLang + "|" + formVal + "|" + String(selectedLiveTargetIdx) + "|" + Math.round(liveExpected) + "|" + vpSig + "|" + (activeSpecT ? JSON.stringify(activeSpecT) : "none");
      if (vSig !== lastLiveVariantsSig) {
        lastLiveVariantsSig = vSig;
        if (activeSpecT) {
          renderVariantsInspector(varHost, {
            scope: "live",
            target: activeSpecT,
            editable: false,
            form: formVal,
            rate: liveRate,
            expected: liveExpected,
            variantProgress: activeG ? activeG.variantProgress : null,
            activeVariantKeys: activeG ? activeG.activeVariantKeys : null
          });
        } else {
          clearEl(varHost);
          varHost.appendChild(makeEmptyState("empty_targets_title", "empty_targets_sub"));
        }
      } else if (liveRate > 0) {
        var liveEsts = varHost.querySelectorAll("[data-variant-est-key]");
        for (var le = 0; le < liveEsts.length; le++) {
          var lnode = liveEsts[le];
          var lexp = parseFloat(lnode.getAttribute("data-variant-expected") || "0");
          if (!(lexp > 0)) continue;
          clearEl(lnode);
          lnode.appendChild(el("strong", "", "~" + formatDuration(lexp / liveRate)));
          lnode.appendChild(el("span", "", formatCompactCount(lexp)));
        }
        var liveSumNode = varHost.querySelector("[data-live-summary-expected]");
        if (liveSumNode) {
          var sumExp = parseFloat(liveSumNode.getAttribute("data-live-summary-expected") || "0");
          if (sumExp > 0) fillReadOnlyInspectorSummary(liveSumNode, sumExp, liveRate);
        }
      }
    }
  }

  function renderDashHits(v, st) {
    var box = $("dashHits");
    var hits = (st && st.recent_hits) ? st.recent_hits : [];
    var cntEl = $("liveHitsCount");
    if (cntEl) {
      var totalHits = st ? (st.hits || hits.length) : 0;
      cntEl.textContent = formatNumber(totalHits);
      cntEl.classList.toggle("hidden", totalHits <= 0);
    }
    var ctx = {
      checkpoint: (st && st.checkpoint) || "",
      jobDir: (st && st.job_dir) || (v && v.job_dir) || "",
      form: (v && v.spec && v.spec.form) || (st && st.form) || "uq",
      mode: (st && st.mode) || (v && v.spec && v.spec.mode) || "",
      net: (st && st.net) || (v && v.spec && v.spec.net) || "",
      verify: !!(st && st.verify === true),
      specTargets: getDisplaySpecTargets(v && v.spec)
    };
    var hitsSig = currentLang + "|" + ctx.form + "|" + ctx.mode + "|" + ctx.net + "|" + String(ctx.verify) + "|" + ctx.checkpoint + "|" + JSON.stringify(hits);
    if (hitsSig === lastLiveHitsSig) return;
    lastLiveHitsSig = hitsSig;

    clearEl(box);
    if (!hits.length) {
      box.appendChild(makeEmptyState("empty_hits_title", "empty_hits_sub"));
      return;
    }
    for (var i = 0; i < hits.length; i++) {
      box.appendChild(buildHitCard(hits[i], ctx));
    }
  }

  function isLiveCpuOnly(v, st) {
    if (!v || !v.active) return false;
    if ((v && v.spec && v.spec.backend === "cpu") || (st && String(st.backend || "").toLowerCase() === "cpu")) {
      return true;
    }
    if (st && st.devices && st.devices.length > 0) {
      for (var cd = 0; cd < st.devices.length; cd++) {
        if (String(st.devices[cd].backend || "").toLowerCase() !== "cpu") return false;
      }
      return true;
    }
    if (st && st.gpu && /host\s*cpu/i.test(st.gpu)) {
      return true;
    }
    return false;
  }

  function renderRunningConfigSpoiler(v, st) {
    var sumEl = $("runningConfigSummary");
    var bodyEl = $("runningConfigBody");
    if (!sumEl || !bodyEl) return;
    var mode = (st && st.mode) || (v && v.spec && v.spec.mode) || "tg-wallet";
    var form = formatFormLabel((st && st.form) || (v && v.spec && v.spec.form) || "uq");
    var pwr = (st && st.power) || (v && v.spec && v.spec.power) || 65;
    var cpuOnly = isLiveCpuOnly(v, st);
    var gpuName = (st && st.devices && st.devices.length > 1)
      ? (String(st.devices.length) + " " + tr("unit_devices_short"))
      : ((st && st.gpu) || ("GPU " + ((st && st.device) || 0)));
    var th = (st && st.threads) || (v && v.spec && (v.spec.threads || v.spec.cpu_threads)) || 0;
    var tries = (v && v.spec && v.spec.tries) || 0;
    var stopAfter = (v && v.spec && v.spec.stop_after) || 0;
    var cfgSig = [currentLang, mode, form, String(pwr), String(cpuOnly), gpuName, String(th), String(tries), String(stopAfter)].join("|");
    if (cfgSig === lastRunConfigSig) return;
    lastRunConfigSig = cfgSig;

    sumEl.textContent = mode + ", " + form + ", " + gpuName;
    clearEl(bodyEl);
    var rows = [
      [tr("field_mode"), mode],
      [tr("field_form"), form],
      [tr("field_devices_unified"), gpuName]
    ];
    if (!cpuOnly) rows.push([tr("field_power"), String(pwr) + "%"]);
    if (th > 0) rows.push([tr("field_threads"), formatNumber(th)]);
    if (tries > 0) rows.push([tr("field_tries_short"), formatCompactCount(tries)]);
    if (stopAfter > 0) rows.push([tr("field_stop_short"), formatCompactCount(stopAfter)]);
    for (var i = 0; i < rows.length; i++) {
      var r = el("div", "row-between");
      r.appendChild(el("span", "row-sub", rows[i][0]));
      r.appendChild(el("span", "row-val bright tabular", rows[i][1]));
      bodyEl.appendChild(r);
    }
  }

  function renderView(v) {
    statusGen++;
    currentView = v;
    checkNotifications(v);
    var st = v && v.status ? v.status : null;
    var state = (v && v.overlay_state) || (st && st.state) || (v && v.phase) || "idle";
    var isActive = !!(v && v.active);
    var isStopping = state === "stopping";
    var isReadOnly = !!(v && v.active && v.read_only);
    if (isActive) idleStatusCleared = false;

    var uiState = "idle";
    if (isStopping) uiState = "stopping";
    else if (isActive) uiState = "running";
    else if (state === "failed") uiState = "failed";
    document.documentElement.setAttribute("data-state", uiState);

    setTimerRunning(isActive, (v && v.run) || (st && st.run) || "");

    // Toggle Idle vs Live panes smoothly
    $("searchIdleLeft").classList.toggle("hidden", isActive);
    $("searchIdleRight").classList.toggle("hidden", isActive);
    $("searchLiveLeft").classList.toggle("hidden", !isActive);
    $("searchLiveRight").classList.toggle("hidden", !isActive);

    $("roBadge").classList.toggle("hidden", !isReadOnly);
    $("btnPowerToggle").disabled = powerToggleBusy || isReadOnly || isStopping;
    if ($("btnRunBench")) $("btnRunBench").disabled = isActive || isReadOnly;

    // Live GPU power visibility (hidden if CPU-only)
    var liveCpuOnly = isLiveCpuOnly(v, st);
    if ($("livePowerBlock")) $("livePowerBlock").classList.toggle("hidden", liveCpuOnly);

    if (!isActive || isStopping) {
      if (livePowerTimer) { clearTimeout(livePowerTimer); livePowerTimer = null; }
    }
    if ($("fPowerLive")) {
      $("fPowerLive").disabled = isReadOnly || isStopping;
      var activeRunKey = (v && (v.launch_id || v.run)) || "";
      if (isActive && st && st.power >= 1 && st.power <= 100 && activeRunKey && activeRunKey !== lastSyncedPowerRun && !livePowerTimer) {
        lastSyncedPowerRun = activeRunKey;
        $("fPowerLive").value = String(st.power);
        $("livePowerVal").textContent = String(st.power) + "%";
        $("fPower").value = String(st.power);
        updateAdvancedSummary();
      } else if (!isActive) {
        lastSyncedPowerRun = "";
      }
    }
    if (wasViewActive && !isActive) {
      refreshBenchProfiles();
      if (activeTab === "history") loadJobs();
      if (activeTab === "logs") refreshLogs(selectedLogFile);
    }
    wasViewActive = isActive;

    syncNavHitsBadge();

    if (isActive) {
      renderRunningConfigSpoiler(v, st);
      syncLiveRightTabs();
      var unverChip = $("mUnverifiedChip");
      var skipChip = $("mSkippedChip");
      var metaRow = $("mLiveMetaRow");
      var posRow = $("mPositionRow");
      var devStrip = $("mDevicesStrip");
      var etaBlock = $("mEtaBlock");
      var miniMetrics = $("liveMiniMetrics");

      if (st) {
        $("mRate").textContent = st.rate ? formatNumber(st.rate) : "0";
        var chancePct = 0;
        var chanceStr = EM_DASH;
        if (typeof st.chance === "number" && isFinite(st.chance)) {
          chancePct = Math.max(0, Math.min(100, st.chance * 100));
          chanceStr = formatPercent(st.chance);
        }
        $("mChance").textContent = chanceStr;
        $("chanceProgress").value = chancePct;
        $("mPhrases").textContent = formatIntString(st.phrases || "0");

        if (st.expected_phrases > 0 && st.rate > 0) {
          $("mAvgTime").textContent = "~" + formatDuration(st.expected_phrases / st.rate);
          $("mAvgTime").classList.remove("muted");
        } else {
          $("mAvgTime").textContent = EM_DASH;
          $("mAvgTime").classList.add("muted");
        }

        if (typeof st.checkpoint_age_s === "number" && st.checkpoint_age_s >= 0) {
          $("mCkptAge").textContent = formatCheckpointAge(st.checkpoint_age_s);
          $("mCkptAge").classList.remove("muted");
        } else {
          $("mCkptAge").textContent = EM_DASH;
          $("mCkptAge").classList.add("muted");
        }

        var hasBound = st.end !== null && st.end !== undefined && st.end !== "";
        if (etaBlock) etaBlock.classList.toggle("hidden", !hasBound);
        if (miniMetrics) miniMetrics.classList.toggle("no-eta", !hasBound);
        if (hasBound) {
          if (st.rate > 0) {
            var remNum = 0;
            var endB = parseUintBig(st.end);
            var idxB = parseUintBig(st.index || "0");
            if (typeof BigInt !== "undefined" && typeof endB === "bigint" && typeof idxB === "bigint") {
              remNum = endB > idxB ? Number(endB - idxB) : 0;
            } else {
              remNum = parseFloat(st.end) - parseFloat(st.index || "0");
            }
            $("mEta").textContent = remNum > 0 ? formatDuration(remNum / st.rate) : tr("unit_zero_sec");
            $("mEta").classList.remove("muted");
          } else {
            $("mEta").textContent = EM_DASH;
            $("mEta").classList.add("muted");
          }
        }

        var hasUnverified = (st.hits || 0) > 0 && (st.verify === false || (st.verified || 0) < (st.hits || 0));
        var skippedN = st.skipped || 0;
        if (unverChip) {
          if (hasUnverified) {
            unverChip.textContent = tr("badge_unverified");
            unverChip.classList.remove("hidden");
          } else {
            unverChip.classList.add("hidden");
          }
        }
        if (skippedN > 0) {
          skipChip.textContent = tr("metric_skipped_short", { n: formatNumber(skippedN) });
          skipChip.classList.remove("hidden");
        } else {
          skipChip.classList.add("hidden");
        }
        if (metaRow) metaRow.classList.toggle("hidden", (!unverChip || unverChip.classList.contains("hidden")) && skipChip.classList.contains("hidden"));

        clearEl(devStrip);
        if (st.devices && st.devices.length > 1) {
          var rateUnit = tr("unit_per_sec_short");
          for (var di = 0; di < st.devices.length; di++) {
            var sd = st.devices[di];
            var chip = el("span", "mon-dev-chip");
            chip.appendChild(el("span", "", "#" + String(sd.index) + " " + formatBackendName(sd.backend || "")));
            chip.appendChild(el("strong", "", (sd.rate ? formatNumber(sd.rate) : "0") + rateUnit));
            devStrip.appendChild(chip);
          }
          devStrip.classList.remove("hidden");
        } else {
          devStrip.classList.add("hidden");
        }

        var idxStr = String(st.index || "0");
        var confStr = String(st.confirmed || "0");
        var phrStr = String(st.phrases || "0");
        if (idxStr !== phrStr || idxStr !== confStr) {
          clearEl(posRow);
          appendMetaSpans(posRow, [
            tr("metric_position") + " #" + formatIntString(idxStr),
            idxStr !== confStr ? (tr("metric_confirmed_short") + " #" + formatIntString(confStr)) : null
          ]);
          posRow.classList.remove("hidden");
        } else {
          posRow.classList.add("hidden");
        }

        renderDashTargetsAndLiveVariants(v, st);
        renderDashHits(v, st);
      } else {
        $("mRate").textContent = "0";
        $("mChance").textContent = EM_DASH;
        $("chanceProgress").value = 0;
        $("mPhrases").textContent = "0";
        $("mAvgTime").textContent = EM_DASH;
        $("mCkptAge").textContent = EM_DASH;
        if (etaBlock) etaBlock.classList.add("hidden");
        if (miniMetrics) miniMetrics.classList.add("no-eta");
        if (metaRow) metaRow.classList.add("hidden");
        devStrip.classList.add("hidden");
        posRow.classList.add("hidden");
        renderDashTargetsAndLiveVariants(v, null);
        renderDashHits(v, null);
      }
    }

    updateOrbSummary();

    var errMsg = (v && v.overlay_message) || (st && st.state === "failed" && st.message) || "";
    if (errMsg) {
      var errRunKey = (v && (v.launch_id || v.run || v.job_id)) || "";
      var errKey = errRunKey + "|" + errMsg;
      if (errKey !== lastShownErrorKey) {
        lastShownErrorKey = errKey;
        showError(errMsg);
      }
    }
  }

  /* ==================== LOGS (2-PANE SESSIONS + LIQUID GLASS TERM POPOVER) ==================== */
  function pad2(n) { return n < 10 ? "0" + n : String(n); }
  function nowHms() {
    var d = new Date();
    return pad2(d.getHours()) + ":" + pad2(d.getMinutes()) + ":" + pad2(d.getSeconds());
  }

  function extractLineTimestamp(line) {
    var m = String(line || "").match(/^\s*\[([01]\d|2[0-3]):([0-5]\d):([0-5]\d)\]/);
    if (m) return m[1] + ":" + m[2] + ":" + m[3];
    return "";
  }

  function stripLeadingTimestamp(line) {
    return String(line || "").replace(/^\s*\[(?:[01]\d|2[0-3]):[0-5]\d:[0-5]\d\]\s*/, "");
  }

  function normalizeDisplayPath(p) {
    var s = String(p || "");
    if (/^[A-Za-z]:[\\/]/.test(s)) {
      return s.replace(/\//g, "\\");
    }
    return s;
  }

  function shortDisplayPath(p) {
    var norm = normalizeDisplayPath(p).replace(/[\\/]+$/, "");
    var parts = norm.split(/[\\/]/);
    return parts[parts.length - 1] || norm;
  }

  function classifyLogLine(line) {
    var trimmed = String(line || "").trim();
    var low = trimmed.toLowerCase();
    // Handle HIT lines before generic warn/danger checks so target names/paths like "WARN" never override dot color.
    if (/^hit\b/i.test(trimmed)) {
      if (/\bcannot write\b|\ball hit directories failed\b/i.test(low)) return { node: "danger" };
      if (/;\s*not saved\b|\bnot saved\b|\bunverified\b/i.test(low)) return { node: "warn" };
      return { node: "ok" };
    }
    if (/^\s*warning:/i.test(trimmed)) {
      return { node: "warn" };
    }
    if (/\b(?:error|failed|fatal|cannot|busy)\b|ошибка|провален|не удалось/i.test(low)) {
      return { node: "danger" };
    }
    if (/\bunverified\b|\bwarning\b|\bwarn\b|low_cu_igpu|timeout|skipped|no batch finished|external verifier did not confirm|пропущен|неподтвержд/i.test(low)) {
      return { node: "warn" };
    }
    if (/self-test ok|self-test пройден|passed|all target counts reached|самотест.*ok|достигнут/i.test(low)) {
      return { node: "ok" };
    }
    if (/^\s*bench\b.*(?:phrases\/s|фраз\/с)/i.test(trimmed)) {
      return { node: "accent" };
    }
    return { node: "" };
  }

  function isTechPathLine(line) {
    return /^\s*(job folder:|checkpoint saved:|checkpoint сохранён:|resume with:|session report:|deterministic range:|папка задания:|чекпоинт сохранён:|продолжить:|отчёт сессии:|детерминированный диапазон:)/i.test(line);
  }

  function closeTermPopover(restoreFocus) {
    var pop = $("termPopover");
    var prevBtn = activeTermBtn;
    var hadFocus = !!(pop && pop.contains(document.activeElement));
    setOverlayOpen(pop, false);
    if (activeTermBtn) {
      activeTermBtn.classList.remove("open");
      activeTermBtn = null;
    }
    if (prevBtn && prevBtn.isConnected && !prevBtn.closest("[inert]") && (restoreFocus === true || (hadFocus && restoreFocus !== false))) {
      try { prevBtn.focus(); } catch (e) {}
    }
  }

  function openTermPopover(btn, termKey, labelText) {
    var pop = $("termPopover");
    if (!pop) return;
    if (activeTermBtn === btn && pop.classList.contains("is-open")) {
      closeTermPopover(true);
      return;
    }
    closeTermPopover(false);
    activeTermBtn = btn;
    btn.classList.add("open");
    $("termPopTitle").textContent = labelText;
    $("termPopDesc").textContent = tr(termKey);
    var noteEl = $("termPopNote");
    if (noteEl) {
      var noteKey = termKey + "_note";
      if (dict[noteKey]) {
        noteEl.textContent = tr(noteKey);
        noteEl.classList.remove("hidden");
      } else {
        noteEl.textContent = "";
        noteEl.classList.add("hidden");
      }
    }

    // Position liquid-glass popover cleanly within viewport bounds before revealing
    var rect = btn.getBoundingClientRect();
    var popRect = pop.getBoundingClientRect();
    var top = rect.bottom + 8;
    if (top + popRect.height > window.innerHeight - 14) {
      top = Math.max(14, rect.top - popRect.height - 8);
    }
    var left = rect.left;
    if (left + popRect.width > window.innerWidth - 14) {
      left = Math.max(14, window.innerWidth - popRect.width - 14);
    }
    pop.style.top = String(Math.round(top)) + "px";
    pop.style.left = String(Math.round(left)) + "px";
    setOverlayOpen(pop, true);
    var closeTermBtn = $("btnCloseTermPop");
    if (closeTermBtn) {
      try { closeTermBtn.focus(); } catch (e) {}
    }
  }

  function appendTokenizedLogText(container, text) {
    var re = /([A-Za-z]:[\\/][^\s;,"')]+|self-test OK|self-test пройден|UNVERIFIED HIT|UNVERIFIED|low_cu_igpu|PBKDF2|SLIP-10|Ed25519|\bcheckpoint\b|\bbatch\s+\d+|пакет\s+\d+|\b(?:UQ|EQ|0Q|kQ)[0-9A-Za-z_-]{46}\b|\b\d+(?:\.\d+)?\s*(?:phrases\/s|фраз\/с)|\b\d+%\b)/gi;
    var last = 0;
    var m;
    while ((m = re.exec(text)) !== null) {
      if (m.index > last) container.appendChild(document.createTextNode(text.slice(last, m.index)));
      var tok = m[0];
      var low = tok.toLowerCase();
      if (/^[a-z]:[\\/]/i.test(tok)) {
        var trail = "";
        var tm = /([.:!?\]\)]+)$/.exec(tok);
        if (tm) {
          trail = tm[1];
          tok = tok.slice(0, -trail.length);
        }
        var normP = normalizeDisplayPath(tok);
        var pathEl = el("span", "log-path", shortDisplayPath(normP));
        pathEl.title = normP;
        container.appendChild(pathEl);
        if (trail) container.appendChild(document.createTextNode(trail));
      } else if (/^(?:uq|eq|0q|kq)[0-9a-z_-]{46}$/i.test(tok)) {
        var pill = el("span", "log-addr-pill");
        pill.appendChild(document.createTextNode(tok.slice(0, 6) + "\u2026" + tok.slice(-6)));
        var cBtn = el("button", "icon-btn xs");
        cBtn.type = "button";
        cBtn.setAttribute("aria-label", tr("log_copy_addr"));
        cBtn.title = tr("log_copy_addr");
        cBtn.appendChild(svgIcon("ic-copy", "ic ic-xs"));
        (function (addr, b) {
          b.addEventListener("click", function () {
            copyText(addr).then(function (ok) { if (ok) flashIconCopy(b); });
          });
        })(tok, cBtn);
        pill.appendChild(cBtn);
        container.appendChild(pill);
      } else if (low === "self-test ok" || low === "self-test пройден" || low === "low_cu_igpu" || low.indexOf("unverified") === 0 ||
                 low === "pbkdf2" || low === "slip-10" || low === "ed25519" || low === "checkpoint" ||
                 low.indexOf("batch ") === 0 || low.indexOf("пакет ") === 0) {
        var tKey = "log_term_selftest";
        if (low === "low_cu_igpu") tKey = "log_term_lowcu";
        else if (low.indexOf("unverified") === 0) tKey = "log_term_unverified";
        else if (low === "pbkdf2") tKey = "log_term_pbkdf2";
        else if (low === "slip-10") tKey = "log_term_slip10";
        else if (low === "ed25519") tKey = "log_term_ed25519";
        else if (low === "checkpoint") tKey = "log_term_checkpoint";
        else if (low.indexOf("batch ") === 0 || low.indexOf("пакет ") === 0) tKey = "log_term_batch";
        var tb = el("button", "log-term", tok);
        tb.type = "button";
        (function (btn, key, lbl) {
          btn.addEventListener("click", function (ev) {
            ev.stopPropagation();
            openTermPopover(btn, key, lbl);
          });
        })(tb, tKey, tok);
        container.appendChild(tb);
      } else if (/(?:phrases\/s|фраз\/с)$/i.test(tok)) {
        container.appendChild(el("span", "log-tok-accent tabular", tok));
      } else {
        container.appendChild(el("span", "log-tok-num", tok));
      }
      last = m.index + tok.length;
    }
    if (last < text.length) container.appendChild(document.createTextNode(text.slice(last)));
  }

  function renderStructuredLog(feedEl, rawText, opts) {
    if (!feedEl) return;
    clearEl(feedEl);
    var lines = String(rawText || "").split(/\r?\n/);
    var cleaned = [];
    for (var i = 0; i < lines.length; i++) {
      if (lines[i].trim() !== "") cleaned.push({ idx: i, text: lines[i] });
    }
    if (!cleaned.length) {
      feedEl.classList.add("hidden");
      return;
    }

    var tsArr = (opts && opts.timestamps) || null;
    var defaultTs = (opts && opts.defaultTs) || "";

    var idx = 0;
    while (idx < cleaned.length) {
      var item = cleaned[idx];
      if (isTechPathLine(item.text)) {
        var group = [];
        while (idx < cleaned.length && isTechPathLine(cleaned[idx].text)) {
          group.push(cleaned[idx].text.replace(/[A-Za-z]:[\\/][^\s;,"')]+/g, normalizeDisplayPath));
          idx++;
        }
        var row = el("div", "log-entry log-entry-meta");
        row.appendChild(el("span", "dot log-entry-dot is-spacer"));
        var body = el("div", "log-body");
        var det = document.createElement("details");
        det.className = "log-tech";
        var sum = document.createElement("summary");
        sum.textContent = tr("log_tech_paths") + " (" + group.length + ")";
        var pre = document.createElement("pre");
        pre.textContent = group.join("\n");
        det.appendChild(sum);
        det.appendChild(pre);
        body.appendChild(det);
        row.appendChild(body);
        feedEl.appendChild(row);
        continue;
      }

      var rawLine = item.text;
      var lineTs = extractLineTimestamp(rawLine);
      var ts = lineTs || (tsArr && tsArr[item.idx]) || defaultTs;
      var displayLine = lineTs ? stripLeadingTimestamp(rawLine) : rawLine;
      var cls = classifyLogLine(displayLine);
      var row2 = el("div", "log-entry");
      row2.appendChild(el("span", "dot log-entry-dot" + (cls.node ? " " + cls.node : "")));
      var body2 = el("div", "log-body");
      var lineEl = el("div", "log-line");
      appendTokenizedLogText(lineEl, displayLine);
      body2.appendChild(lineEl);
      row2.appendChild(body2);
      if (ts) row2.appendChild(el("span", "log-ts", ts));
      feedEl.appendChild(row2);
      idx++;
    }
    feedEl.classList.remove("hidden");
  }

  function renderLogSessionsList(sessions, curFile) {
    var box = $("logSessionsList");
    if (!box) return;
    clearEl(box);
    if (!sessions || !sessions.length) {
      box.appendChild(makeEmptyState("empty_logs_title", "empty_logs_sub"));
      return;
    }
    for (var i = 0; i < sessions.length; i++) {
      (function (s) {
        var isSel = s.name === curFile;
        var row = el("button", "capsule-row compact clickable" + (isSel ? " selected" : ""));
        row.type = "button";

        var main = el("div", "row-main");
        var title = el("div", "row-title");
        if (s.active) title.appendChild(el("span", "dot accent"));
        var sessDate = formatHumanDate(s.name);
        if (sessDate === s.name && s.mod_time) sessDate = formatHumanDate(s.mod_time);
        title.appendChild(el("span", "", sessDate));
        main.appendChild(title);
        main.appendChild(el("div", "row-sub mono", s.name));
        row.appendChild(main);

        var right = el("div", "row-right");
        if (s.active) right.appendChild(el("span", "tag accent", tr("status_running")));
        else right.appendChild(el("span", "row-val tabular", formatBytes(s.size)));
        right.appendChild(svgIcon("ic-chevron-right", "ic ic-xs row-chev"));
        row.appendChild(right);

        row.addEventListener("click", function () {
          selectedLogFile = s.name;
          refreshLogs(s.name);
        });
        box.appendChild(row);
      })(sessions[i]);
    }
  }

  function renderMainLogs(data) {
    var box = $("logBox");
    var feed = $("logFeed");
    var empty = $("logsEmpty");
    var header = $("logsStreamHeader");
    var titleEl = $("logsStreamTitle");
    var lines = (data && data.lines) ? data.lines : [];
    var sessions = (data && data.sessions) ? data.sessions : [];
    var curFile = (data && data.selected_file) || selectedLogFile || "";
    selectedLogFile = curFile;
    renderLogSessionsList(sessions, curFile);

    lastLogsRawText = lines.join("\n");
    if (!lines.length) {
      if (header) header.classList.add("hidden");
      box.textContent = "";
      box.classList.add("hidden");
      clearEl(feed);
      feed.classList.add("hidden");
      clearEl(empty);
      empty.appendChild(makeEmptyState("empty_logs_title", "empty_logs_sub"));
      empty.classList.remove("hidden");
      return;
    }
    empty.classList.add("hidden");
    if (header && titleEl) {
      var hdrText = tr("log_session_title");
      if (curFile) {
        var fmtCur = formatHumanDate(curFile);
        if (fmtCur === curFile) {
          for (var si = 0; si < sessions.length; si++) {
            if (sessions[si].name === curFile && sessions[si].mod_time) {
              fmtCur = formatHumanDate(sessions[si].mod_time);
              break;
            }
          }
        }
        hdrText = fmtCur;
      }
      titleEl.textContent = hdrText;
      header.classList.remove("hidden");
    }
    box.textContent = lastLogsRawText;
    if ($("logsStreamSub")) $("logsStreamSub").classList.toggle("hidden", logViewMode === "raw");
    if (logViewMode === "raw") {
      feed.classList.add("hidden");
      box.classList.remove("hidden");
    } else {
      box.classList.add("hidden");
      renderStructuredLog(feed, lastLogsRawText);
    }
  }

  async function refreshLogs(fileOverride) {
    var seq = ++logsSeq;
    try {
      var q = fileOverride ? ("?file=" + encodeURIComponent(fileOverride)) : "";
      var data = await api("GET", "/api/v1/logs" + q);
      if (seq !== logsSeq) return;
      lastLogsData = data;
      renderMainLogs(data);
    } catch (e) {
      if (seq !== logsSeq) return;
      if (fileOverride) {
        selectedLogFile = "";
        refreshLogs("");
      }
    }
  }

  /* ==================== HISTORY (2 PANES, UNIFIED INSPECTOR, NO DUPLICATE MODAL) ==================== */
  function jobCompatKey(j) {
    var sp = (j && j.ui_job && j.ui_job.spec) ? j.ui_job.spec : null;
    var mode = (sp && sp.mode) || (j && j.mode) || "";
    var form = (sp && sp.form) || (j && j.status && j.status.form) || "uq";
    var net = (sp && sp.net) || (j && j.status && j.status.net) || "mainnet";
    return mode + "|" + form.toLowerCase() + "|" + net.toLowerCase();
  }

  function activeMergeCompat() {
    var keys = Object.keys(selectedMergePaths);
    if (!keys.length) return "";
    for (var i = 0; i < historyJobs.length; i++) {
      if (historyJobs[i].checkpoint_path === keys[0]) return jobCompatKey(historyJobs[i]);
    }
    return "";
  }

  function updateMergeButton() {
    var n = Object.keys(selectedMergePaths).length;
    var btn = $("btnMergeJobs");
    var lbl = $("btnMergeJobsLabel");
    var cancelBtn = $("btnCancelMerge");
    var hintEl = $("historyMergeHint");
    if (!btn || !lbl) return;
    if (!mergeSelectMode) {
      btn.disabled = false;
      lbl.textContent = tr("btn_merge");
      if (cancelBtn) cancelBtn.classList.add("hidden");
      if (hintEl) hintEl.classList.add("hidden");
    } else {
      btn.disabled = n < 2;
      lbl.textContent = n >= 2 ? tr("btn_merge_n", { n: n }) : tr("btn_merge_pick", { n: n });
      if (cancelBtn) cancelBtn.classList.remove("hidden");
      if (hintEl) hintEl.classList.remove("hidden");
    }
  }

  function exitMergeMode(opts) {
    mergeSelectMode = false;
    selectedMergePaths = {};
    updateMergeButton();
    if (!(opts && opts.skipRender)) {
      renderHistoryList(opts);
    }
    if (opts && opts.restoreFocus && $("btnMergeJobs")) {
      try { $("btnMergeJobs").focus(); } catch (e) {}
    }
  }

  function closeMergeModal() {
    clearEl($("mergeModalList"));
    closeModal("confirmMergeModal");
  }

  function openMergeConfirmModal() {
    var inputs = Object.keys(selectedMergePaths);
    if (inputs.length < 2) return;
    $("mergeModalDesc").textContent = tr("merge_modal_desc", { n: inputs.length });
    var list = $("mergeModalList");
    clearEl(list);
    for (var i = 0; i < historyJobs.length; i++) {
      var j = historyJobs[i];
      if (!j.checkpoint_path || !selectedMergePaths[j.checkpoint_path]) continue;
      var row = el("div", "capsule-row compact");
      var main = el("div", "row-main");
      main.appendChild(el("div", "row-title", formatHumanDate(j.id)));
      main.appendChild(makeMetaRow([
        j.mode || null,
        formatIntString(j.phrases || "0") + " " + tr("unit_phrases")
      ], "row-sub tabular"));
      row.appendChild(main);
      list.appendChild(row);
    }
    openModal("confirmMergeModal");
  }

  async function executeConfirmedMerge() {
    var inputs = Object.keys(selectedMergePaths);
    if (inputs.length < 2) return;
    try {
      var res = await api("POST", "/api/v1/jobs/merge", { inputs: inputs });
      closeMergeModal();
      exitMergeMode({ skipRender: true });
      showOk(tr("job_merged_toast", { id: res.job_id || "" }));
      await loadJobs();
    } catch (e) {
      closeMergeModal();
      showError(e.message);
    }
  }

  function closeDeleteModal() {
    pendingDeleteJob = null;
    $("deleteJobPath").textContent = "";
    closeModal("confirmDeleteModal");
  }

  function openDeleteModal(j) {
    if (!j || !j.dir || j.live) return;
    pendingDeleteJob = j;
    $("deleteJobPath").textContent = j.dir;
    openModal("confirmDeleteModal");
  }

  async function confirmDeleteJob() {
    if (!pendingDeleteJob || !pendingDeleteJob.dir) return;
    var dir = pendingDeleteJob.dir;
    var cp = pendingDeleteJob.checkpoint_path || "";
    var delId = pendingDeleteJob.id;
    try {
      await api("POST", "/api/v1/jobs/delete", { dir: dir });
      if (cp && selectedMergePaths[cp]) delete selectedMergePaths[cp];
      if (selectedJobId === delId) selectedJobId = "";
      updateMergeButton();
      closeDeleteModal();
      showOk(tr("job_deleted_toast"));
      await loadJobs();
    } catch (e) {
      closeDeleteModal();
      showError(e.message);
    }
  }

  function isJobRangeExhausted(j) {
    var st = j && j.status ? j.status : null;
    var reason = (j && j.reason) || (st && st.reason) || "";
    if (reason === "tries_exhausted" || reason === "index_exhausted" || reason === "range_done" || reason === "tries_limit") {
      return true;
    }
    if (!st || st.end === null || st.end === undefined || st.end === "") return false;
    var endV = parseUintBig(st.end);
    var idxV = parseUintBig(st.confirmed !== undefined && st.confirmed !== "" ? st.confirmed : (st.index || "0"));
    if (endV === null || idxV === null) return false;
    return idxV >= endV;
  }

  function isJobTargetsCompleted(j) {
    if (!j) return false;
    var st = j.status || null;
    var state = j.state || (st && st.state) || "";
    var reason = j.reason || (st && st.reason) || "";
    if (reason === "all_targets_done") return true;
    if (st && st.targets && st.targets.length > 0 && !st.targets_truncated) {
      var allDone = true;
      for (var i = 0; i < st.targets.length; i++) {
        if (!st.targets[i].done) { allDone = false; break; }
      }
      if (allDone) return true;
    }
    if (state === "completed") {
      if (reason === "tries_exhausted" || reason === "index_exhausted" || reason === "range_done" || reason === "tries_limit" || isJobRangeExhausted(j)) {
        return false;
      }
      return true;
    }
    return false;
  }

  function minResumeCountNeeded(j) {
    var st = j && j.status ? j.status : null;
    if (st && st.targets && st.targets.length > 0) {
      var minH = null;
      for (var i = 0; i < st.targets.length; i++) {
        var h = Math.max(0, parseInt(st.targets[i].hits, 10) || 0);
        if (minH === null || h < minH) minH = h;
      }
      if (minH !== null) return minH + 1;
    }
    return Math.max(0, parseInt(j && j.hits, 10) || 0) + 1;
  }

  async function confirmResume(targetJob, triesVal, countVal, uiRefs) {
    if (!targetJob || !targetJob.checkpoint_path || resumeBusy) return;
    if (isJobRangeExhausted(targetJob) && !(triesVal > 0)) {
      if (uiRefs && uiRefs.limDet) uiRefs.limDet.open = true;
      if (uiRefs && uiRefs.triesInput) {
        try { uiRefs.triesInput.focus(); } catch (e) {}
      }
      showError(tr("resume_need_tries_err"));
      return;
    }
    if (isJobTargetsCompleted(targetJob)) {
      var minNeed = minResumeCountNeeded(targetJob);
      if (!(countVal >= minNeed)) {
        if (uiRefs && uiRefs.limDet) uiRefs.limDet.open = true;
        if (uiRefs && uiRefs.countInput) {
          try { uiRefs.countInput.focus(); } catch (e) {}
        }
        showError(tr("resume_need_count_err", { min: formatNumber(minNeed) }));
        return;
      }
    }
    var selIdxs = resolveSelectedDeviceIndices();
    var primaryDev = selIdxs.length > 0 ? selIdxs[0] : (parseInt($("fDevice").value, 10) || 0);
    var backendVal = $("fBackend") ? $("fBackend").value : "auto";
    var threadsVal = parseInt($("fThreads").value, 10) || 0;
    var flags = selectionDeviceFlags(selIdxs, backendVal);

    var payload = {
      checkpoint: targetJob.checkpoint_path,
      tries: triesVal > 0 ? triesVal : 0,
      resume_count: countVal > 0 ? countVal : 0,
      power: parseInt($("fPower").value, 10) || 65,
      threads: flags.cpuOnly ? threadsVal : 0,
      device: primaryDev,
      backend: backendVal,
      verify: true,
      lang: currentLang
    };
    if (selIdxs.length > 1) {
      payload.devices = selIdxs;
      if (flags.hasCpu && threadsVal > 0) payload.cpu_threads = threadsVal;
    }
    resumeBusy = true;
    if (uiRefs && uiRefs.resBtn) uiRefs.resBtn.disabled = true;
    try {
      suppressFirstResumeHit = true;
      lastShownErrorKey = "";
      var v = await api("POST", "/api/v1/jobs/resume", payload);
      resetLiveUIState();
      renderView(v);
      switchTab("constructor");
      setTimeout(function () { refreshLogs(""); }, 800);
    } catch (e) {
      suppressFirstResumeHit = false;
      showError(e.message);
    } finally {
      resumeBusy = false;
      if (uiRefs && uiRefs.resBtn && uiRefs.resBtn.isConnected) {
        uiRefs.resBtn.disabled = !!(currentView && currentView.active && !currentView.read_only);
      }
    }
  }

  function loadJobIntoSearch(j) {
    if (!j || !j.ui_job || !j.ui_job.spec) return;
    var sp = j.ui_job.spec;
    if (sp.mode) { $("fMode").value = sp.mode; syncSegControls("fMode"); }
    if (sp.form) { $("fForm").value = sp.form; syncSegControls("fForm"); }
    $("fTries").value = String(sp.tries || 0);
    syncZeroChip("fTries");
    $("fStopAfter").value = String(sp.stop_after || 0);
    syncZeroChip("fStopAfter");

    var srcTargets = getDisplaySpecTargets(sp);
    if (srcTargets && srcTargets.length) {
      targetsState = [];
      for (var i = 0; i < srcTargets.length; i++) {
        var st = srcTargets[i];
        targetsState.push({
          label: st.label || ("t" + (i + 1)),
          prefixes: (st.prefixes || []).join(", "),
          suffixes: (st.suffixes || []).join(", "),
          match: st.match || "and",
          count: (st.count && st.count > 0) ? st.count : 1,
          ignore_case: !!st.ignore_case,
          all_patterns: !!st.all_patterns,
          variantOverrides: {}
        });
      }
      selectedTargetIdx = 0;
    }
    clearIdleRunStatus();
    clearEstimateState();
    inspectorState.search.query = "";
    inspectorState.search.page = 1;
    renderTargetsList();
    renderSelectedTargetEditor();
    renderAllDevicePickers();
    updateAdvancedSummary();
    updateOrbSummary();
    scheduleEstimate();
    switchTab("constructor");
  }

  function renderJobDetail(j, opts) {
    var pane = $("jobDetailPane");
    if (!pane) return;
    clearEl(pane);
    if (!j) {
      pane.appendChild(makeEmptyState("section_history", "history_select_hint"));
      return;
    }

    var spec = (j.ui_job && j.ui_job.spec) ? j.ui_job.spec : null;
    var specTargets = getDisplaySpecTargets(spec);
    var formRaw = (spec && spec.form) || (j.status && j.status.form) || "uq";
    var formTag = formatFormLabel(formRaw);
    var isMerged = !!(j.ui_job && j.ui_job.merged) || String(j.id || "").indexOf("job-merged-") === 0;
    var effState = j.live ? "running" : (j.state || (isMerged ? "merged" : (j.has_checkpoint ? "stopped" : "")));
    var busy = !!(currentView && currentView.active && !currentView.read_only);
    var stateText = effState ? tr("status_" + effState) : EM_DASH;
    var stateCls = effState === "merged" ? "accent" : (effState === "completed" || effState === "running" ? "ok" : (effState === "failed" ? "danger" : "warn"));

    // 1. Open Header directly on #000000 (no wrapping box)
    var topRow = el("div", "row-between");
    var headLeft = el("div", "open-head");
    headLeft.appendChild(el("div", "sec-title-lg", formatHumanDate(j.id)));
    headLeft.appendChild(makeMetaRow([
      j.mode || null,
      formTag,
      j.source === "cli" ? "CLI" : null
    ], "row-sub tabular"));
    topRow.appendChild(headLeft);
    topRow.appendChild(el("span", "tag " + stateCls, stateText));
    pane.appendChild(topRow);

    // 2. Three clean open mini-metrics directly on #000000
    var metrics = el("div", "mini-metrics tabular");

    var m1 = el("div", "mini-metric");
    m1.appendChild(el("span", "metric-label", tr("metric_phrases")));
    m1.appendChild(el("span", "mini-metric-val", formatIntString(j.phrases || "0")));
    metrics.appendChild(m1);

    var m2 = el("div", "mini-metric");
    m2.appendChild(el("span", "metric-label", tr("history_found_label")));
    m2.appendChild(el("span", "mini-metric-val" + (j.hits > 0 ? " ok-txt" : ""), formatNumber(j.hits || 0)));
    metrics.appendChild(m2);

    var m3 = el("div", "mini-metric");
    m3.appendChild(el("span", "metric-label", tr("history_ckpt_label")));
    var ckptVal = (j.ui_job && j.ui_job.merged_from && j.ui_job.merged_from.length)
      ? tr("history_merged_from", { n: formatNumber(j.ui_job.merged_from.length) })
      : tr(j.has_checkpoint ? "val_yes" : "val_no");
    m3.appendChild(el("span", "mini-metric-val", ckptVal));
    metrics.appendChild(m3);

    pane.appendChild(metrics);

    // 3. Clean Actions Row (Delete explicitly disabled when j.live)
    var actRow = el("div", "row-between");
    var actLeft = el("div", "row-flex");
    var actRight = el("div", "row-flex");

    var canResume = !j.live && j.has_checkpoint;
    var resumeUiRefs = { resBtn: null, limDet: null, triesInput: null, countInput: null };
    if (canResume) {
      var resBtn = el("button", "pill-btn sm primary");
      resBtn.type = "button";
      resBtn.disabled = busy || resumeBusy;
      resBtn.appendChild(svgIcon("ic-play", "ic ic-xs"));
      resBtn.appendChild(el("span", "", tr("btn_resume")));
      resumeUiRefs.resBtn = resBtn;
      resBtn.addEventListener("click", function () { confirmResume(j, historyResumeTries, historyResumeCount, resumeUiRefs); });
      actLeft.appendChild(resBtn);
    }
    if (specTargets) {
      var repBtn = el("button", "pill-btn sm");
      repBtn.type = "button";
      repBtn.disabled = !!j.live || busy;
      repBtn.appendChild(svgIcon("ic-refresh", "ic ic-xs"));
      repBtn.appendChild(el("span", "", tr("btn_repeat")));
      repBtn.addEventListener("click", function () { loadJobIntoSearch(j); });
      actLeft.appendChild(repBtn);
    }
    if (j.dir) {
      var fBtn = el("button", "pill-btn sm");
      fBtn.type = "button";
      fBtn.appendChild(svgIcon("ic-folder", "ic ic-xs"));
      fBtn.appendChild(el("span", "", tr("btn_open_folder")));
      fBtn.addEventListener("click", function () { openFolder(j.dir); });
      actLeft.appendChild(fBtn);

      var delBtn = el("button", "pill-btn sm danger-ghost");
      delBtn.type = "button";
      delBtn.disabled = !!j.live;
      delBtn.appendChild(svgIcon("ic-trash", "ic ic-xs"));
      delBtn.appendChild(el("span", "", tr("btn_delete")));
      delBtn.addEventListener("click", function () { openDeleteModal(j); });
      actRight.appendChild(delBtn);
    }
    actRow.appendChild(actLeft);
    actRow.appendChild(actRight);
    pane.appendChild(actRow);

    // 4. Switcher: Found addresses / Masks & variants
    var recentHits = (j.status && j.status.recent_hits && j.status.recent_hits.length)
      ? j.status.recent_hits
      : ((j.disk_hits && j.disk_hits.length) ? j.disk_hits : []);
    var segBar = el("div", "sec-head");
    var seg = el("div", "seg-control");
    var hitsBtn = el("button", "seg-opt seg-opt-with-count" + (historyRightTab === "hits" ? " active" : ""));
    hitsBtn.type = "button";
    hitsBtn.setAttribute("aria-pressed", String(historyRightTab === "hits"));
    var hitsLbl = el("span", "seg-opt-label", tr("tab_found_addresses"));
    hitsLbl.setAttribute("data-i18n", "tab_found_addresses");
    hitsLbl.setAttribute("data-label", tr("tab_found_addresses"));
    hitsBtn.appendChild(hitsLbl);
    if (recentHits.length > 0) {
      hitsBtn.appendChild(el("span", "seg-opt-count tabular", formatNumber(recentHits.length)));
    }
    var varsBtn = el("button", "seg-opt" + (historyRightTab === "variants" ? " active" : ""), tr("tab_masks_variants"));
    varsBtn.type = "button";
    varsBtn.setAttribute("data-i18n", "tab_masks_variants");
    varsBtn.setAttribute("data-label", tr("tab_masks_variants"));
    varsBtn.setAttribute("aria-pressed", String(historyRightTab === "variants"));

    var contentHost = el("div", "pane-section-stack");

    function renderHistoryRightContent() {
      clearEl(contentHost);
      hitsBtn.classList.toggle("active", historyRightTab === "hits");
      hitsBtn.setAttribute("aria-pressed", String(historyRightTab === "hits"));
      varsBtn.classList.toggle("active", historyRightTab === "variants");
      varsBtn.setAttribute("aria-pressed", String(historyRightTab === "variants"));

      if (historyRightTab === "hits") {
        if (!recentHits.length) {
          contentHost.appendChild(makeEmptyState("empty_hits_title", "empty_hits_sub"));
          return;
        }
        var hWrap = el("div", "stack-sm");
        var ctx = {
          checkpoint: j.checkpoint_path || (j.status && j.status.checkpoint) || "",
          jobDir: j.dir || "",
          form: formRaw,
          mode: (j.status && j.status.mode) || j.mode || "",
          net: (j.status && j.status.net) || (spec && spec.net) || "",
          verify: j.status ? (j.status.verify === true) : true,
          specTargets: specTargets
        };
        for (var hi = 0; hi < recentHits.length; hi++) {
          hWrap.appendChild(buildHitCard(recentHits[hi], ctx));
        }
        contentHost.appendChild(hWrap);
      } else {
        if (!specTargets || !specTargets.length) {
          var stTargets = (j.status && j.status.targets) ? j.status.targets : [];
          if (!stTargets.length) {
            contentHost.appendChild(makeEmptyState("empty_targets_title", "empty_targets_sub"));
            return;
          }
          var sList = el("div", "stack-sm");
          for (var si = 0; si < stTargets.length; si++) {
            var sr = el("div", "capsule-row compact");
            sr.appendChild(el("span", "row-title", stTargets[si].label || stTargets[si].id || ("#" + (si + 1))));
            sr.appendChild(buildTargetProgressNode(stTargets[si], true));
            sList.appendChild(sr);
          }
          contentHost.appendChild(sList);
          return;
        }

        // Unified Variants Inspector in History (supports multi-target jobs via target selector pills if >1)
        var histGroups = buildLiveTargetGroups({ spec: spec }, j.status || null);
        var selT = specTargets[0];
        if (specTargets.length > 1) {
          var tPickRow = el("div", "row-flex");
          var chosenIdx = 0;
          var inspWrap = el("div", "");
          var renderPicked = function () {
            var hg = histGroups[chosenIdx] || null;
            renderVariantsInspector(inspWrap, {
              scope: "history",
              target: specTargets[chosenIdx],
              editable: false,
              form: formRaw,
              rate: totalSelectedEstimatedRate(),
              variantProgress: hg ? hg.variantProgress : null,
              activeVariantKeys: hg ? hg.activeVariantKeys : null
            });
          };
          for (var ti = 0; ti < specTargets.length; ti++) {
            (function (tIdx) {
              var pb = el("button", "pill-btn sm" + (tIdx === 0 ? " accent-ghost" : ""), specTargets[tIdx].label || ("#" + (tIdx + 1)));
              pb.type = "button";
              pb.addEventListener("click", function () {
                chosenIdx = tIdx;
                inspectorState.history.query = "";
                inspectorState.history.page = 1;
                var siblings = tPickRow.querySelectorAll("button");
                for (var s = 0; s < siblings.length; s++) siblings[s].classList.toggle("accent-ghost", s === tIdx);
                renderPicked();
              });
              tPickRow.appendChild(pb);
            })(ti);
          }
          contentHost.appendChild(tPickRow);
          contentHost.appendChild(inspWrap);
          renderPicked();
        } else {
          var inspSingle = el("div", "");
          contentHost.appendChild(inspSingle);
          var hg0 = histGroups[0] || null;
          renderVariantsInspector(inspSingle, {
            scope: "history",
            target: selT,
            editable: false,
            form: formRaw,
            rate: totalSelectedEstimatedRate(),
            variantProgress: hg0 ? hg0.variantProgress : null,
            activeVariantKeys: hg0 ? hg0.activeVariantKeys : null
          });
        }
      }
    }

    hitsBtn.addEventListener("click", function () { historyRightTab = "hits"; renderHistoryRightContent(); });
    varsBtn.addEventListener("click", function () { historyRightTab = "variants"; renderHistoryRightContent(); });
    seg.appendChild(hitsBtn);
    seg.appendChild(varsBtn);
    segBar.appendChild(seg);
    pane.appendChild(segBar);
    pane.appendChild(contentHost);
    renderHistoryRightContent();

    // 5. Collapsible Limits Before Resuming Block (replaces duplicate ckptModal)
    var keepLim = (opts && opts.preserveLimits) ? opts.preserveLimits : null;
    historyResumeTries = keepLim ? (keepLim.tries || 0) : 0;
    historyResumeCount = keepLim ? (keepLim.count || 0) : 0;
    if (canResume) {
      var limDet = el("details", "capsule-acc");
      limDet.setAttribute("data-resume-limits", "1");
      if (keepLim && keepLim.open) limDet.open = true;
      resumeUiRefs.limDet = limDet;
      var limSum = el("summary", "capsule-acc-sum compact-sum");
      limSum.appendChild(el("span", "row-title", tr("history_ckpt_limits")));
      limSum.appendChild(svgIcon("ic-chevron-down", "ic ic-sm acc-chev"));
      limDet.appendChild(limSum);

      var limBody = el("div", "capsule-acc-body");
      var r1 = el("div", "setting-row");
      var r1Lbl = el("span", "setting-name-row");
      r1Lbl.appendChild(el("span", "setting-name", tr("ckpt_resume_tries")));
      r1Lbl.appendChild(makeInfoBtn("resume_tries"));
      r1.appendChild(r1Lbl);
      var triesSt = makeStepper(historyResumeTries, 0, 999999999999, 100000, "ckpt_resume_tries", function (n) { historyResumeTries = n; }, "val_unchanged");
      resumeUiRefs.triesInput = triesSt.querySelector("input");
      r1.appendChild(triesSt);
      limBody.appendChild(r1);

      var r2 = el("div", "setting-row");
      var r2Lbl = el("span", "setting-name-row");
      r2Lbl.appendChild(el("span", "setting-name", tr("ckpt_resume_count")));
      r2Lbl.appendChild(makeInfoBtn("resume_count"));
      r2.appendChild(r2Lbl);
      var countSt = makeStepper(historyResumeCount, 0, 10000, 1, "ckpt_resume_count", function (n) { historyResumeCount = n; }, "val_unchanged");
      resumeUiRefs.countInput = countSt.querySelector("input");
      r2.appendChild(countSt);
      limBody.appendChild(r2);

      limDet.appendChild(limBody);
      pane.appendChild(limDet);
    }
  }

  function jobMatchesFilter(j, q) {
    if (!q) return true;
    var parts = [j.id || "", j.mode || "", j.state || "", formatHumanDate(j.id)];
    if (j.ui_job && j.ui_job.spec && j.ui_job.spec.targets) {
      for (var i = 0; i < j.ui_job.spec.targets.length; i++) {
        var t = j.ui_job.spec.targets[i];
        parts.push(t.label || "", (t.prefixes || []).join(" "), (t.suffixes || []).join(" "));
      }
    }
    return parts.join(" ").toLowerCase().indexOf(q) >= 0;
  }

  function syncMergeRowStates() {
    var box = $("jobsList");
    if (!box) return;
    var compatLock = mergeSelectMode ? activeMergeCompat() : "";
    var rows = box.querySelectorAll("[data-merge-row]");
    for (var i = 0; i < rows.length; i++) {
      var r = rows[i];
      var canMergeRow = r.getAttribute("data-can-merge") === "1";
      var cp = r.getAttribute("data-merge-cp") || "";
      var ck = r.getAttribute("data-merge-compat") || "";
      var isIncompat = mergeSelectMode && (!canMergeRow || (compatLock && ck !== compatLock));
      var isChecked = !!(cp && selectedMergePaths[cp]);
      r.disabled = !!isIncompat;
      r.classList.toggle("dimmed", !!isIncompat);
      r.setAttribute("aria-pressed", String(isChecked));
      var ring = r.querySelector(".check-ring");
      if (ring) ring.classList.toggle("checked", isChecked);
    }
  }

  function renderHistoryList(opts) {
    var box = $("jobsList");
    var pane = $("jobDetailPane");
    clearEl(box);

    var q = String(historyFilterText || "").trim().toLowerCase();
    var visible = [];
    for (var f = 0; f < historyJobs.length; f++) {
      if (jobMatchesFilter(historyJobs[f], q)) visible.push(historyJobs[f]);
    }

    if (!visible.length) {
      box.appendChild(makeEmptyState("empty_jobs_title", "empty_jobs_sub"));
      if (pane) clearEl(pane);
      return;
    }

    var selectedJob = null;
    for (var s = 0; s < visible.length; s++) {
      if (visible[s].id === selectedJobId) { selectedJob = visible[s]; break; }
    }
    if (!selectedJob) {
      selectedJob = visible[0];
      selectedJobId = selectedJob.id;
    }

    var compatLock = mergeSelectMode ? activeMergeCompat() : "";
    for (var i = 0; i < visible.length; i++) {
      (function (j) {
        var canMergeRow = !j.live && j.has_checkpoint && !!j.checkpoint_path;
        var isIncompat = mergeSelectMode && (!canMergeRow || (compatLock && jobCompatKey(j) !== compatLock));
        var isSel = !mergeSelectMode && j.id === selectedJobId;
        var isChecked = !!(j.checkpoint_path && selectedMergePaths[j.checkpoint_path]);

        var row = el("button", "capsule-row compact clickable" + (isSel ? " selected" : "") + (isIncompat ? " dimmed" : ""));
        row.type = "button";
        row.disabled = !!isIncompat;
        if (mergeSelectMode) {
          row.setAttribute("data-merge-row", "1");
          row.setAttribute("data-can-merge", canMergeRow ? "1" : "0");
          row.setAttribute("data-merge-cp", j.checkpoint_path || "");
          row.setAttribute("data-merge-compat", jobCompatKey(j));
          row.setAttribute("aria-pressed", String(isChecked));
        }

        var left = el("div", "row-left-group");
        if (mergeSelectMode) {
          var ring = el("span", "check-ring" + (isChecked ? " checked" : ""));
          ring.appendChild(svgIcon("ic-check", "ic ic-xs"));
          left.appendChild(ring);
        } else {
          var isMerged = !!(j.ui_job && j.ui_job.merged) || String(j.id || "").indexOf("job-merged-") === 0;
          var effState = j.live ? "running" : (j.state || (isMerged ? "merged" : (j.has_checkpoint ? "stopped" : "")));
          var dotCls = effState === "running" || effState === "completed" ? " ok" : (effState === "failed" ? " danger" : (effState === "merged" ? " accent" : " warn"));
          left.appendChild(el("span", "dot" + dotCls));
        }

        var main = el("div", "row-main");
        var title = el("div", "row-title");
        var spec = (j.ui_job && j.ui_job.spec) ? j.ui_job.spec : null;
        var specTargets = getDisplaySpecTargets(spec);
        var formRaw = (spec && spec.form) || (j.status && j.status.form) || "uq";
        var formTag = formatFormLabel(formRaw);

        if (specTargets) {
          title.appendChild(makeTargetPatInline(specTargets[0], formRaw, specTargets[0].label || ""));
          if (specTargets.length > 1) title.appendChild(el("span", "row-count-more tabular", "+" + (specTargets.length - 1)));
        } else {
          title.appendChild(el("span", "", formatHumanDate(j.id)));
        }
        main.appendChild(title);

        main.appendChild(makeMetaRow([
          j.mode || null,
          formTag
        ], "row-sub tabular"));
        left.appendChild(main);
        row.appendChild(left);

        var right = el("div", "row-right");
        if (j.hits > 0) right.appendChild(el("span", "tag ok tabular", formatNumber(j.hits)));
        if (specTargets) right.appendChild(el("span", "history-row-date tabular", formatHumanDate(j.id)));
        right.appendChild(svgIcon("ic-chevron-right", "ic ic-xs row-chev"));
        row.appendChild(right);

        row.addEventListener("click", function () {
          if (mergeSelectMode) {
            if (!canMergeRow || row.disabled) return;
            if (selectedMergePaths[j.checkpoint_path]) delete selectedMergePaths[j.checkpoint_path];
            else selectedMergePaths[j.checkpoint_path] = true;
            updateMergeButton();
            syncMergeRowStates();
          } else {
            selectedJobId = j.id;
            inspectorState.history.query = "";
            inspectorState.history.page = 1;
            renderHistoryList();
          }
        });
        box.appendChild(row);
      })(visible[i]);
    }
    if (!(opts && opts.skipDetail)) {
      renderJobDetail(selectedJob, opts);
    }
  }

  async function loadJobs() {
    var box = $("jobsList");
    var seq = ++jobsSeq;
    var prevJobId = selectedJobId;
    var prevTries = historyResumeTries;
    var prevCount = historyResumeCount;
    var prevLimDet = $("jobDetailPane") ? $("jobDetailPane").querySelector("[data-resume-limits]") : null;
    var prevLimOpen = !!(prevLimDet && prevLimDet.open);
    try {
      var data = await api("GET", "/api/v1/jobs");
      if (seq !== jobsSeq) return;
      historyJobs = data.jobs || [];
      var presentCPs = {};
      var stillPresent = false;
      for (var i = 0; i < historyJobs.length; i++) {
        if (historyJobs[i].checkpoint_path) presentCPs[historyJobs[i].checkpoint_path] = true;
        if (prevJobId && historyJobs[i].id === prevJobId) stillPresent = true;
      }
      var selKeys = Object.keys(selectedMergePaths);
      for (var sk = 0; sk < selKeys.length; sk++) {
        if (!presentCPs[selKeys[sk]]) delete selectedMergePaths[selKeys[sk]];
      }
      updateMergeButton();
      renderHistoryList(stillPresent ? {
        preserveLimits: { tries: prevTries, count: prevCount, open: prevLimOpen }
      } : undefined);
    } catch (e) {
      if (seq !== jobsSeq) return;
      clearEl(box);
      box.appendChild(el("div", "banner error", e.message));
    }
  }

  /* ==================== DEVICES & DIAGNOSTICS (2 PANES, AVERAGED SPEED HERO) ==================== */
  function selectProfileDevice(idx) {
    selectedProfileDeviceIdx = idx;
    syncHardwareVisibility();
    renderDevicesTab();
  }

  function updateBenchParamsSummary() {
    var sum = $("benchParamsSummary");
    if (!sum) return;
    var selDev = getDeviceByIndex(selectedProfileDeviceIdx) || currentDevices[0] || null;
    var mode = ($("bMode") && $("bMode").value) || "tg-wallet";
    var sec = parseInt(($("bSec") && $("bSec").value) || "30", 10) || 30;
    var pwr = parseInt(($("bPower") && $("bPower").value) || "65", 10) || 65;
    var parts = [mode, formatDuration(sec)];
    if (!isCpuDevice(selDev)) parts.push(String(pwr) + "%");
    sum.textContent = parts.join(", ");
  }

  function renderDevicesList(errMsg) {
    var box = $("devicesList");
    if (!box) return;
    clearEl(box);
    if (errMsg) {
      box.appendChild(el("div", "banner error", errMsg));
      return;
    }
    if (!currentDevices.length) {
      box.appendChild(makeEmptyState("empty_devices_title", "empty_devices_sub"));
      return;
    }
    for (var i = 0; i < currentDevices.length; i++) {
      (function (d) {
        var isSel = d.index === selectedProfileDeviceIdx;
        var bMode = ($("bMode") && $("bMode").value) || "tg-wallet";
        var bPower = clampPowerVal($("bPower") && $("bPower").value);
        var reqBe = ($("fBackend") && $("fBackend").value) || "auto";
        var avg = averageDeviceRateWithFallback(d, bMode, reqBe, bPower);
        var row = el("button", "capsule-row compact clickable" + (isSel ? " selected" : ""));
        row.type = "button";

        var main = el("div", "row-main");
        main.appendChild(el("div", "row-title", d.name));
        var be = formatBackendsList(d);
        main.appendChild(makeMetaRow([
          be,
          d.compute_units > 0 ? (String(d.compute_units) + " CU") : null
        ], "row-sub tabular"));
        row.appendChild(main);

        var right = el("div", "row-right");
        if (d.warning === "low_cu_igpu") right.appendChild(el("span", "tag warn", tr("device_warn_low_cu")));
        if (avg.rate > 0) right.appendChild(el("span", "row-val accent tabular", "~" + formatCompactRate(avg.rate)));
        right.appendChild(svgIcon("ic-chevron-right", "ic ic-xs row-chev"));
        row.appendChild(right);

        row.addEventListener("click", function () { selectProfileDevice(d.index); });
        box.appendChild(row);
      })(currentDevices[i]);
    }
  }

  function formatAvgRunsCount(n) {
    var v = Math.max(0, Math.round(Number(n) || 0));
    var fmt = formatNumber(v);
    if (currentLang === "ru") {
      var m100 = v % 100;
      var m10 = v % 10;
      if (m100 > 10 && m100 < 20) return tr("device_avg_runs", { n: fmt });
      if (m10 === 1) return tr("device_avg_run_one", { n: fmt });
      if (m10 >= 2 && m10 <= 4) return tr("device_avg_run_few", { n: fmt });
      return tr("device_avg_runs", { n: fmt });
    }
    return v === 1 ? tr("device_avg_run_one", { n: fmt }) : tr("device_avg_runs", { n: fmt });
  }

  function renderDeviceSpeedAndRuns() {
    var hdr = $("deviceDetailHeader");
    var hero = $("deviceSpeedHero");
    var spoiler = $("deviceRunsSpoiler");
    var runsSub = $("deviceRunsSub");
    var listBox = $("profilesList");
    if (!hero || !listBox) return;

    var selDev = getDeviceByIndex(selectedProfileDeviceIdx) || currentDevices[0] || null;
    if (selDev) selectedProfileDeviceIdx = selDev.index;
    updateBenchParamsSummary();

    if (hdr) {
      clearEl(hdr);
      if (selDev) {
        var hLeft = el("div", "open-head");
        hLeft.appendChild(el("div", "sec-title-lg", selDev.name));
        var be = formatBackendsList(selDev);
        hLeft.appendChild(makeMetaRow([
          be,
          selDev.compute_units > 0 ? (String(selDev.compute_units) + " CU") : null,
          selDev.driver_ver || null
        ], "row-sub tabular"));
        hdr.appendChild(hLeft);
        if (selDev.warning === "low_cu_igpu") {
          hdr.appendChild(el("span", "tag warn", tr("device_warn_low_cu")));
        }
      }
    }

    clearEl(hero);
    clearEl(listBox);

    var wantMode = ($("bMode") && $("bMode").value) || "tg-wallet";
    var wantPower = clampPowerVal($("bPower") && $("bPower").value);
    var reqBe = ($("fBackend") && $("fBackend").value) || "auto";
    var allRuns = selDev ? getProfilesForDevice(selDev) : [];
    var avg = selDev ? averageDeviceRateWithFallback(selDev, wantMode, reqBe, wantPower) : { rate: 0, count: 0, mode: "" };

    var left = el("div", "speed-hero-main");
    left.appendChild(el("span", "metric-label", tr("device_avg_speed_label")));
    if (avg.rate > 0) {
      var numRow = el("div", "metric-big-row");
      numRow.appendChild(el("span", "speed-hero-num num", formatNumber(avg.rate)));
      numRow.appendChild(el("span", "metric-unit", tr("unit_per_sec")));
      left.appendChild(numRow);
    } else {
      left.appendChild(el("span", "speed-hero-num num muted", EM_DASH));
    }
    hero.appendChild(left);

    if (avg.count > 0) {
      hero.appendChild(makeMetaRow([
        avg.mode || null,
        formatAvgRunsCount(avg.count)
      ], "row-sub tabular"));
    } else {
      hero.appendChild(el("span", "row-sub wrap", tr("empty_profiles_device_sub")));
    }

    if (!allRuns.length) {
      if (spoiler) spoiler.classList.add("hidden");
      return;
    }

    if (spoiler) spoiler.classList.remove("hidden");
    if (runsSub) runsSub.textContent = tr("device_runs_count", { n: formatNumber(allRuns.length) });

    for (var i = 0; i < allRuns.length; i++) {
      (function (p) {
        var row = el("div", "capsule-row compact");
        var main = el("div", "row-main");
        var title = el("div", "row-title");
        title.appendChild(el("span", "", p.mode));
        main.appendChild(title);
        var isSearchSrc = p.source === "search";
        var pBeRaw = String(p.backend || "opencl").toLowerCase();
        main.appendChild(makeMetaRow([
          tr(isSearchSrc ? "profile_src_search" : "profile_src_bench"),
          formatBackendName(pBeRaw),
          (p.power > 0 && pBeRaw !== "cpu") ? (String(p.power) + "%") : null,
          formatHumanDate(p.measured_at)
        ], "row-sub tabular"));
        row.appendChild(main);

        var r = el("div", "row-right");
        var rateSp = el("span", "row-val bright tabular", formatCompactRate(p.rate));
        rateSp.title = formatNumber(p.rate) + " " + tr("unit_per_sec");
        r.appendChild(rateSp);

        var delBtn = el("button", "icon-btn xs danger");
        delBtn.type = "button";
        delBtn.setAttribute("aria-label", tr("aria_delete_profile"));
        delBtn.title = tr("aria_delete_profile");
        delBtn.appendChild(svgIcon("ic-trash", "ic ic-xs"));
        delBtn.addEventListener("click", function () { deleteBenchProfile(p.key); });
        r.appendChild(delBtn);

        row.appendChild(r);
        listBox.appendChild(row);
      })(allRuns[i]);
    }
  }

  function renderDevicesTab() {
    renderDevicesList();
    renderDeviceSpeedAndRuns();
    syncHardwareVisibility();
  }

  async function deleteBenchProfile(key) {
    if (!key) return;
    try {
      var saved = await api("POST", "/api/v1/settings/profiles/delete", { key: key });
      currentSettings = saved;
      invalidateEstimateCache();
      renderDevicesTab();
      renderAllDevicePickers();
      refreshTargetEstimateDisplays();
      updateOrbSummary();
      scheduleEstimate();
      showOk(tr("profile_deleted_toast"));
    } catch (e) {
      showError(e.message);
    }
  }

  async function refreshBenchProfiles() {
    try {
      var s = await api("GET", "/api/v1/settings");
      if (currentSettings && s && Array.isArray(s.bench_profiles)) {
        currentSettings.bench_profiles = s.bench_profiles;
        invalidateEstimateCache();
        renderDevicesTab();
        renderAllDevicePickers();
        if (!(currentView && currentView.active)) {
          refreshTargetEstimateDisplays();
          updateOrbSummary();
          scheduleEstimate();
        }
      }
    } catch (e) {}
  }

  function formatDoctorDetail(detail) {
    var s = String(detail || "");
    var ru = currentLang === "ru";
    s = s.replace(/(\d+)\s*bytes/gi, function (_, numStr) {
      return formatBytes(parseInt(numStr, 10));
    });
    if (ru) {
      s = s.replace(/^found\b/i, "Найден");
      s = s.replace(/^missing search binary:/i, "Не найден движок поиска:");
      s = s.replace(/^w5addr verifier is not executable:/i, "Проверщик w5addr не исполняемый:");
      s = s.replace(/^settings\.json invalid:/i, "Некорректный settings.json:");
      s = s.replace(/^missing\b/i, "Не найден");
      s = s.replace(/^no compute devices detected$/i, "Вычислительные устройства не обнаружены");
      s = s.replace(/^could not query compute devices:/i, "Не удалось опросить вычислительные устройства:");
      s = s.replace(/^probe-env unavailable, using list-devices fallback:/i, "probe-env недоступен, используется list-devices:");
      s = s.replace(/(\d+)\s+(?:OpenCL|compute)\s+device\(s\)/i, "Найдено устройств: $1");
    }
    return s;
  }

  function renderEnvProbe(envRep) {
    var box = $("envProbeBox");
    if (!box) return;
    clearEl(box);
    if (!envRep) { box.classList.add("hidden"); return; }

    if (envRep.pci_gpus && envRep.pci_gpus.length) {
      box.appendChild(el("div", "env-section-label", tr("env_pci_gpus")));
      var gpuRow = el("div", "env-pill-row");
      for (var i = 0; i < envRep.pci_gpus.length; i++) {
        var g = envRep.pci_gpus[i];
        var label = g.name || g.vendor || "GPU";
        if (g.basic_adapter) label += " (" + tr("env_basic_adapter") + ")";
        gpuRow.appendChild(el("span", "tag " + (g.basic_adapter ? "warn" : ""), label));
      }
      box.appendChild(gpuRow);
    }

    box.appendChild(el("div", "env-section-label", tr("env_backends")));
    var probeRow = el("div", "env-pill-row");
    var probeNames = ["cuda", "opencl", "cpu"];
    for (var j = 0; j < probeNames.length; j++) {
      var bn = probeNames[j];
      var ps = envRep.probes && envRep.probes[bn];
      var cls = "tag";
      var stText = tr("env_probe_unavailable");
      if (ps && ps.available) { cls = "tag ok"; stText = tr("env_probe_ok"); }
      else if (ps && ps.crashed) { cls = "tag danger"; stText = tr("env_probe_crashed"); }
      probeRow.appendChild(el("span", cls, formatBackendName(bn) + ": " + stText));
    }
    var verOk = envRep.w5addr && envRep.w5addr.ok;
    probeRow.appendChild(el("span", "tag " + (verOk ? "ok" : "warn"),
      tr("env_verifier") + ": " + (verOk ? tr("doc_status_ok") : tr("doc_status_warn"))));
    probeRow.appendChild(el("span", "tag tabular",
      tr("env_icd_count") + ": " + formatNumber(envRep.icd_count || 0)));
    box.appendChild(probeRow);

    if (envRep.missing_deps && envRep.missing_deps.length) {
      box.appendChild(el("div", "env-section-label", tr("env_missing_deps")));
      for (var k = 0; k < envRep.missing_deps.length; k++) {
        var d = envRep.missing_deps[k];
        var card = el("div", "env-dep-card");
        var head = el("div", "row-between");
        var depKey = "env_dep_" + (d.code || "");
        head.appendChild(el("span", "row-title", dict[depKey] ? tr(depKey) : (d.code || tr("env_dep_generic"))));
        var dCls = d.severity === "error" ? "danger" : (d.severity === "info" ? "" : "warn");
        var sk = "doc_status_" + (d.severity === "error" ? "fail" : (d.severity === "info" ? "info" : "warn"));
        head.appendChild(el("span", "tag " + dCls, dict[sk] ? tr(sk) : String(d.severity || "warn")));
        card.appendChild(head);
        if (d.summary) card.appendChild(el("div", "row-sub wrap", d.summary));

        var cmdText = d.command || "";
        if (cmdText) {
          var cmdRow = el("div", "env-cmd-row");
          cmdRow.appendChild(el("code", "env-cmd-code", cmdText));
          var cBtn = el("button", "pill-btn sm", tr("env_copy_cmd"));
          cBtn.type = "button";
          (function (txt, b) {
            b.addEventListener("click", function () { copyText(txt, b); });
          })(cmdText, cBtn);
          cmdRow.appendChild(cBtn);
          card.appendChild(cmdRow);
        }
        if (d.url && /^https:\/\//i.test(d.url)) {
          var a = document.createElement("a");
          a.href = d.url;
          a.target = "_blank";
          a.rel = "noopener noreferrer";
          a.className = "env-dep-link";
          a.textContent = d.url;
          card.appendChild(a);
        }
        box.appendChild(card);
      }
      box.appendChild(el("div", "env-note", tr("env_no_sudo_note")));
    }
    box.classList.remove("hidden");
  }

  function renderDoctorChecks(rep) {
    var sec = $("diagResultsSection");
    var box = $("doctorChecksBox");
    var copyBtn = $("btnCopyDiag");
    clearEl(box);
    if (!rep || !rep.checks || !rep.checks.length) {
      box.classList.add("hidden");
      renderEnvProbe(null);
      if (copyBtn) copyBtn.classList.add("hidden");
      return;
    }
    if (sec) sec.classList.remove("hidden");
    for (var i = 0; i < rep.checks.length; i++) {
      var c = rep.checks[i];
      var row = el("div", "capsule-row compact");
      var main = el("div", "row-main");
      var nameKey = "doc_check_" + c.name;
      main.appendChild(el("div", "row-title", dict[nameKey] ? tr(nameKey) : c.name));
      var detailText = (c.detail_key && dict[c.detail_key])
        ? tr(c.detail_key, c.detail_args || null)
        : formatDoctorDetail(c.detail);
      main.appendChild(el("div", "row-sub wrap tabular", detailText));
      row.appendChild(main);
      var tagCls = c.status === "ok" ? "ok" : (c.status === "fail" ? "danger" : "warn");
      var statusKey = "doc_status_" + c.status;
      row.appendChild(el("span", "tag " + tagCls, dict[statusKey] ? tr(statusKey) : c.status.toUpperCase()));
      box.appendChild(row);
    }
    box.classList.remove("hidden");
    renderEnvProbe(rep.env_report || null);
    if (copyBtn) copyBtn.classList.remove("hidden");
  }

  function clearDiagResults() {
    lastDoctorReport = null;
    lastSelftestOutput = "";
    lastSelftestTs = "";
    lastSelftestBanner = null;
    if ($("diagResultsSection")) $("diagResultsSection").classList.add("hidden");
    if ($("doctorChecksBox")) { clearEl($("doctorChecksBox")); $("doctorChecksBox").classList.add("hidden"); }
    if ($("envProbeBox")) { clearEl($("envProbeBox")); $("envProbeBox").classList.add("hidden"); }
    if ($("selftestResultBanner")) { $("selftestResultBanner").textContent = ""; $("selftestResultBanner").className = "banner ok hidden"; }
    if ($("diagLogDetails")) { $("diagLogDetails").open = false; $("diagLogDetails").classList.add("hidden"); }
    if ($("diagFeed")) { clearEl($("diagFeed")); $("diagFeed").classList.add("hidden"); }
    if ($("diagOutput")) { $("diagOutput").textContent = ""; $("diagOutput").classList.add("hidden"); }
    if ($("btnCopyDiag")) $("btnCopyDiag").classList.add("hidden");
  }

  async function runDoctorCheck() {
    var btn = $("btnRunDoctor");
    btn.disabled = true;
    try {
      var rep = await api("POST", "/api/v1/diagnostics/doctor");
      lastDoctorReport = rep;
      renderDoctorChecks(rep);
    } catch (e) {
      showError(e.message);
    } finally {
      btn.disabled = false;
    }
  }

  async function runSelftestCheck() {
    var btn = $("btnRunSelftest");
    var sec = $("diagResultsSection");
    var outBox = $("diagOutput");
    var feed = $("diagFeed");
    var det = $("diagLogDetails");
    var banner = $("selftestResultBanner");
    btn.disabled = true;
    if (sec) sec.classList.remove("hidden");
    lastSelftestBanner = { cls: "banner warn", key: "diag_selftest_running", raw: "" };
    banner.className = "banner warn";
    banner.textContent = tr("diag_selftest_running");
    outBox.textContent = tr("diag_selftest_running");
    lastSelftestOutput = tr("diag_selftest_running");
    lastSelftestTs = nowHms();
    renderStructuredLog(feed, lastSelftestOutput, { defaultTs: lastSelftestTs });
    det.classList.remove("hidden");
    try {
      var res = await api("POST", "/api/v1/diagnostics/selftest");
      if (sec) sec.classList.remove("hidden");
      det.classList.remove("hidden");
      outBox.textContent = res.output || "";
      lastSelftestOutput = res.output || "";
      lastSelftestTs = nowHms();
      renderStructuredLog(feed, lastSelftestOutput, { defaultTs: lastSelftestTs });
      if (res.ok) {
        lastSelftestBanner = { cls: "banner ok", key: "diag_selftest_ok", raw: "" };
        banner.className = "banner ok";
        banner.textContent = tr("diag_selftest_ok");
        showOk(tr("diag_selftest_ok"));
      } else {
        var stErr = res.error || tr("err_selftest_failed");
        lastSelftestBanner = { cls: "banner error", key: res.error ? "" : "err_selftest_failed", raw: stErr };
        banner.className = "banner error";
        banner.textContent = stErr;
        det.open = true;
        showError(stErr);
      }
    } catch (e) {
      if (sec) sec.classList.remove("hidden");
      det.classList.remove("hidden");
      lastSelftestBanner = { cls: "banner error", key: "", raw: e.message };
      banner.className = "banner error";
      banner.textContent = e.message;
      lastSelftestOutput = tr("log_error_prefix") + e.message;
      lastSelftestTs = nowHms();
      outBox.textContent = lastSelftestOutput;
      renderStructuredLog(feed, lastSelftestOutput, { defaultTs: lastSelftestTs });
      showError(e.message);
    } finally {
      btn.disabled = false;
    }
  }

  function renderBenchSummaryBar(res, payload) {
    var bar = $("benchSummaryBar");
    if (!bar) return;
    clearEl(bar);
    if (!res || !res.has_rate || !(res.rate > 0)) {
      bar.classList.add("hidden");
      return;
    }
    var left = el("div", "");
    left.appendChild(el("div", "bench-summary-speed", formatNumber(Math.round(res.rate)) + " " + tr("unit_per_sec")));
    var dev = getDeviceByIndex(payload.device);
    var actualGpu = res.profile && res.profile.gpu ? res.profile.gpu : (dev ? dev.name : ("GPU " + payload.device));
    var actualBe = res.profile && res.profile.backend ? res.profile.backend : payload.backend;
    left.appendChild(makeMetaRow([
      actualGpu,
      payload.mode,
      actualBe === "cpu" ? null : (payload.power + "%")
    ], "row-sub tabular"));
    bar.appendChild(left);
    var etaSec = Math.pow(2, 30) / res.rate;
    bar.appendChild(el("span", "tag accent tabular", tr("log_eta_5chars", { eta: formatDuration(etaSec) })));
    bar.classList.remove("hidden");
  }

  async function runBenchCheck() {
    var btn = $("btnRunBench");
    var outBox = $("benchOutput");
    var feed = $("benchFeed");
    var det = $("benchLogDetails");
    var statusEl = $("benchStatusText");
    var startTs = nowHms();
    btn.disabled = true;
    lastBenchStatus = { cls: "row-sub accent-txt", key: "diag_bench_running", vars: null };
    statusEl.className = "row-sub accent-txt";
    statusEl.textContent = tr("diag_bench_running");
    outBox.textContent = tr("diag_bench_running");
    lastBenchOutput = "";
    lastBenchTimestamps = null;
    lastBenchRes = null;
    lastBenchPayload = null;
    renderBenchSummaryBar(null, null);
    renderStructuredLog(feed, tr("diag_bench_running"), { defaultTs: startTs });
    det.classList.remove("hidden");
    try {
      var selDev = getDeviceByIndex(selectedProfileDeviceIdx);
      var reqBe = $("fBackend") ? $("fBackend").value : "auto";
      var benchBe = isCpuDevice(selDev) ? "cpu" : (deviceSupportsBackend(selDev, reqBe) ? reqBe : "auto");
      var benchThreads = isCpuDevice(selDev) ? (parseInt($("fThreads").value, 10) || 0) : 0;
      var payload = {
        mode: $("bMode").value,
        form: $("fForm").value || "uq",
        net: "mainnet",
        seconds: parseInt($("bSec").value, 10) || 30,
        power: Math.max(1, Math.min(100, parseInt($("bPower").value, 10) || 65)),
        threads: benchThreads,
        device: selectedProfileDeviceIdx,
        backend: benchBe
      };
      var res = await api("POST", "/api/v1/diagnostics/bench", payload);
      outBox.textContent = res.output || "";
      lastBenchOutput = res.output || "";
      lastBenchRes = res;
      lastBenchPayload = payload;
      var endTs = nowHms();
      var bLines = lastBenchOutput.split(/\r?\n/);
      lastBenchTimestamps = bLines.map(function (_, idx) { return idx === 0 ? startTs : endTs; });
      renderBenchSummaryBar(res, payload);
      renderStructuredLog(feed, lastBenchOutput, { timestamps: lastBenchTimestamps, defaultTs: endTs });
      if (res.has_rate && res.rate > 0) {
        var bVars = { rate: formatNumber(res.rate) };
        var msg = tr("diag_bench_done", bVars);
        lastBenchStatus = { cls: "row-sub ok-txt tabular", key: "diag_bench_done", vars: bVars };
        statusEl.className = "row-sub ok-txt tabular";
        statusEl.textContent = msg;
        showOk(msg);
        await refreshBenchProfiles();
        scheduleEstimate();
      } else {
        lastBenchStatus = null;
        statusEl.className = "row-sub hidden";
        statusEl.textContent = "";
      }
    } catch (e) {
      lastBenchStatus = null;
      statusEl.className = "row-sub hidden";
      statusEl.textContent = "";
      lastBenchOutput = tr("log_error_prefix") + e.message;
      lastBenchTimestamps = [nowHms()];
      outBox.textContent = lastBenchOutput;
      renderStructuredLog(feed, lastBenchOutput, { timestamps: lastBenchTimestamps });
      showError(e.message);
    } finally {
      var busy = !!(currentView && currentView.active);
      btn.disabled = busy;
    }
  }

  /* ==================== SETTINGS (SILENT INSTANT-APPLY, ZERO SPAM) ==================== */
  function updateNotifPermLabel() {
    var hint = $("notifPermHint");
    if (!hint) return;
    var perm = (typeof Notification === "undefined") ? "unsupported" : Notification.permission;
    hint.textContent = tr("notif_perm_" + perm);
  }

  function scheduleSettingsSave() {
    if (!currentSettings) return;
    if (settingsSaveTimer) clearTimeout(settingsSaveTimer);
    settingsSaveTimer = setTimeout(function () { saveSettings(); }, 250);
  }

  async function loadSettings() {
    try {
      var s = await api("GET", "/api/v1/settings");
      currentSettings = s;
      var animLevel = (s.animation_level === "fast" || s.animation_level === "off") ? s.animation_level : "full";
      applyAnimationLevel(animLevel);
      $("sAnim").value = animLevel;
      syncSegControls("sAnim");

      $("sLang").value = s.lang || "en";
      $("sTheme").value = "dark";
      $("sMode").value = s.default_mode || "tg-wallet";
      $("sForm").value = s.default_form || "uq";
      syncSegControls("sMode");
      syncSegControls("sForm");
      syncSegControls("sLang");

      var initCpuThreads = s.default_cpu_threads || s.default_threads || 0;
      $("sPower").value = String(s.default_power || 65);
      $("sThreads").value = String(initCpuThreads);
      $("sDevice").value = String(s.default_device || 0);
      $("sNotifications").checked = !!s.notifications_enabled;
      $("sTray").checked = !!s.tray_enabled;

      var vol = (typeof s.sound_volume === "number" && s.sound_volume >= 0 && s.sound_volume <= 100) ? s.sound_volume : 65;
      syncSoundControlsUI(!!s.sound_enabled, vol);

      // Initialize Search setup defaults
      $("fMode").value = s.default_mode || "tg-wallet";
      $("fForm").value = s.default_form || "uq";
      $("fPower").value = String(s.default_power || 65);
      $("fPowerLive").value = String(s.default_power || 65);
      $("livePowerVal").textContent = String(s.default_power || 65) + "%";
      $("fThreads").value = String(initCpuThreads);
      desiredDevice = s.default_device || 0;
      selectedProfileDeviceIdx = desiredDevice;
      defaultDeviceKeys = Array.isArray(s.default_devices) ? s.default_devices.slice() : [];
      selectedDeviceKeys = defaultDeviceKeys.slice();
      $("fDevice").value = String(desiredDevice);

      $("fBackend").value = s.default_backend || "auto";
      $("sBackend").value = s.default_backend || "auto";
      syncSegControls("fBackend");
      syncSegControls("sBackend");

      $("bMode").value = s.default_mode || "tg-wallet";
      syncSegControls("bMode");
      $("bPower").value = String(s.default_power || 65);
      syncSegControls("bSec");

      syncSegControls("fMode");
      syncSegControls("fForm");
      syncZeroChip("fThreads");
      syncZeroChip("fTries");
      syncZeroChip("fStopAfter");
      syncZeroChip("sThreads");
      updateAdvancedSummary();
      updateBenchParamsSummary();
      renderAllDevicePickers();
      updateOrbSummary();
      await loadLang(s.lang || "en");
      renderDevicesTab();
    } catch (e) {
      await loadLang("en");
    }
  }

  async function saveSettings() {
    var rawPower = parseInt($("sPower").value, 10);
    var powerVal = isNaN(rawPower) ? 65 : Math.max(1, Math.min(100, rawPower));
    var rawThreads = parseInt($("sThreads").value, 10);
    var threadsVal = isNaN(rawThreads) ? 0 : Math.max(0, Math.min(1024, rawThreads));
    var volVal = currentSoundVolume();
    var animVal = $("sAnim") ? $("sAnim").value : "full";
    var sBackendVal = $("sBackend") ? $("sBackend").value : "auto";
    var sFlags = selectionDeviceFlags(resolveDeviceIndicesFromKeys(defaultDeviceKeys, "sDevice"), sBackendVal);
    var payload = {
      v: 1,
      lang: $("sLang").value,
      theme: "dark",
      default_mode: $("sMode").value,
      default_form: $("sForm").value,
      default_net: "mainnet",
      default_power: powerVal,
      default_threads: sFlags.cpuOnly ? threadsVal : 0,
      default_device: parseInt($("sDevice").value, 10) || 0,
      default_devices: defaultDeviceKeys.slice(),
      default_cpu_threads: threadsVal,
      default_backend: sBackendVal,
      default_verify: true,
      notifications_enabled: !!$("sNotifications").checked,
      sound_enabled: !!$("sSound").checked,
      sound_volume: volVal,
      animation_level: animVal,
      tray_enabled: !!$("sTray").checked
    };
    try {
      var saved = await api("PUT", "/api/v1/settings", payload);
      currentSettings = saved;
      applyAnimationLevel(saved.animation_level);
      syncSoundControlsUI(!!saved.sound_enabled, saved.sound_volume);
      // NEVER call loadLang unless language actually changed!
      if (saved.lang && saved.lang !== currentLang) {
        await loadLang(saved.lang);
      }
    } catch (e) {
      showError(e.message);
    }
  }

  /* ==================== SSE + POLLING FALLBACK ==================== */
  function stopPolling() {
    if (pollTimer) {
      clearInterval(pollTimer);
      pollTimer = null;
    }
  }

  function startPolling() {
    if (pollTimer) return;
    pollTimer = setInterval(async function () {
      if (pollInFlight) return;
      pollInFlight = true;
      var pGen = statusGen;
      try {
        var v = await api("GET", "/api/v1/status");
        if (statusGen === pGen) renderView(v);
      } catch (e) {
      } finally {
        pollInFlight = false;
      }
    }, 1500);
  }

  function connectSSE() {
    if (typeof EventSource === "undefined") {
      startPolling();
      return;
    }
    if (activeEventSource) {
      try { activeEventSource.close(); } catch (e) {}
      activeEventSource = null;
    }
    var es = new EventSource("/api/v1/events");
    activeEventSource = es;
    es.onopen = function () {
      if (activeEventSource !== es) return;
      sseBackoffMs = 1000;
      stopPolling();
    };
    es.addEventListener("status", function (ev) {
      if (activeEventSource !== es) return;
      sseBackoffMs = 1000;
      stopPolling();
      try { renderView(JSON.parse(ev.data)); } catch (e) {}
    });
    es.onerror = function () {
      if (activeEventSource !== es) return;
      activeEventSource = null;
      try { es.close(); } catch (e) {}
      startPolling();
      if (sseRetryTimer) clearTimeout(sseRetryTimer);
      var delay = sseBackoffMs;
      sseBackoffMs = Math.min(10000, sseBackoffMs < 2000 ? 2000 : (sseBackoffMs < 5000 ? 5000 : 10000));
      sseRetryTimer = setTimeout(function () {
        sseRetryTimer = null;
        connectSSE();
      }, delay);
    };
  }

  function startStream() {
    connectSSE();
  }

  /* ==================== INIT & EVENT WIRING ==================== */
  document.addEventListener("DOMContentLoaded", function () {
    syncSegLabels();
    targetsState = [defaultTarget()];
    syncZeroChip("fThreads");
    syncZeroChip("fTries");
    syncZeroChip("fStopAfter");
    syncZeroChip("sThreads");

    // Topbar tabs & Settings icon (clicking Settings again returns to previous tab)
    var tabBtns = document.querySelectorAll(".tab");
    for (var i = 0; i < tabBtns.length; i++) {
      (function (btn) {
        btn.addEventListener("click", function () {
          var targetTab = btn.getAttribute("data-tab");
          if (targetTab === "settings" && activeTab === "settings") {
            switchTab(prevNonSettingsTab || "constructor");
          } else {
            switchTab(targetTab);
          }
        });
      })(tabBtns[i]);
    }
    var navTablist = document.querySelector('.nav-pills[role="tablist"]');
    if (navTablist) {
      navTablist.addEventListener("keydown", function (ev) {
        if (ev.key !== "ArrowRight" && ev.key !== "ArrowLeft" && ev.key !== "Home" && ev.key !== "End") return;
        var tabs = navTablist.querySelectorAll('[role="tab"]');
        if (!tabs.length) return;
        var cur = -1;
        for (var ti = 0; ti < tabs.length; ti++) {
          if (tabs[ti] === document.activeElement) { cur = ti; break; }
        }
        if (cur < 0) return;
        ev.preventDefault();
        var next = cur;
        if (ev.key === "ArrowRight") next = (cur + 1) % tabs.length;
        else if (ev.key === "ArrowLeft") next = (cur - 1 + tabs.length) % tabs.length;
        else if (ev.key === "Home") next = 0;
        else if (ev.key === "End") next = tabs.length - 1;
        var nextTab = tabs[next];
        if (nextTab) {
          switchTab(nextTab.getAttribute("data-tab"));
          try { nextTab.focus(); } catch (e) {}
        }
      });
    }

    // Delegated (i) info modal trigger (opens on independent top layer z-index 1200)
    document.addEventListener("click", function (ev) {
      var target = ev.target;
      while (target && target !== document) {
        if (target.getAttribute && target.getAttribute("data-info")) {
          ev.preventDefault();
          ev.stopPropagation();
          openInfoModal(target.getAttribute("data-info"));
          return;
        }
        target = target.parentNode;
      }
      // Close popovers on outside click
      if (soundPopoverOpen) {
        var sp = $("soundPopover");
        var sb = $("btnSoundPopover");
        if (sp && sb && !sp.contains(ev.target) && !sb.contains(ev.target)) {
          setSoundPopoverOpen(false, false);
        }
      }
      var tp = $("termPopover");
      if (tp && tp.classList.contains("is-open") && !tp.contains(ev.target)) {
        closeTermPopover(false);
      }
    });

    // Quick Sound Popover controls (synced with Settings)
    $("btnSoundPopover").addEventListener("click", function (ev) {
      ev.stopPropagation();
      setSoundPopoverOpen(!soundPopoverOpen, true);
    });
    $("soundPopover").addEventListener("focusout", function (ev) {
      if (!soundPopoverOpen) return;
      var pop = $("soundPopover");
      var btn = $("btnSoundPopover");
      if (ev.relatedTarget && pop && !pop.contains(ev.relatedTarget) && ev.relatedTarget !== btn) {
        setSoundPopoverOpen(false, false);
      }
    });
    $("popSoundEnabled").addEventListener("change", function () {
      syncSoundControlsUI(!!$("popSoundEnabled").checked, currentSoundVolume());
      if (currentSettings) saveSettings();
    });
    $("popSoundVol").addEventListener("input", function () {
      var v = parseInt($("popSoundVol").value, 10) || 0;
      syncSoundControlsUI(currentSoundEnabled(), v);
      scheduleSettingsSave();
    });
    $("btnPopSoundTest").addEventListener("click", function () { playChime(true); });

    $("sSound").addEventListener("change", function () {
      syncSoundControlsUI(!!$("sSound").checked, currentSoundVolume());
      if (currentSettings) saveSettings();
    });
    $("sSoundVol").addEventListener("input", function () {
      var v = parseInt($("sSoundVol").value, 10) || 0;
      syncSoundControlsUI(currentSoundEnabled(), v);
      scheduleSettingsSave();
    });
    $("btnSettingsSoundTest").addEventListener("click", function () { playChime(true); });

    // Multi-form UQ / EQ controls
    var mfGroups = document.querySelectorAll("[data-multiform-for]");
    for (var mf = 0; mf < mfGroups.length; mf++) {
      (function (grp) {
        var targetId = grp.getAttribute("data-multiform-for");
        var btns = grp.querySelectorAll("[data-form-bit]");
        for (var b = 0; b < btns.length; b++) {
          (function (btn) {
            btn.addEventListener("click", function () {
              var sel = $(targetId);
              if (!sel || sel.disabled) return;
              var cur = String(sel.value || "uq").toLowerCase();
              var uqOn = cur === "uq" || cur === "both";
              var eqOn = cur === "eq" || cur === "both";
              var bit = btn.getAttribute("data-form-bit");
              if (bit === "uq") {
                if (uqOn && !eqOn) return;
                uqOn = !uqOn;
              } else if (bit === "eq") {
                if (eqOn && !uqOn) return;
                eqOn = !eqOn;
              }
              sel.value = (uqOn && eqOn) ? "both" : (eqOn ? "eq" : "uq");
              sel.dispatchEvent(new Event("change"));
              syncMultiFormControls(targetId);
            });
          })(btns[b]);
        }
      })(mfGroups[mf]);
    }

    // Segmented controls
    var segGroups = document.querySelectorAll("[data-seg-for]");
    for (var s = 0; s < segGroups.length; s++) {
      (function (grp) {
        var targetId = grp.getAttribute("data-seg-for");
        var opts = grp.querySelectorAll(".seg-opt");
        for (var k = 0; k < opts.length; k++) {
          (function (opt) {
            opt.addEventListener("click", function () {
              var sel = $(targetId);
              if (!sel || sel.disabled || opt.disabled) return;
              sel.value = opt.getAttribute("data-val");
              sel.dispatchEvent(new Event("change"));
              syncSegControls(targetId);
            });
          })(opts[k]);
        }
      })(segGroups[s]);
    }

    // Declarative steppers
    var steppers = document.querySelectorAll("[data-stepper-for]");
    for (var p = 0; p < steppers.length; p++) {
      (function (st) {
        var id = st.getAttribute("data-stepper-for");
        var inp = $(id);
        var min = parseInt(st.getAttribute("data-min"), 10) || 0;
        var max = parseInt(st.getAttribute("data-max"), 10) || 100;
        var step = parseInt(st.getAttribute("data-step"), 10) || 1;
        var hasZero = st.hasAttribute("data-zero-label");
        function clampVal(v) {
          var n = parseInt(v, 10);
          if (isNaN(n) || n < min) n = min;
          if (n > max) n = max;
          return n;
        }
        function readBaseVal() {
          var raw = String(inp.value || "").trim();
          if (raw === "") {
            return (typeof inp._lastCommittedVal === "number") ? inp._lastCommittedVal : min;
          }
          var parsed = parseInt(raw, 10);
          if (isNaN(parsed)) {
            return (typeof inp._lastCommittedVal === "number") ? inp._lastCommittedVal : min;
          }
          return clampVal(parsed);
        }
        inp._lastCommittedVal = clampVal(inp.value);
        function applyVal(v, fromBtn) {
          var prevVal = fromBtn
            ? readBaseVal()
            : ((typeof inp._lastCommittedVal === "number") ? inp._lastCommittedVal : min);
          var clamped = clampVal(v);
          inp.value = String(clamped);
          if (hasZero) st.classList.toggle("is-zero", clamped === 0);
          inp._lastCommittedVal = clamped;
          if (clamped !== prevVal) {
            inp.dispatchEvent(new Event("input"));
          }
        }
        st.querySelector("[data-dec]").addEventListener("click", function () {
          applyVal(readBaseVal() - step, true);
        });
        st.querySelector("[data-inc]").addEventListener("click", function () {
          applyVal(readBaseVal() + step, true);
        });
        inp.addEventListener("focus", function () {
          var cur = readBaseVal();
          inp._lastCommittedVal = cur;
          if (hasZero) {
            st.classList.add("is-editing");
            if (cur === 0) {
              inp.value = "";
            }
          }
        });
        inp.addEventListener("input", function () {
          var raw = String(inp.value || "").trim();
          var v = raw === "" ? min : parseInt(raw, 10);
          if (!isNaN(v)) {
            inp._lastCommittedVal = v;
            if (hasZero) st.classList.toggle("is-zero", clampVal(v) === 0);
          } else {
            inp._lastCommittedVal = NaN;
          }
        });
        inp.addEventListener("blur", function () {
          if (hasZero) st.classList.remove("is-editing");
          var raw = String(inp.value || "").trim();
          applyVal(raw === "" ? min : raw, false);
        });
      })(steppers[p]);
    }

    // Settings instant-apply bindings (silent!)
    $("sAnim").addEventListener("change", function () {
      applyAnimationLevel($("sAnim").value);
      syncSegControls("sAnim");
      if (currentSettings) saveSettings();
    });
    $("sLang").addEventListener("change", function () {
      syncSegControls("sLang");
      if (currentSettings) saveSettings();
      else loadLang($("sLang").value);
    });
    $("sMode").addEventListener("change", function () { syncSegControls("sMode"); renderAllDevicePickers(); if (currentSettings) saveSettings(); });
    $("sForm").addEventListener("change", function () { syncSegControls("sForm"); if (currentSettings) saveSettings(); });
    $("sPower").addEventListener("input", function () { renderAllDevicePickers(); scheduleSettingsSave(); });
    $("sThreads").addEventListener("input", scheduleSettingsSave);
    $("sTray").addEventListener("change", function () { if (currentSettings) saveSettings(); });
    $("sBackend").addEventListener("change", function () {
      ensureSettingsBackendCompatible(false);
      syncSegControls("sBackend");
      syncHardwareVisibility();
      renderAllDevicePickers();
      if (currentSettings) saveSettings();
    });
    $("sNotifications").addEventListener("change", async function () {
      var enabled = !!$("sNotifications").checked;
      if (enabled && typeof Notification !== "undefined" && Notification.permission === "default") {
        try { await Notification.requestPermission(); } catch (e) {}
        updateNotifPermLabel();
      }
      if (currentSettings) saveSettings();
    });

    // Search Idle controls
    $("fMode").addEventListener("change", function () {
      syncSegControls("fMode");
      clearIdleRunStatus();
      clearEstimateState();
      renderAllDevicePickers();
      refreshTargetEstimateDisplays();
      updateOrbSummary();
      scheduleEstimate();
    });
    $("fForm").addEventListener("change", function () {
      syncSegControls("fForm");
      clearIdleRunStatus();
      clearEstimateState();
      renderTargetsList();
      var host = document.querySelector("[data-search-inspector-host]");
      if (host && targetsState[selectedTargetIdx]) {
        renderVariantsInspector(host, {
          scope: "search",
          target: targetsState[selectedTargetIdx],
          targetIdx: selectedTargetIdx,
          editable: true,
          form: $("fForm").value || "uq"
        });
      }
      refreshTargetEstimateDisplays();
      updateOrbSummary();
      scheduleEstimate();
    });
    $("fBackend").addEventListener("change", function () {
      ensureBackendCompatibleWithSelectedDevices(false);
      syncSegControls("fBackend");
      syncHardwareVisibility();
      clearIdleRunStatus();
      invalidateEstimateCache();
      renderAllDevicePickers();
      renderDevicesTab();
      refreshTargetEstimateDisplays();
      updateAdvancedSummary();
      updateOrbSummary();
      scheduleEstimate();
    });
    $("fPower").addEventListener("input", function () {
      var pVal = clampPowerVal($("fPower").value);
      $("fPowerLive").value = String(pVal);
      $("livePowerVal").textContent = String(pVal) + "%";
      clearIdleRunStatus();
      invalidateEstimateCache();
      renderAllDevicePickers();
      refreshTargetEstimateDisplays();
      updateAdvancedSummary();
      updateOrbSummary();
      scheduleEstimate();
    });
    $("fPowerLive").addEventListener("input", function () {
      var newPow = clampPowerVal($("fPowerLive").value);
      $("livePowerVal").textContent = String(newPow) + "%";
      $("fPower").value = String(newPow);
      updateAdvancedSummary();
      if (currentView && currentView.active && !currentView.read_only) {
        if (livePowerTimer) clearTimeout(livePowerTimer);
        var pSeq = ++livePowerSeq;
        livePowerTimer = setTimeout(function () {
          livePowerTimer = null;
          if (!(currentView && currentView.active && !currentView.read_only)) return;
          api("POST", "/api/v1/search/power", { power: newPow }).catch(function (e) {
            if (pSeq !== livePowerSeq) return;
            showError(e.message);
            var confirmed = (currentView && currentView.status && currentView.status.power >= 1 && currentView.status.power <= 100)
              ? currentView.status.power
              : ((currentView && currentView.spec && currentView.spec.power >= 1 && currentView.spec.power <= 100) ? currentView.spec.power : null);
            if (confirmed !== null) {
              $("fPowerLive").value = String(confirmed);
              $("livePowerVal").textContent = String(confirmed) + "%";
              $("fPower").value = String(confirmed);
              updateAdvancedSummary();
            }
          });
        }, 350);
      }
    });
    $("fThreads").addEventListener("input", function () { updateAdvancedSummary(); scheduleEstimate(); });
    $("fTries").addEventListener("input", function () { updateAdvancedSummary(); scheduleEstimate(); });
    $("fStopAfter").addEventListener("input", function () { updateAdvancedSummary(); scheduleEstimate(); });

    $("btnAddTarget").addEventListener("click", function () {
      targetsState.push(defaultTarget());
      selectedTargetIdx = targetsState.length - 1;
      clearIdleRunStatus();
      clearEstimateState();
      inspectorState.search.query = "";
      inspectorState.search.page = 1;
      renderTargetsList();
      renderSelectedTargetEditor();
      updateOrbSummary();
      scheduleEstimate();
    });

    // Live Right Switcher
    var lrBtns = $("liveRightSeg").querySelectorAll("[data-live-right]");
    for (var lr = 0; lr < lrBtns.length; lr++) {
      (function (b) {
        b.addEventListener("click", function () {
          liveRightTab = b.getAttribute("data-live-right") || "variants";
          syncLiveRightTabs();
        });
      })(lrBtns[lr]);
    }

    // Power Orb Start / Stop
    $("btnPowerToggle").addEventListener("click", async function () {
      if (powerToggleBusy) return;
      powerToggleBusy = true;
      $("btnPowerToggle").disabled = true;
      try {
        if (currentView && currentView.active) {
          if (livePowerTimer) { clearTimeout(livePowerTimer); livePowerTimer = null; }
          var vStop = await api("POST", "/api/v1/search/stop");
          renderView(vStop);
          setTimeout(function () { refreshLogs(""); }, 800);
        } else {
          suppressFirstResumeHit = false;
          lastShownErrorKey = "";
          var vStart = await api("POST", "/api/v1/search/start", buildSpec());
          resetLiveUIState();
          renderView(vStart);
          setTimeout(function () { refreshLogs(""); }, 800);
        }
      } catch (e) {
        showError(e.message);
      } finally {
        powerToggleBusy = false;
        var stNow = currentView && currentView.status ? currentView.status : null;
        var stateNow = (currentView && currentView.overlay_state) || (stNow && stNow.state) || (currentView && currentView.phase) || "idle";
        var isRoNow = !!(currentView && currentView.active && currentView.read_only);
        $("btnPowerToggle").disabled = isRoNow || stateNow === "stopping";
      }
    });

    // History controls
    $("historySearchInput").addEventListener("input", function () {
      historyFilterText = $("historySearchInput").value;
      renderHistoryList();
    });
    $("btnRefreshJobs").addEventListener("click", loadJobs);
    $("btnMergeJobs").addEventListener("click", function () {
      if (!mergeSelectMode) {
        mergeSelectMode = true;
        selectedMergePaths = {};
        updateMergeButton();
        renderHistoryList({ skipDetail: true });
      } else {
        openMergeConfirmModal();
      }
    });
    $("btnCancelMerge").addEventListener("click", function () {
      exitMergeMode({ skipDetail: true, restoreFocus: true });
    });
    $("btnCloseMerge").addEventListener("click", closeMergeModal);
    $("btnCancelMergeModal").addEventListener("click", closeMergeModal);
    $("btnConfirmMerge").addEventListener("click", executeConfirmedMerge);
    $("confirmMergeModal").addEventListener("click", function (ev) { if (ev.target === $("confirmMergeModal")) closeMergeModal(); });

    $("btnCloseDelete").addEventListener("click", closeDeleteModal);
    $("btnCancelDeleteModal").addEventListener("click", closeDeleteModal);
    $("btnConfirmDelete").addEventListener("click", confirmDeleteJob);
    $("confirmDeleteModal").addEventListener("click", function (ev) { if (ev.target === $("confirmDeleteModal")) closeDeleteModal(); });

    // Logs controls
    $("btnCloseTermPop").addEventListener("click", function () { closeTermPopover(true); });
    document.addEventListener("scroll", function () {
      var tp = $("termPopover");
      if (tp && tp.classList.contains("is-open")) closeTermPopover(false);
    }, true);
    $("btnCopyLogs").addEventListener("click", function () {
      var raw = lastLogsRawText || $("logBox").textContent;
      if (!raw) return;
      copyText(raw).then(function (ok) { if (ok) flashIconCopy($("btnCopyLogs")); });
    });
    var lvBtns = $("logViewSeg").querySelectorAll("[data-log-view]");
    for (var lv = 0; lv < lvBtns.length; lv++) {
      (function (b) {
        b.addEventListener("click", function () {
          logViewMode = b.getAttribute("data-log-view") || "feed";
          for (var x = 0; x < lvBtns.length; x++) {
            var on = lvBtns[x] === b;
            lvBtns[x].classList.toggle("active", on);
            lvBtns[x].setAttribute("aria-pressed", String(on));
          }
          if (lastLogsData) renderMainLogs(lastLogsData);
        });
      })(lvBtns[lv]);
    }
    $("btnRefreshLogs").addEventListener("click", function () { refreshLogs(selectedLogFile); });

    // Devices & Diagnostics controls
    $("bMode").addEventListener("change", function () { syncSegControls("bMode"); updateBenchParamsSummary(); renderDevicesTab(); });
    $("bSec").addEventListener("change", function () { syncSegControls("bSec"); updateBenchParamsSummary(); });
    $("bPower").addEventListener("input", function () { updateBenchParamsSummary(); renderDevicesTab(); });
    $("btnRefreshDevices").addEventListener("click", function () { loadDevices(true); });
    $("btnRunBench").addEventListener("click", runBenchCheck);
    $("btnRunSelftest").addEventListener("click", runSelftestCheck);
    $("btnRunDoctor").addEventListener("click", runDoctorCheck);
    $("btnCopyDiag").addEventListener("click", function () {
      if (lastDoctorReport) copyText(JSON.stringify(lastDoctorReport, null, 2), $("btnCopyDiag"));
    });
    if ($("btnCloseDiag")) $("btnCloseDiag").addEventListener("click", clearDiagResults);

    // Modals: Info (stacked), Reveal, QR, Activate
    $("btnCloseInfo").addEventListener("click", closeInfoModal);
    $("infoModal").addEventListener("click", function (ev) { if (ev.target === $("infoModal")) closeInfoModal(); });

    $("btnCloseReveal").addEventListener("click", closeRevealModal);
    $("revealModal").addEventListener("click", function (ev) { if (ev.target === $("revealModal")) closeRevealModal(); });
    $("btnCopyPhrase").addEventListener("click", function () { copyText(currentRevealPhrase, $("btnCopyPhrase")); });

    $("btnCloseQR").addEventListener("click", closeQRModal);
    $("qrModal").addEventListener("click", function (ev) { if (ev.target === $("qrModal")) closeQRModal(); });
    var qrModeBtns = $("qrModeSeg").querySelectorAll(".seg-opt");
    for (var qm = 0; qm < qrModeBtns.length; qm++) {
      (function (btn) {
        btn.addEventListener("click", function () {
          qrTransferMode = btn.getAttribute("data-qrmode") === "transfer";
          updateQRDisplay();
        });
      })(qrModeBtns[qm]);
    }
    var qrFormBtns = $("qrFormSeg").querySelectorAll(".seg-opt");
    for (var qf = 0; qf < qrFormBtns.length; qf++) {
      (function (btn) {
        btn.addEventListener("click", function () {
          qrSelectedForm = btn.getAttribute("data-qrform") || "uq";
          updateQRDisplay();
        });
      })(qrFormBtns[qf]);
    }
    $("btnCopyQRText").addEventListener("click", function () {
      copyText($("qrTextValue").textContent).then(function (ok) {
        if (ok) flashIconCopy($("btnCopyQRText"));
      });
    });

    $("btnCloseActivate").addEventListener("click", closeActivateModal);
    $("activateModal").addEventListener("click", function (ev) { if (ev.target === $("activateModal")) closeActivateModal(); });
    $("btnCopyActivateAddr").addEventListener("click", function () { copyText($("activateAddrUQ").textContent, $("btnCopyActivateAddr")); });
    $("btnActivateFundedCheck").addEventListener("click", function () { setActivateFunded(!$("chkActivateFunded").checked); });
    $("btnActivateCheck").addEventListener("click", function () { runActivate("check"); });
    $("btnActivateSend").addEventListener("click", function () { runActivate("send"); });

    // Layered Escape & Tab focus-trap handling for modals and popovers
    document.addEventListener("keydown", function (ev) {
      if (ev.key === "Tab" && modalStack.length > 0) {
        var topModal = $(modalStack[modalStack.length - 1].id);
        var focusables = getModalFocusables(topModal);
        if (!focusables.length) {
          ev.preventDefault();
          return;
        }
        if (focusables.length === 1) {
          ev.preventDefault();
          try { focusables[0].focus(); } catch (e) {}
          return;
        }
        var first = focusables[0];
        var last = focusables[focusables.length - 1];
        var active = document.activeElement;
        if (ev.shiftKey) {
          if (active === first || !topModal.contains(active)) {
            ev.preventDefault();
            try { last.focus(); } catch (e) {}
          }
        } else {
          if (active === last || !topModal.contains(active)) {
            ev.preventDefault();
            try { first.focus(); } catch (e) {}
          }
        }
        return;
      }
      if (ev.key !== "Escape") return;
      if (soundPopoverOpen) { setSoundPopoverOpen(false, true); return; }
      var tp = $("termPopover");
      if (tp && tp.classList.contains("is-open")) { closeTermPopover(true); return; }
      closeTopModal();
    });

    document.addEventListener("visibilitychange", function () { if (!document.hidden) document.title = baseTitle; });
    window.addEventListener("focus", function () { document.title = baseTitle; });
    window.addEventListener("pagehide", function () {
      closeRevealModal();
      if (sseRetryTimer) { clearTimeout(sseRetryTimer); sseRetryTimer = null; }
      stopPolling();
      if (activeEventSource) {
        try { activeEventSource.close(); } catch (e) {}
        activeEventSource = null;
      }
    });
    window.addEventListener("beforeunload", function () {
      closeRevealModal();
    });

    // Boot sequence
    ensureCSRFToken().catch(function () {});
    loadSettings().then(function () {
      renderTargetsList();
      renderSelectedTargetEditor();
      return loadDevices(false);
    }).then(function () {
      scheduleEstimate();
      var bootGen = statusGen;
      api("GET", "/api/v1/status").then(function (v) {
        if (statusGen === bootGen) renderView(v);
      }).catch(function () {});
      startStream();
    });
  });
})();
