/* gramvanity Control Center frontend (ES2017 baseline, strict CSP, no inline code, no innerHTML). */
(function () {
  "use strict";

  var SVG_NS = "http://www.w3.org/2000/svg";
  var NNBSP = "\u202F";
  var EM_DASH = "\u2014";
  var MAX_EXPAND_VARIANTS = 256;
  var MAX_PATTERN_LEN = 10;
  var MAX_PER_VARIANT_TARGETS = 64;
  var VARIANTS_PAGE_SIZE = 40;
  var DONATE_ADDR_UQ = "UQB5e72rCKctJnP4gtlMjVT8vKgkd_Fm7gnBwmIXyuDONATE";

  var dict = {};
  var UI_LANGS = {
    "en":    { dir: "ltr", intl: "en-US", engine: "en" },
    "ru":    { dir: "ltr", intl: "ru-RU", engine: "ru" },
    "uk":    { dir: "ltr", intl: "uk-UA", engine: "en" },
    "zh-CN": { dir: "ltr", intl: "zh-CN", engine: "en" },
    "es":    { dir: "ltr", intl: "es-ES", engine: "en" },
    "tr":    { dir: "ltr", intl: "tr-TR", engine: "en" },
    "pt-BR": { dir: "ltr", intl: "pt-BR", engine: "en" },
    "fa":    { dir: "rtl", intl: "fa-IR", engine: "en" },
    "ar":    { dir: "rtl", intl: "ar",    engine: "en" }
  };

  function normalizeUILang(lang) {
    return (lang && UI_LANGS[lang]) ? lang : "en";
  }

  function engineLang() {
    return (UI_LANGS[currentLang] && UI_LANGS[currentLang].engine) || "en";
  }

  function uiIntlLocale() {
    return (UI_LANGS[currentLang] && UI_LANGS[currentLang].intl) || "en-US";
  }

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
  var selectedLiveTargetIdx = -1; // -1 = All targets
  var liveRightTab = "variants"; // "variants" | "hits"

  var estimateTimer = null;
  var estimateSeq = 0;
  var lastSpecMeta = [];
  var lastEstimateRes = null;
  var lastEstimateMeta = [];

  var activateSeq = 0;
  var activateBusy = false;
  var revealSeq = 0;
  var revealBusy = false;
  var mergeBusy = false;
  var deleteBusy = false;
  var settingsInFlight = false;
  var settingsDirty = false;
  var logsSeq = 0;
  var jobsSeq = 0;
  var devicesSeq = 0;
  var langSeq = 0;
  var statusGen = 0;
  var livePowerSeq = 0;
  var livePrioritySeq = 0;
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
  var lastObservedStatusPower = 0;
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
  var lastOrbSubSig = "";
  var lastDevStripSig = "";
  var lastPosRowSig = "";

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
  var activeActivateCtx = null;
  var lastSyncedPriorityRun = "";
  var lastObservedStatusPriority = "";
  var livePriorityInFlight = false;
  var livePowerInFlight = false;
  var pendingReloadSeq = 0;
  var liveTargetsDraft = [];
  var liveTargetsBusy = false;
  var heroBlobCtrl = null;
  var currentThemePref = (function () {
    try {
      var saved = window.localStorage.getItem("gv_theme");
      if (saved === "auto" || saved === "dark" || saved === "light") return saved;
    } catch (e) {}
    return "auto";
  })();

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

  function bannerIconId(tone) {
    if (tone === "ok") return "ic-check-circle";
    if (tone === "error") return "ic-x-circle";
    return "ic-alert";
  }

  function makeBannerEl(tone, text) {
    var t = (tone === "ok" || tone === "error") ? tone : "warn";
    var node = el("div", "banner " + t);
    node.setAttribute("role", t === "error" ? "alert" : "status");
    node.appendChild(svgIcon(bannerIconId(t), "ic ic-sm banner-ic"));
    node.appendChild(el("span", "banner-text", text || ""));
    return node;
  }

  function setBannerState(node, tone, text) {
    if (!node) return;
    if (!text) {
      clearEl(node);
      node.className = "banner hidden";
      node.removeAttribute("role");
      return;
    }
    var t = (tone === "ok" || tone === "error") ? tone : "warn";
    clearEl(node);
    node.className = "banner " + t;
    node.setAttribute("role", t === "error" ? "alert" : "status");
    node.appendChild(svgIcon(bannerIconId(t), "ic ic-sm banner-ic"));
    node.appendChild(el("span", "banner-text", text));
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
    if (heroBlobCtrl && heroBlobCtrl.syncVisibility) heroBlobCtrl.syncVisibility();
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
    if (heroBlobCtrl && heroBlobCtrl.syncVisibility) heroBlobCtrl.syncVisibility();
    if (restored && restored.isConnected && !restored.closest("[inert]")) {
      try { restored.focus(); } catch (e) {}
    }
  }

  function closeTopModal() {
    if (!modalStack.length) return false;
    var top = modalStack[modalStack.length - 1];
    if (top.id === "infoModal") closeInfoModal();
    else if (top.id === "activateQrLightbox") closeActivateQrLightbox();
    else if (top.id === "revealModal") closeRevealModal();
    else if (top.id === "donateModal") closeDonateModal();
    else if (top.id === "liveTargetsModal") closeLiveTargetsModal();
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

  async function api(method, path, body, _retried) {
    var m = String(method || "GET").toUpperCase();
    var isMutating = (m !== "GET" && m !== "HEAD" && m !== "OPTIONS");
    var opts = {
      method: m,
      credentials: "same-origin",
      headers: {}
    };
    if (isMutating) {
      var csrf = await ensureCSRFToken();
      if (csrf) opts.headers["X-CSRF"] = csrf;
    }
    if (body !== undefined) {
      opts.headers["Content-Type"] = "application/json";
      opts.body = JSON.stringify(body);
    }
    var res = await fetch(path, opts);
    var rawText = "";
    try { rawText = await res.text(); } catch (e) {}
    if (res.status === 403 && isMutating && !_retried && /csrf/i.test(rawText)) {
      cachedCSRFToken = "";
      return api(method, path, body, true);
    }
    var data = {};
    if (rawText) {
      try { data = JSON.parse(rawText); } catch (e) { data = {}; }
    }
    if (!res.ok) {
      var fallbackText = rawText ? rawText.replace(/\s+/g, " ").trim().slice(0, 240) : "";
      throw new Error((data && data.error) || fallbackText || ("HTTP " + res.status));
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

  var LOCALE_UNITS = {
    "en":    { s: " s", min: " min", mShort: "m", h: " h", hTight: "h", d: " d", y: " y", lt1s: "< 1 s", gt1My: "> 1M y", k: "K", m: "M", b: "B", t: "T", sep: "", bU: " B", kbU: " KB", mbU: " MB", compactSpace: false },
    "ru":    { s: " с", min: " мин", mShort: " мин", h: " ч", hTight: " ч", d: " дн", y: " лет", lt1s: "< 1 с", gt1My: "> 1 млн лет", k: " тыс", m: " млн", b: " млрд", t: " трлн", sep: " ", bU: " Б", kbU: " КБ", mbU: " МБ", compactSpace: true },
    "uk":    { s: " с", min: " хв", mShort: " хв", h: " год", hTight: " год", d: " дн", y: " років", lt1s: "< 1 с", gt1My: "> 1 млн років", k: " тис", m: " млн", b: " млрд", t: " трлн", sep: " ", bU: " Б", kbU: " КБ", mbU: " МБ", compactSpace: true },
    "zh-CN": { s: " 秒", min: " 分", mShort: " 分", h: " 小时", hTight: " 时", d: " 天", y: " 年", lt1s: "< 1 秒", gt1My: "> 100 万年", k: "K", m: "M", b: "B", t: "T", sep: "", bU: " B", kbU: " KB", mbU: " MB", compactSpace: false },
    "es":    { s: " s", min: " min", mShort: "m", h: " h", hTight: "h", d: " d", y: " a", lt1s: "< 1 s", gt1My: "> 1M a", k: "K", m: "M", b: "B", t: "T", sep: "", bU: " B", kbU: " KB", mbU: " MB", compactSpace: false },
    "tr":    { s: " sn", min: " dk", mShort: " dk", h: " sa", hTight: " sa", d: " g", y: " y", lt1s: "< 1 sn", gt1My: "> 1M y", k: "K", m: "M", b: "B", t: "T", sep: "", bU: " B", kbU: " KB", mbU: " MB", compactSpace: false },
    "pt-BR": { s: " s", min: " min", mShort: "m", h: " h", hTight: "h", d: " d", y: " a", lt1s: "< 1 s", gt1My: "> 1M a", k: "K", m: "M", b: "B", t: "T", sep: "", bU: " B", kbU: " KB", mbU: " MB", compactSpace: false },
    "fa":    { s: " ث", min: " دق", mShort: " دق", h: " س", hTight: " س", d: " روز", y: " سال", lt1s: "کمتر از 1 ث", gt1My: "بیش از 1 میلیون سال", k: " هزار", m: " میلیون", b: " میلیارد", t: " تریلیون", sep: " ", bU: " بایت", kbU: " کیلوبایت", mbU: " مگابایت", compactSpace: true },
    "ar":    { s: " ث", min: " د", mShort: " د", h: " س", hTight: " س", d: " ي", y: " سنة", lt1s: "أقل من 1 ث", gt1My: "أكثر من 1 مليون سنة", k: " ألف", m: " مليون", b: " مليار", t: " تريليون", sep: " ", bU: " بايت", kbU: " ك.ب", mbU: " م.ب", compactSpace: true }
  };

  function localeUnits() {
    return LOCALE_UNITS[currentLang] || LOCALE_UNITS.en;
  }

  function formatCompactCount(n) {
    if (typeof n !== "number" || !isFinite(n) || n < 0) return EM_DASH;
    if (n < 1e6) return formatNumber(n);
    if (n >= 9.9995e14) return "10^" + Math.round(Math.log10(n));
    var u = localeUnits();
    var p = u.compactSpace && u.m.charAt(0) !== " " ? " " : "";
    if (n >= 1e12) return (n / 1e12).toFixed(1).replace(/\.0$/, "") + p + u.t;
    if (n >= 1e9) return (n / 1e9).toFixed(1).replace(/\.0$/, "") + p + u.b;
    return (n / 1e6).toFixed(1).replace(/\.0$/, "") + p + u.m;
  }

  function formatCompactRate(rate) {
    if (typeof rate !== "number" || !isFinite(rate) || rate <= 0) return EM_DASH;
    var u = localeUnits();
    var perS = dict.unit_per_sec_short || "/s";
    var p = u.compactSpace && u.k.charAt(0) !== " " ? " " : "";
    if (rate >= 1e9) return (rate / 1e9).toFixed(2).replace(/\.?0+$/, "") + p + u.b + perS;
    if (rate >= 1e6) return (rate / 1e6).toFixed(2).replace(/\.?0+$/, "") + p + u.m + perS;
    if (rate >= 1e3) return (rate / 1e3).toFixed(1).replace(/\.0$/, "") + p + u.k + perS;
    return formatNumber(rate) + perS;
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

  function ukYearWord(years, isFractional) {
    if (isFractional) return "роки";
    var n = Math.abs(Math.round(years)) % 100;
    var n1 = n % 10;
    if (n > 10 && n < 20) return "років";
    if (n1 === 1) return "рік";
    if (n1 >= 2 && n1 <= 4) return "роки";
    return "років";
  }

  function formatDuration(sec) {
    if (typeof sec !== "number" || !isFinite(sec) || sec < 0) return EM_DASH;
    var u = localeUnits();
    var ru = currentLang === "ru";
    var uk = currentLang === "uk";
    if (sec === 0) return "0" + u.s;
    if (sec < 1) return u.lt1s;
    if (sec < 60) return Math.round(sec) + u.s;
    if (sec < 600) {
      var mins = Math.floor(sec / 60);
      var remS = Math.round(sec % 60);
      if (remS === 60) { mins += 1; remS = 0; }
      if (remS === 0) return mins + u.mShort;
      return mins + u.mShort + " " + remS + (u.s.charAt(0) === " " && !u.compactSpace && u.mShort === "m" ? u.s.slice(1) : u.s);
    }
    if (sec < 3600) return Math.round(sec / 60) + u.min;
    if (sec < 172800) {
      var hrs = Math.floor(sec / 3600);
      var remM = Math.round((sec % 3600) / 60);
      if (remM === 60) { hrs += 1; remM = 0; }
      if (remM === 0 || hrs >= 10) return hrs + u.h;
      return hrs + u.hTight + " " + remM + u.mShort;
    }
    if (sec < 31557600) return Math.round(sec / 86400) + u.d;
    var yrs = sec / 31557600;
    if (yrs > 1e6) return u.gt1My;
    if (yrs >= 100) return formatNumber(yrs) + (uk ? (" " + ukYearWord(yrs, false)) : (ru ? (" " + ruYearWord(yrs, false)) : u.y));
    var fixed = yrs.toFixed(1);
    var frac = !fixed.endsWith(".0");
    var clean = frac ? fixed : String(Math.round(yrs));
    return clean + (uk ? (" " + ukYearWord(yrs, frac)) : (ru ? (" " + ruYearWord(yrs, frac)) : u.y));
  }

  function formatCheckpointAge(sec) {
    if (typeof sec !== "number" || !isFinite(sec) || sec < 0) return EM_DASH;
    if (sec < 2) return tr("ckpt_just_now");
    return tr("ckpt_ago", { t: formatDuration(sec) });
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
      return new Intl.DateTimeFormat(uiIntlLocale(), {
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
    var u = localeUnits();
    if (b >= 1048576) return (b / 1048576).toFixed(1).replace(/\.0$/, "") + u.mbU;
    if (b >= 1024) return Math.max(1, Math.round(b / 1024)) + u.kbU;
    return formatNumber(b) + u.bU;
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

  /* ==================== THEME, ANIMATION LEVEL & SOUND ENGINE ==================== */
  function normalizeThemePref(v) {
    return (v === "dark" || v === "light" || v === "auto") ? v : "auto";
  }

  function resolveEffectiveTheme(pref) {
    var p = normalizeThemePref(pref);
    if (p === "dark" || p === "light") return p;
    try {
      if (window.matchMedia && window.matchMedia("(prefers-color-scheme: light)").matches) {
        return "light";
      }
    } catch (e) {}
    return "dark";
  }

  function applyTheme(pref) {
    currentThemePref = normalizeThemePref(pref);
    var effective = resolveEffectiveTheme(currentThemePref);
    document.documentElement.setAttribute("data-theme", effective);
    try { window.localStorage.setItem("gv_theme", currentThemePref); } catch (e) {}
    if (heroBlobCtrl && heroBlobCtrl.onThemeChange) heroBlobCtrl.onThemeChange(effective);
  }

  function syncSliderFill(inp) {
    if (!inp) return;
    var min = parseFloat(inp.min);
    var max = parseFloat(inp.max);
    var val = parseFloat(inp.value);
    if (isNaN(min)) min = 0;
    if (isNaN(max) || max <= min) max = 100;
    if (isNaN(val)) val = min;
    var pct = Math.max(0, Math.min(100, ((val - min) / (max - min)) * 100));
    inp.style.setProperty("--slider-pct", pct.toFixed(1) + "%");
  }

  function applyAnimationLevel(level) {
    var v = (level === "fast" || level === "off") ? level : "full";
    document.documentElement.setAttribute("data-anim", v);
    try { window.localStorage.setItem("gv_anim", v); } catch (e) {}
    if (heroBlobCtrl && heroBlobCtrl.onAnimChange) heroBlobCtrl.onAnimChange(v);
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
    if ($("sSound")) $("sSound").checked = on;
    if ($("popSoundEnabled")) $("popSoundEnabled").checked = on;
    if ($("sSoundVol")) { $("sSoundVol").value = String(vol); syncSliderFill($("sSoundVol")); }
    if ($("popSoundVol")) { $("popSoundVol").value = String(vol); syncSliderFill($("popSoundVol")); }
    if ($("sSoundVolVal")) $("sSoundVolVal").textContent = String(vol) + "%";
    if ($("popSoundVolVal")) $("popSoundVolVal").textContent = String(vol) + "%";
    var btn = $("btnSoundPopover");
    var ic = $("btnSoundIcon");
    if (btn && ic) {
      var audible = on && vol > 0;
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
    if (btn) {
      btn.setAttribute("aria-expanded", String(soundPopoverOpen));
      btn.classList.toggle("active", soundPopoverOpen);
    }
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
    syncSegLabels();
  }

  async function loadLang(lang) {
    var seq = ++langSeq;
    var targetLang = normalizeUILang(lang);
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

    var nextDict = null;
    try {
      var res = await fetch("/i18n/" + targetLang + ".json", { credentials: "same-origin" });
      if (seq !== langSeq) return;
      if (res.ok) {
        nextDict = await res.json();
        if (seq !== langSeq) return;
      }
    } catch (e) {
      if (seq !== langSeq) return;
    }
    if (!nextDict) {
      if ($("sLang")) $("sLang").value = currentLang;
      return;
    }

    currentLang = targetLang;
    document.documentElement.lang = currentLang;
    document.documentElement.dir = "ltr";
    document.documentElement.setAttribute("data-text-dir", UI_LANGS[currentLang].dir);
    dict = nextDict;
    applyI18nInPlace();
    try { window.localStorage.setItem("gv_lang", currentLang); } catch (e) {}
    lastLiveTargetsSig = "";
    lastLiveVariantsSig = "";
    lastLiveHitsSig = "";
    lastRunConfigSig = "";
    lastOrbSubSig = "";
    lastDevStripSig = "";
    lastPosRowSig = "";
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
      setBannerState(
        $("selftestResultBanner"),
        lastSelftestBanner.tone,
        lastSelftestBanner.key ? tr(lastSelftestBanner.key) : (lastSelftestBanner.raw || "")
      );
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
            var tokText = line.slice(0, sep);
            var isAsciiTok = /^[ -~\u2013\u2014]+$/.test(tokText);
            row.appendChild(el("span", isAsciiTok ? "info-ed-tok mono" : "info-ed-tok", tokText));
            row.appendChild(el("span", "info-ed-desc", line.slice(sep + 3)));
            edList.appendChild(row);
          }
          bodyEl.appendChild(edList);
        } else {
          var ul = el("ul", "info-list");
          for (var u = 0; u < lines.length; u++) {
            var uline = lines[u].trim().replace(/^\u2022\s*/, "");
            if (!uline) continue;
            var li = el("li", "");
            li.appendChild(el("span", "", uline));
            ul.appendChild(li);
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
    closeRevealModal();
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
    if (heroBlobCtrl && heroBlobCtrl.syncVisibility) heroBlobCtrl.syncVisibility();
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
      setBannerState(warn, "warn", tr("warn_low_cu", { cu: lowDev.compute_units }));
    } else if (selIdxs.length >= 2 && hasFastDgpu && hasCpu) {
      setBannerState(warn, "warn", tr("warn_mixed_dgpu_cpu"));
    } else {
      setBannerState(warn, "", "");
    }
  }

  function formatPriorityLabel(p) {
    var v = String(p || "normal").toLowerCase();
    if (v === "below" || v === "above" || v === "high") return tr("prio_" + v);
    return tr("prio_normal");
  }

  function updateAdvancedSummary() {
    var node = $("advancedSummary");
    if (!node) return;
    var be = ($("fBackend") && $("fBackend").value) || "auto";
    var prio = ($("fPriority") && $("fPriority").value) || "normal";
    var pwr = parseInt(($("fPower") && $("fPower").value) || "65", 10) || 65;
    var th = parseInt(($("fThreads") && $("fThreads").value) || "0", 10) || 0;
    var tries = parseInt(($("fTries") && $("fTries").value) || "0", 10) || 0;
    var stop = parseInt(($("fStopAfter") && $("fStopAfter").value) || "0", 10) || 0;
    var flags = selectionDeviceFlags(resolveSelectedDeviceIndices(), be);
    var parts = [formatBackendName(be)];
    if (!flags.cpuOnly) parts.push(String(pwr) + "%");
    if (prio && prio !== "normal") parts.push(formatPriorityLabel(prio));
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

  function pickCharClassRepresentative(body) {
    // Expand simple ranges (e.g. A-D -> A..D) and pick one clean representative:
    // prefer uppercase ASCII letter, then any alphanumeric, else underscore for separator classes ([_-]).
    var chars = [];
    for (var i = 0; i < body.length; i++) {
      if (i + 2 < body.length && body[i + 1] === "-") {
        var c0 = body.charCodeAt(i);
        var c1 = body.charCodeAt(i + 2);
        if (c0 <= c1 && (c1 - c0) <= 64) {
          for (var c = c0; c <= c1; c++) chars.push(String.fromCharCode(c));
          i += 2;
          continue;
        }
      }
      chars.push(body[i]);
    }
    var firstAlnum = "";
    for (var j = 0; j < chars.length; j++) {
      var ch = chars[j];
      if (ch >= "A" && ch <= "Z") return ch;
      if (!firstAlnum && /[A-Za-z0-9]/.test(ch)) firstAlnum = ch;
    }
    return firstAlnum || "_";
  }

  function collapsePatternForAutoLabel(pat) {
    var s = String(pat || "");
    var out = "";
    for (var i = 0; i < s.length; i++) {
      if (s[i] === "[") {
        var end = s.indexOf("]", i + 1);
        if (end > i + 1) {
          out += pickCharClassRepresentative(s.slice(i + 1, end));
          i = end;
          continue;
        }
      }
      out += s[i];
    }
    return out;
  }

  function autoLabelForTarget(t, idx) {
    var raw = String((t && t.label) || "").trim();
    if (raw) return sanitizeTargetLabel(raw, "t" + (idx + 1));
    var prefs = splitPatterns(t && t.prefixes);
    var sufs = splitPatterns(t && t.suffixes);
    var seed = collapsePatternForAutoLabel(sufs[0] || prefs[0] || "");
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

  function compactCharClass(chars, ignoreCase) {
    var seen = {};
    var uniq = [];
    for (var i = 0; i < chars.length; i++) {
      var ch = chars[i];
      var key = ignoreCase ? ch.toLowerCase() : ch;
      if (!seen[key]) {
        seen[key] = true;
        uniq.push(ignoreCase && /^[a-z]$/.test(ch) ? ch.toUpperCase() : ch);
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
      merged += (outPos === diffPos) ? compactCharClass(allChars, ignoreCase) : parsed[0].rawTokens[outPos];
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

  function isRedundantAllFirstPrefix(pat, ignoreCase) {
    var p = parsePatternTokens(pat, ignoreCase);
    if (!p.ok || p.slots.length !== 1) return false;
    var first = p.slots[0];
    var mask = 0;
    for (var i = 0; i < first.length; i++) {
      var ch = ignoreCase ? first[i].toUpperCase() : first[i];
      if (ch === "A") mask |= 1;
      else if (ch === "B") mask |= 2;
      else if (ch === "C") mask |= 4;
      else if (ch === "D") mask |= 8;
    }
    return mask === 15;
  }

  function hasAnyRedundantADPrefix(prefs, ignoreCase) {
    if (!prefs || !prefs.length) return false;
    for (var i = 0; i < prefs.length; i++) {
      if (isRedundantAllFirstPrefix(prefs[i], ignoreCase)) return true;
    }
    return false;
  }

  function effectivePrefixesForTarget(target, prefs, sufs) {
    if (!prefs || !prefs.length) return [];
    var ic = !!(target && target.ignore_case);
    var match = (target && target.match) || "and";
    if (!target.all_patterns && match === "and" && sufs && sufs.length > 0 && hasAnyRedundantADPrefix(prefs, ic)) {
      return [];
    }
    return prefs;
  }

  function variantSubsumes(exV, actV, ignoreCase) {
    if (!exV || !actV || exV.kind !== "both" || actV.kind !== "both" || exV.key === actV.key) return false;
    var exP = ignoreCase ? String(exV.prefix || "").toLowerCase() : String(exV.prefix || "");
    var actP = ignoreCase ? String(actV.prefix || "").toLowerCase() : String(actV.prefix || "");
    var exS = ignoreCase ? String(exV.suffix || "").toLowerCase() : String(exV.suffix || "");
    var actS = ignoreCase ? String(actV.suffix || "").toLowerCase() : String(actV.suffix || "");
    if (!exP || !exS || actP.length < exP.length || actS.length < exS.length) return false;
    return actP.indexOf(exP) === 0 && actS.slice(actS.length - exS.length) === exS;
  }

  function pruneSubsumingMutes(target, variants) {
    if (!target || target.all_patterns || !target.variantOverrides || !variants || variants.length < 2) return;
    var ic = !!target.ignore_case;
    var changed = true;
    while (changed) {
      changed = false;
      for (var i = 0; i < variants.length; i++) {
        var exV = variants[i];
        if (exV.kind !== "both") continue;
        var ov = getVariantOverride(target, exV.key);
        if (!ov || (!ov.muted && ov.count !== 0)) continue;
        for (var j = 0; j < variants.length; j++) {
          var actV = variants[j];
          if (actV.kind !== "both" || actV.key === exV.key) continue;
          var aov = getVariantOverride(target, actV.key);
          if (aov && (aov.muted || aov.count === 0)) continue;
          if (variantSubsumes(exV, actV, ic)) {
            setVariantOverride(target, exV.key, { muted: false, count: null });
            changed = true;
            break;
          }
        }
      }
    }
  }

  function expandExcludePairKeys(excludes, ignoreCase) {
    var out = {};
    if (!Array.isArray(excludes) || !excludes.length) return out;
    var totalAdded = 0;
    for (var i = 0; i < excludes.length; i++) {
      var raw = String(excludes[i] || "");
      var colon = raw.indexOf(":");
      if (colon <= 0 || colon >= raw.length - 1) continue;
      var pre = raw.slice(0, colon);
      var suf = raw.slice(colon + 1);
      var pe = expandPatternList([pre], ignoreCase, MAX_EXPAND_VARIANTS);
      var se = expandPatternList([suf], ignoreCase, MAX_EXPAND_VARIANTS);
      if (!pe.ok || !se.ok || pe.overflow || se.overflow ||
          pe.items.length * se.items.length > MAX_EXPAND_VARIANTS ||
          totalAdded + pe.items.length * se.items.length > MAX_EXPAND_VARIANTS * 4) {
        out[variantKey("both", pre, suf, ignoreCase)] = true;
        continue;
      }
      for (var pi = 0; pi < pe.items.length; pi++) {
        for (var si = 0; si < se.items.length; si++) {
          out[variantKey("both", pe.items[pi], se.items[si], ignoreCase)] = true;
          totalAdded++;
        }
      }
    }
    return out;
  }

  function buildExcludedKeySet(target) {
    if (!target || !Array.isArray(target.excludes) || !target.excludes.length) return null;
    return expandExcludePairKeys(target.excludes, !!target.ignore_case);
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

    // 2. Redundant bare [A-D] prefix (every valid TON address already starts with A-D)
    if (hasAnyRedundantADPrefix(prefs, ic)) {
      var keptPrefs = [];
      for (var rp = 0; rp < prefs.length; rp++) {
        if (!isRedundantAllFirstPrefix(prefs[rp], ic)) keptPrefs.push(prefs[rp]);
      }
      var sugRed = keptPrefs.join(", ");
      if (keptPrefs.length === 0 && sufs.length > 0 && (target.match || "and") === "and") {
        return {
          field: "prefixes",
          suggested: sugRed,
          messageKey: target.all_patterns ? "hint_prefix_ad_redundant_each" : "hint_prefix_ad_redundant_and"
        };
      }
      return {
        field: "prefixes",
        suggested: sugRed,
        messageKey: "hint_prefix_ad_matches_all"
      };
    }

    // 3. Merge similar prefixes (e.g. [A-D]x, [A-D]y -> [A-D][xy], ATON, BTON, CTON, DTON -> [A-D]TON)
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

    // 4. Merge similar suffixes (e.g. VIP7, VIP8, VIP9 -> VIP[7-9])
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
    var rawPrefs = Array.isArray(target.prefixes) ? target.prefixes : splitPatterns(target.prefixes);
    var sufs = Array.isArray(target.suffixes) ? target.suffixes : splitPatterns(target.suffixes);
    var prefs = effectivePrefixesForTarget(target, rawPrefs, sufs);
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
    var pAuto = p0 ? sanitizeTargetLabel(collapsePatternForAutoLabel(p0), "") : "";
    var sAuto = s0 ? sanitizeTargetLabel(collapsePatternForAutoLabel(s0), "") : "";
    var psAuto = (p0 && s0) ? sanitizeTargetLabel(collapsePatternForAutoLabel(p0 + "_" + s0), "") : "";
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
      for (var v = 0; v < exp.variants.length; v++) {
        var ov = multi ? getVariantOverride(t, exp.variants[v].key) : null;
        if (ov && (ov.muted || ov.count === 0)) continue;
        if (estimateVariantPhrasesLocal(exp.variants[v], !!t.ignore_case, formVal).possible) {
          foundValid = true;
          break;
        }
      }
    }
    return foundValid;
  }

  /* ==================== UNIFIED VARIANTS INSPECTOR (SEARCH / LIVE / HISTORY, VARIANT 3 2-COL GRID) ==================== */
  function fillVariantEstNode(node, ewc, rate) {
    if (!node) return;
    clearEl(node);
    node.setAttribute("data-variant-expected", String(ewc));
    if (rate > 0) {
      node.appendChild(el("strong", "", "~" + formatDuration(ewc / rate)));
      node.appendChild(el("span", "", formatCompactCount(ewc)));
    } else {
      node.appendChild(el("strong", "", "~" + formatCompactCount(ewc)));
      node.appendChild(el("span", "", tr("unit_phrases")));
    }
    node.title = (ewc >= 1e15 ? formatCompactCount(ewc) : formatNumber(ewc)) + " " + tr("unit_phrases");
  }

  function renderVariantsInspector(container, opts) {
    var prevListEl = container ? container.querySelector(".inspector-list") : null;
    var savedScrollTop = prevListEl ? prevListEl.scrollTop : 0;
    var savedFocusKey = "";
    var savedFocusRole = "";
    if (container && document.activeElement && container.contains(document.activeElement)) {
      savedFocusKey = document.activeElement.getAttribute("data-vkey") || "";
      savedFocusRole = document.activeElement.getAttribute("data-vrole") || "";
    }
    clearEl(container);
    var scope = opts.scope || "search";
    var multiTargets = (!opts.editable && Array.isArray(opts.targets) && opts.targets.length > 0) ? opts.targets : null;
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

    // Multi-target combined "All" view (Live & History)
    if (multiTargets) {
      var combined = [];
      var overflowCount = 0;
      var combinedProb = 0;
      for (var mi = 0; mi < multiTargets.length; mi++) {
        var mt = multiTargets[mi];
        if (!mt || !mt.target) continue;
        var mexp = expandTargetVariants(mt.target);
        if (!mexp.ok) continue;
        if (mexp.overflow) { overflowCount += mexp.total; continue; }
        var mActive = mt.activeVariantKeys || null;
        var mExcl = buildExcludedKeySet(mt.target);
        for (var mv = 0; mv < mexp.variants.length; mv++) {
          var vItem = mexp.variants[mv];
          if (mActive && !mActive[vItem.key]) continue;
          if (mExcl && mExcl[vItem.key]) continue;
          combined.push({
            v: vItem,
            target: mt.target,
            tLabel: mt.label || autoLabelForTarget(mt.target, mi),
            vp: (mt.variantProgress && mt.variantProgress[vItem.key]) ? mt.variantProgress[vItem.key] : null
          });
        }
        var mtExp = (!mt.target.all_patterns && mt.expected > 0)
          ? mt.expected
          : computeLocalCombinedExpected(mexp, mt.target, formVal, mt.variantProgress, mt.activeVariantKeys);
        if (mtExp > 0) combinedProb += 1 / mtExp;
      }

      var mHead = el("div", "sec-head");
      var mLeft = el("div", "sec-title");
      var mTitleSp = el("span", "", tr("variants_title"));
      mTitleSp.setAttribute("data-i18n", "variants_title");
      mLeft.appendChild(mTitleSp);
      if (combined.length > 0) mLeft.appendChild(el("span", "variants-count tabular", String(combined.length)));
      mHead.appendChild(mLeft);
      if (combinedProb > 0) {
        var mCombExp = 1 / combinedProb;
        var mSum = el("div", "inspector-summary tabular");
        if (scope === "live") mSum.setAttribute("data-live-summary-expected", String(mCombExp));
        fillReadOnlyInspectorSummary(mSum, mCombExp, estRate);
        mHead.appendChild(mSum);
      }
      box.appendChild(mHead);

      if (!combined.length && overflowCount > 0) {
        box.appendChild(makeBannerEl("warn", tr("variants_overflow", { n: formatNumber(overflowCount) })));
        return;
      }
      if (!combined.length) {
        box.appendChild(makeEmptyState("variants_empty_hint"));
        return;
      }

      var mListHost = el("div", "inspector-list grid-2");
      var mPagerHost = el("div", "inspector-pager hidden");
      if (combined.length > 6 || stateRef.query) {
        var mSw = el("div", "input-search-wrap");
        mSw.appendChild(svgIcon("ic-search", "ic ic-sm input-search-ic"));
        var mInp = el("input", "input pill");
        mInp.type = "text";
        mInp.value = stateRef.query;
        mInp.setAttribute("data-i18n-placeholder", "variants_search_ph");
        mInp.placeholder = tr("variants_search_ph");
        mInp.setAttribute("data-i18n-aria", "variants_search_ph");
        mInp.setAttribute("aria-label", tr("variants_search_ph"));
        mInp.addEventListener("input", function () {
          stateRef.query = mInp.value;
          stateRef.page = 1;
          renderMultiPage();
        });
        mSw.appendChild(mInp);
        box.appendChild(mSw);
      }
      box.appendChild(mListHost);
      box.appendChild(mPagerHost);

      function renderMultiPage() {
        clearEl(mListHost);
        clearEl(mPagerHost);
        var q = String(stateRef.query || "").trim().toLowerCase();
        var filt = [];
        for (var fi = 0; fi < combined.length; fi++) {
          var ci = combined[fi];
          var hay = (ci.tLabel + " " + ci.v.prefix + " " + ci.v.suffix).toLowerCase();
          if (!q || hay.indexOf(q) >= 0) filt.push(ci);
        }
        if (!filt.length) {
          mListHost.appendChild(makeEmptyState("variants_no_match"));
          mPagerHost.classList.add("hidden");
          return;
        }
        var totalPages = Math.max(1, Math.ceil(filt.length / VARIANTS_PAGE_SIZE));
        if (stateRef.page > totalPages) stateRef.page = totalPages;
        if (stateRef.page < 1) stateRef.page = 1;
        var stIdx = (stateRef.page - 1) * VARIANTS_PAGE_SIZE;
        var enIdx = Math.min(filt.length, stIdx + VARIANTS_PAGE_SIZE);

        for (var j = stIdx; j < enIdx; j++) {
          var item = filt[j];
          var v = item.v;
          var vp = item.vp;
          var isDoneVar = !!(vp && vp.done);
          var vEst = estimateVariantPhrasesLocal(v, !!item.target.ignore_case, formVal);
          var row = el("div", "variant-row" + (isDoneVar ? " is-done" : "") + (!vEst.possible ? " is-impossible" : ""));
          var mainCol = el("div", "variant-main-col");
          var patEl = el("div", "variant-pattern");
          fillVariantPattern(patEl, v, formVal);
          mainCol.appendChild(patEl);
          if (multiTargets.length > 1) {
            mainCol.appendChild(el("div", "variant-target-sub", item.tLabel));
          }
          row.appendChild(mainCol);

          var right = el("div", "variant-right");
          if (isDoneVar) {
            right.appendChild(buildTargetProgressNode({ hits: vp.hits, count: vp.countStr || "1", done: true }, true));
          } else if (!vEst.possible) {
            right.appendChild(el("span", "tag danger", tr("estimate_impossible_short")));
          } else {
            var estSpan = el("div", "variant-est tabular");
            var baseCntM = (vp && vp.count > 0) ? vp.count : ((item.target.all_patterns && item.target.count > 0) ? item.target.count : 1);
            var remCnt = (vp && vp.count > 1 && vp.hits > 0 && vp.hits < vp.count) ? (vp.count - vp.hits) : baseCntM;
            var ewc = vEst.expected * Math.max(1, remCnt);
            estSpan.setAttribute("data-variant-est-key", v.key);
            fillVariantEstNode(estSpan, ewc, estRate);
            row.appendChild(estSpan);
            if (vp && vp.count > 1) {
              right.appendChild(buildTargetProgressNode({ hits: vp.hits, count: vp.countStr || String(vp.count), done: false }, true));
            }
          }
          if (right.childNodes.length > 0) row.appendChild(right);
          mListHost.appendChild(row);
        }

        if (totalPages > 1) {
          mPagerHost.classList.remove("hidden");
          var prevB = el("button", "pill-btn sm");
          prevB.type = "button";
          prevB.disabled = stateRef.page <= 1;
          prevB.appendChild(svgIcon("ic-chevron-left", "ic ic-xs"));
          prevB.appendChild(el("span", "", tr("btn_prev")));
          prevB.addEventListener("click", function () { if (stateRef.page > 1) { stateRef.page--; renderMultiPage(); } });
          var infoS = el("span", "row-sub tabular", tr("pager_info", { page: stateRef.page, pages: totalPages, total: formatNumber(filt.length) }));
          var nextB = el("button", "pill-btn sm");
          nextB.type = "button";
          nextB.disabled = stateRef.page >= totalPages;
          nextB.appendChild(el("span", "", tr("btn_next")));
          nextB.appendChild(svgIcon("ic-chevron-right", "ic ic-xs"));
          nextB.addEventListener("click", function () { if (stateRef.page < totalPages) { stateRef.page++; renderMultiPage(); } });
          mPagerHost.appendChild(prevB);
          mPagerHost.appendChild(infoS);
          mPagerHost.appendChild(nextB);
        } else {
          mPagerHost.classList.add("hidden");
        }
      }
      renderMultiPage();
      if (savedScrollTop > 0 && mListHost) {
        mListHost.scrollTop = savedScrollTop;
      }
      return;
    }

    if (!target) {
      box.appendChild(makeEmptyState("variants_empty_hint"));
      return;
    }

    var exp = expandTargetVariants(target);
    var multi = !exp.overflow && exp.variants.length > 1;
    var roExclSet = !editable ? buildExcludedKeySet(target) : null;
    if (editable && multi && !target.all_patterns) {
      pruneSubsumingMutes(target, exp.variants);
    }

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
      if (roExclSet && roExclSet[exp.variants[ac].key]) continue;
      totalVariantsShown++;
      var ov0 = (editable && multi) ? getVariantOverride(target, exp.variants[ac].key) : null;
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
      box.appendChild(makeBannerEl("error", tr(errKey, { max: MAX_PATTERN_LEN })));
      return;
    }

    if (!exp.overflow && exp.variants.length === 0) {
      box.appendChild(makeEmptyState("variants_empty_hint"));
      return;
    }

    if (exp.overflow) {
      box.appendChild(makeBannerEl("warn", tr("variants_overflow", { n: formatNumber(exp.total) })));
      return;
    }

    // Compact 2-column grid (Variant 3) across both Any-of and Per-variant modes
    var listHost = el("div", "inspector-list grid-2");
    var pagerHost = el("div", "inspector-pager hidden");

    if (totalVariantsShown > 6 || stateRef.query) {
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
        listHost.appendChild(makeBannerEl("warn", tr("variants_all_muted")));
      }
      var activeKeys = (!editable && opts.activeVariantKeys) ? opts.activeVariantKeys : null;
      var q = String(stateRef.query || "").trim().toLowerCase();
      var filtered = [];
      for (var i = 0; i < exp.variants.length; i++) {
        var v = exp.variants[i];
        if (activeKeys && !activeKeys[v.key]) continue;
        if (roExclSet && roExclSet[v.key]) continue;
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
          var ov = (editable && multi) ? getVariantOverride(target, v.key) : null;
          var isMuted = editable && multi && !!(ov && (ov.muted || ov.count === 0));
          var effCount = isMuted ? 0 : ((ov && ov.count != null && ov.count > 0) ? ov.count : baseCount);
          var isCustomCount = editable && !isMuted && !!(ov && ov.count != null && ov.count !== baseCount);
          var vEst = estimateVariantPhrasesLocal(v, !!target.ignore_case, formVal);
          var vp = (!editable && opts.variantProgress && opts.variantProgress[v.key]) ? opts.variantProgress[v.key] : null;
          var isDoneVar = !!(vp && vp.done);
          if (vp && vp.count > 0) effCount = vp.count;

          var row = el("div", "variant-row" + (isMuted ? " is-muted" : "") + (isDoneVar ? " is-done" : "") + (!vEst.possible ? " is-impossible" : ""));
          var mainCol = el("div", "variant-main-col");
          var patEl = el("div", "variant-pattern");
          fillVariantPattern(patEl, v, formVal);
          mainCol.appendChild(patEl);
          row.appendChild(mainCol);

          var right = el("div", "variant-right");
          var estSpan = null;
          function fillRowEst(countForRow, rateForRow) {
            if (!estSpan) return;
            var mc = (target.all_patterns || !multi) ? Math.max(1, countForRow) : 1;
            fillVariantEstNode(estSpan, vEst.expected * mc, rateForRow);
          }
          if (isDoneVar) {
            var doneNode = buildTargetProgressNode({ hits: vp.hits, count: vp.countStr || String(effCount || 1), done: true }, true);
            right.appendChild(doneNode);
          } else if (!vEst.possible) {
            right.appendChild(el("span", "tag danger", tr("estimate_impossible_short")));
          } else {
            estSpan = el("div", "variant-est tabular");
            estSpan.setAttribute("data-variant-est-key", v.key);
            var remCount = (vp && vp.count > 1 && vp.hits > 0 && vp.hits < vp.count) ? (vp.count - vp.hits) : effCount;
            fillRowEst(remCount, estRate);
            row.appendChild(estSpan);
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
            var stBtns = st.querySelectorAll("button, input");
            for (var sb = 0; sb < stBtns.length; sb++) {
              stBtns[sb].setAttribute("data-vkey", v.key);
              stBtns[sb].setAttribute("data-vrole", stBtns[sb].tagName === "INPUT" ? "inp" : (sb === 0 ? "dec" : "inc"));
            }
            right.appendChild(st);
          }

          if (editable && multi && !target.all_patterns) {
            var subsumesActive = false;
            if (!isMuted && v.kind === "both") {
              for (var sa = 0; sa < exp.variants.length; sa++) {
                var actCand = exp.variants[sa];
                if (actCand.key === v.key || actCand.kind !== "both") continue;
                var aov = getVariantOverride(target, actCand.key);
                if (aov && (aov.muted || aov.count === 0)) continue;
                if (variantSubsumes(v, actCand, !!target.ignore_case)) {
                  subsumesActive = true;
                  break;
                }
              }
            }
            var muteBtn = el("button", "icon-btn xs");
            muteBtn.type = "button";
            muteBtn.setAttribute("data-vkey", v.key);
            muteBtn.setAttribute("data-vrole", "mute");
            if (subsumesActive) {
              muteBtn.disabled = true;
              muteBtn.setAttribute("aria-pressed", "false");
              muteBtn.setAttribute("aria-label", tr("variants_subsumes_active"));
              muteBtn.title = tr("variants_subsumes_active");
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
                pruneSubsumingMutes(target, exp.variants);
                renderVariantsInspector(container, opts);
                renderTargetsList();
                updateOrbSummary();
                scheduleEstimate();
              });
            }
            right.appendChild(muteBtn);
          }

          if (right.childNodes.length > 0) row.appendChild(right);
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
    if (savedScrollTop > 0 && listHost) {
      listHost.scrollTop = savedScrollTop;
    }
    if (savedFocusKey && savedFocusRole && container) {
      var candNodes = container.querySelectorAll("[data-vkey][data-vrole]");
      for (var fi = 0; fi < candNodes.length; fi++) {
        if (candNodes[fi].getAttribute("data-vkey") === savedFocusKey &&
            candNodes[fi].getAttribute("data-vrole") === savedFocusRole &&
            !candNodes[fi].disabled) {
          try { candNodes[fi].focus({ preventScroll: true }); } catch (e) {}
          break;
        }
      }
    }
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
    var exclSet = buildExcludedKeySet(target);
    if (allPat) {
      var items = [];
      for (var i = 0; i < exp.variants.length; i++) {
        var v = exp.variants[i];
        if (activeVariantKeys && !activeVariantKeys[v.key]) continue;
        if (exclSet && exclSet[v.key]) continue;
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
      if (exclSet && exclSet[v2.key]) continue;
      var ov2 = (target && target.variantOverrides) ? getVariantOverride(target, v2.key) : null;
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

  /* ==================== TARGETS CHIPS (RIGHT PANE TOP, INLINE RENAME ON ACTIVE CHIP) ==================== */
  var activeChipRename = null;

  function renderTargetsList() {
    var box = $("targetsList");
    if (!box) return;
    activeChipRename = null;
    clearEl(box);
    if (selectedTargetIdx >= targetsState.length) selectedTargetIdx = Math.max(0, targetsState.length - 1);

    for (var i = 0; i < targetsState.length; i++) {
      (function (idx) {
        var t = targetsState[idx];
        var isSel = idx === selectedTargetIdx;
        var exp = expandTargetVariants(t);
        var hasDel = targetsState.length > 1;

        var wrap = el("div", "live-target-chip-wrap" + (isSel ? " selected" : ""));
        wrap.setAttribute("data-target-row-idx", String(idx));

        var pickBtn = el("button", "live-target-chip" + (isSel ? " active" : ""));
        pickBtn.type = "button";
        pickBtn.setAttribute("aria-pressed", String(isSel));

        var dispTitle = t.label || autoLabelForTarget(t, idx);
        var listTitleSpan = el("span", "chip-lbl", dispTitle);
        listTitleSpan.setAttribute("data-target-list-title", String(idx));
        pickBtn.appendChild(listTitleSpan);

        if (exp.total > 0) {
          var activeCnt = exp.total;
          if (!exp.overflow && exp.variants.length > 1) {
            activeCnt = 0;
            for (var vc = 0; vc < exp.variants.length; vc++) {
              var ovc = getVariantOverride(t, exp.variants[vc].key);
              if (!ovc || (!ovc.muted && ovc.count !== 0)) activeCnt++;
            }
          }
          pickBtn.appendChild(el("span", "chip-cnt tabular", formatCompactCount(activeCnt)));
        }

        var editBtn = null;
        var renameInp = null;
        var renameInitialShown = "";
        var renameCancelled = false;

        function startChipRename() {
          if (!renameInp) return;
          renameInitialShown = t.label || autoLabelForTarget(t, idx);
          renameCancelled = false;
          renameInp.value = renameInitialShown;
          pickBtn.classList.add("hidden");
          if (editBtn) editBtn.classList.add("hidden");
          renameInp.classList.remove("hidden");
          activeChipRename = { idx: idx, finish: finishChipRename };
          try {
            renameInp.focus();
            renameInp.select();
          } catch (e) {}
        }

        function finishChipRename(save) {
          if (!renameInp || renameInp.classList.contains("hidden")) return;
          if (activeChipRename && activeChipRename.idx === idx) activeChipRename = null;
          if (save) {
            var raw = String(renameInp.value || "").trim();
            var prevLabel = t.label;
            if (!raw) {
              t.label = "";
            } else if (raw === renameInitialShown && !t.label) {
              t.label = "";
            } else {
              t.label = raw;
            }
            listTitleSpan.textContent = t.label || autoLabelForTarget(t, idx);
            if (t.label !== prevLabel) {
              scheduleEstimate();
            }
          }
          renameInp.classList.add("hidden");
          pickBtn.classList.remove("hidden");
          if (editBtn) editBtn.classList.remove("hidden");
        }

        pickBtn.addEventListener("mousedown", function (ev) {
          if (activeChipRename && activeChipRename.idx !== idx) ev.preventDefault();
        });
        pickBtn.addEventListener("click", function () {
          if (selectedTargetIdx === idx) return;
          if (activeChipRename) activeChipRename.finish(true);
          selectedTargetIdx = idx;
          inspectorState.search.query = "";
          inspectorState.search.page = 1;
          renderTargetsList();
          renderSelectedTargetEditor();
        });
        if (isSel) {
          pickBtn.addEventListener("dblclick", function (ev) {
            ev.preventDefault();
            startChipRename();
          });
        }
        wrap.appendChild(pickBtn);

        if (isSel) {
          renameInp = el("input", "chip-rename-input hidden");
          renameInp.type = "text";
          renameInp.maxLength = 63;
          renameInp.setAttribute("data-i18n-placeholder", "target_label_auto_ph");
          renameInp.placeholder = tr("target_label_auto_ph");
          renameInp.setAttribute("data-i18n-aria", "target_label");
          renameInp.setAttribute("aria-label", tr("target_label"));
          renameInp.addEventListener("keydown", function (ev) {
            if (ev.key === "Enter") {
              ev.preventDefault();
              finishChipRename(true);
              try { pickBtn.focus(); } catch (e) {}
            } else if (ev.key === "Escape") {
              ev.preventDefault();
              ev.stopPropagation();
              renameCancelled = true;
              finishChipRename(false);
              try { pickBtn.focus(); } catch (e) {}
            }
          });
          renameInp.addEventListener("blur", function () {
            if (renameCancelled) {
              renameCancelled = false;
              return;
            }
            finishChipRename(true);
          });
          wrap.appendChild(renameInp);

          editBtn = el("button", "chip-edit-btn");
          editBtn.type = "button";
          editBtn.setAttribute("data-i18n-title", "aria_rename_target");
          editBtn.setAttribute("data-i18n-aria", "aria_rename_target");
          editBtn.title = tr("aria_rename_target");
          editBtn.setAttribute("aria-label", tr("aria_rename_target"));
          editBtn.appendChild(svgIcon("ic-edit", "ic ic-xs"));
          editBtn.addEventListener("click", function (ev) {
            ev.stopPropagation();
            startChipRename();
          });
          wrap.appendChild(editBtn);
        }

        if (hasDel) {
          var delBtn = el("button", "chip-del-btn");
          delBtn.type = "button";
          delBtn.setAttribute("aria-label", tr("btn_remove_target"));
          delBtn.title = tr("btn_remove_target");
          delBtn.appendChild(svgIcon("ic-close", "ic ic-xs"));
          delBtn.addEventListener("mousedown", function (ev) {
            if (activeChipRename) ev.preventDefault();
          });
          delBtn.addEventListener("click", function (ev) {
            ev.stopPropagation();
            if (activeChipRename) {
              if (activeChipRename.idx === idx) activeChipRename.finish(false);
              else activeChipRename.finish(true);
            }
            targetsState.splice(idx, 1);
            if (selectedTargetIdx >= targetsState.length) selectedTargetIdx = Math.max(0, targetsState.length - 1);
            inspectorState.search.page = 1;
            clearEstimateState();
            renderTargetsList();
            renderSelectedTargetEditor();
            updateOrbSummary();
            scheduleEstimate();
          });
          wrap.appendChild(delBtn);
        }
        box.appendChild(wrap);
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

    function syncTitleDisplay() {
      var curDisplay = t.label || autoLabelForTarget(t, idx);
      var listTitle = document.querySelector('[data-target-list-title="' + idx + '"]');
      if (listTitle) listTitle.textContent = curDisplay;
    }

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
      var expEach = t.all_patterns ? expCur : expandTargetVariants({
        prefixes: t.prefixes, suffixes: t.suffixes,
        ignore_case: t.ignore_case, match: t.match, all_patterns: true
      });
      var canMultiMode = expEach.ok && !expEach.overflow && expEach.variants.length > 1;
      var canPerVariant = canMultiMode && expEach.variants.length <= MAX_PER_VARIANT_TARGETS;
      if (t.all_patterns && !canPerVariant) {
        t.all_patterns = false;
        if (expEach.ok && (expEach.overflow || expEach.variants.length > MAX_PER_VARIANT_TARGETS)) {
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
      if (expEach.ok && (expEach.overflow || expEach.variants.length > MAX_PER_VARIANT_TARGETS)) {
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
      if (hint.suggested) {
        txt.appendChild(el("code", "smart-hint-code", hint.suggested));
      }
      body.appendChild(txt);
      bar.appendChild(body);

      var applyBtn = el("button", "pill-btn sm accent-ghost", tr(hint.suggested ? "btn_apply_hint" : "btn_remove_hint"));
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
        fillVariantEstNode(node, expVal, estRate);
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
      var rawPrefs = splitPatterns(t.prefixes);
      var sufs = splitPatterns(t.suffixes);
      if (!rawPrefs.length && !sufs.length) continue;
      var prefs = effectivePrefixesForTarget(t, rawPrefs, sufs);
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
      uiTargets[uiIdx].all_patterns = effAllPatterns;

      if (!effAllPatterns && exp.ok && !exp.overflow && exp.variants.length > 1) {
        pruneSubsumingMutes(t, exp.variants);
      }

      var hasOverrides = false;
      if (exp.ok && !exp.overflow && exp.variants.length > 1) {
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
          // Non-rectangular Any-of AND subset: send exact excluded prefix:suffix pairs to C (--exclude),
          // guarding that no excluded pair subsumes a still-active variant.
          var exclPairs = [];
          for (var mi = 0; mi < exp.variants.length; mi++) {
            var mv = exp.variants[mi];
            if (mv.kind !== "both") continue;
            var mov = getVariantOverride(t, mv.key);
            if (!mov || (!mov.muted && mov.count !== 0)) continue;
            var killsActive = false;
            for (var ak = 0; ak < active.length; ak++) {
              if (variantSubsumes(mv, active[ak].v, !!t.ignore_case)) { killsActive = true; break; }
            }
            if (!killsActive) exclPairs.push(mv.prefix + ":" + mv.suffix);
          }
          uiTargets[uiIdx].prefixes = prefs;
          uiTargets[uiIdx].suffixes = sufs;
          uiTargets[uiIdx].match = "and";
          if (exclPairs.length) uiTargets[uiIdx].excludes = exclPairs;
          var tObj = {
            label: colLabel,
            prefixes: prefs,
            suffixes: sufs,
            match: "and",
            count: baseCount,
            ignore_case: !!t.ignore_case,
            all_patterns: false,
            group: uiIdx
          };
          if (exclPairs.length) tObj.excludes = exclPairs;
          targets.push(tObj);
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
      priority: ($("fPriority") && $("fPriority").value) || "normal",
      threads: flags.cpuOnly ? threads : 0,
      device: primaryDev,
      backend: backendVal,
      verify: true,
      tries: tries > 0 ? tries : 0,
      stop_after: stopAfter > 0 ? stopAfter : 0,
      lang: engineLang(),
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
    var i18nKey = (hint && hint.getAttribute("data-i18n")) || btn.getAttribute("data-i18n") || "";
    if (btn.getAttribute("data-copy-busy") === "1") return;
    btn.setAttribute("data-copy-busy", "1");
    btn.classList.add("copied-flash");
    if (hint) hint.textContent = tr("btn_copied");
    else btn.textContent = tr("btn_copied");
    setTimeout(function () {
      btn.removeAttribute("data-copy-busy");
      btn.classList.remove("copied-flash");
      var restored = i18nKey ? tr(i18nKey) : prev;
      if (hint) hint.textContent = restored;
      else btn.textContent = restored;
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
    var prevActive = document.activeElement;
    try {
      ta = document.createElement("textarea");
      ta.className = "sr-only";
      ta.value = text;
      ta.setAttribute("readonly", "readonly");
      document.body.appendChild(ta);
      try { ta.focus({ preventScroll: true }); } catch (e) { ta.focus(); }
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
      if (prevActive && prevActive.isConnected && typeof prevActive.focus === "function") {
        try { prevActive.focus({ preventScroll: true }); } catch (e) {}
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

  /* ==================== DONATE, ACTIVATE (+ QR LIGHTBOX), REVEAL MODALS ==================== */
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

  function openDonateModal() {
    var addrEl = $("donateAddrVal");
    if (addrEl) addrEl.textContent = DONATE_ADDR_UQ;
    renderQRInto($("donateQRStage"), DONATE_ADDR_UQ, 176);
    openModal("donateModal");
  }

  function closeDonateModal() {
    clearEl($("donateQRStage"));
    closeModal("donateModal");
  }

  function openActivateQrLightbox() {
    var uq = (activeActivateCtx && activeActivateCtx.uq) || "";
    if (!uq) return;
    renderQRInto($("activateQRLargeStage"), "ton://transfer/" + uq + "?amount=50000000", 296);
    if ($("activateQRLightboxAddr")) $("activateQRLightboxAddr").textContent = uq;
    openModal("activateQrLightbox");
  }

  function closeActivateQrLightbox() {
    clearEl($("activateQRLargeStage"));
    closeModal("activateQrLightbox");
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
    closeActivateQrLightbox();
    activateSeq++;
    activateBusy = false;
    activeActivateCtx = null;
    $("activateAddrUQ").textContent = "";
    $("btnActivateFundedCheck").disabled = false;
    setActivateFunded(false);
    clearEl($("activateQRStage"));
    setBannerState($("activateStatusBanner"), "", "");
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
      renderQRInto($("activateQRStage"), "ton://transfer/" + addrUQ + "?amount=50000000", 104);
    }
    setBannerState($("activateStatusBanner"), "", "");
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
    var runMsg = (action === "send" && dict.activate_sending) ? tr("activate_sending") : tr("activate_running");
    setBannerState(stBanner, "warn", runMsg);
    outBox.textContent = runMsg;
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
        setBannerState(stBanner, "ok", okMsg);
        showOk(okMsg);
      } else {
        setBannerState(stBanner, "error", res.error || tr("err_activation_failed"));
        det.open = true;
        showError(res.error || tr("err_activation_failed"));
      }
    } catch (e) {
      if (seq !== activateSeq || activeActivateCtx !== ctx) return;
      outBox.textContent = e.message;
      setBannerState(stBanner, "error", e.message);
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
    var modal = $("revealModal");
    var isOpen = !!(modal && modal.classList.contains("is-open"));
    var inStack = false;
    for (var i = 0; i < modalStack.length; i++) {
      if (modalStack[i].id === "revealModal") { inStack = true; break; }
    }
    if (revealBusy || isOpen || inStack || currentRevealPhrase) {
      revealSeq++;
      revealBusy = false;
      currentRevealPhrase = "";
      clearEl($("revealPhraseGrid"));
      clearEl($("revealTags"));
      if ($("revealMeta")) $("revealMeta").textContent = "";
    }
    if (isOpen || inStack) {
      closeModal("revealModal");
    }
  }

  async function openRevealModal(checkpointPath, indexStr, formVal) {
    if (revealBusy) return;
    revealBusy = true;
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
      var tags = $("revealTags");
      if (tags) {
        clearEl(tags);
        if (data.mode) tags.appendChild(el("span", "tag accent", data.mode));
        if (data.index !== undefined && data.index !== "") {
          tags.appendChild(el("span", "tag tabular", "#" + formatIntString(data.index)));
        }
      }
      var meta = $("revealMeta");
      if (meta) {
        var fLow = String(formVal || "uq").toLowerCase();
        var singleAddr = (fLow === "eq" ? (data.eq || data.uq) : (data.uq || data.eq)) || "";
        meta.textContent = singleAddr;
      }

      currentRevealPhrase = phrase;
      var grid = $("revealPhraseGrid");
      clearEl(grid);
      var words = currentRevealPhrase ? currentRevealPhrase.split(/\s+/) : [];
      for (var i = 0; i < words.length; i++) {
        var cell = el("div", "seed-word");
        var idxTxt = (i + 1) < 10 ? ("0" + String(i + 1)) : String(i + 1);
        cell.appendChild(el("span", "seed-idx", idxTxt));
        cell.appendChild(el("span", "seed-txt", words[i]));
        grid.appendChild(cell);
      }
      openModal("revealModal");
    } catch (e) {
      if (seq !== revealSeq) return;
      showError(e.message);
    } finally {
      if (seq === revealSeq) revealBusy = false;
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
        return d.toLocaleTimeString(uiIntlLocale(), { hour: "2-digit", minute: "2-digit" });
      } catch (e) {
        return d.toLocaleTimeString();
      }
    }
    return String(ts);
  }

  function makeShortAddrButton(fullAddr, onCopied) {
    var btn = el("button", "hit-addr-btn");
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

  function patternMatchesAddrPart(patStr, addr, isSuffix, ignoreCase) {
    if (!patStr || !addr) return false;
    var p = parsePatternTokens(patStr, ignoreCase);
    if (!p || !p.ok || !p.slots.length) return false;
    var len = p.slots.length;
    var start = isSuffix ? (addr.length - len) : 2;
    if (start < 0 || start + len > addr.length) return false;
    for (var i = 0; i < len; i++) {
      var ch = addr.charAt(start + i);
      var slots = p.slots[i];
      var okChar = false;
      for (var j = 0; j < slots.length; j++) {
        if (ignoreCase ? (slots[j].toLowerCase() === ch.toLowerCase()) : (slots[j] === ch)) {
          okChar = true;
          break;
        }
      }
      if (!okChar) return false;
    }
    return true;
  }

  function targetSpecMatchesAddr(st, addr) {
    if (!st || !addr) return false;
    var ic = !!st.ignore_case;
    var rawPrefs = Array.isArray(st.prefixes) ? st.prefixes : splitPatterns(st.prefixes);
    var sufs = Array.isArray(st.suffixes) ? st.suffixes : splitPatterns(st.suffixes);
    var prefs = effectivePrefixesForTarget(st, rawPrefs, sufs);
    if (!prefs.length && !sufs.length) return false;

    var pOk = false;
    for (var pi = 0; pi < prefs.length; pi++) {
      if (patternMatchesAddrPart(prefs[pi], addr, false, ic)) { pOk = true; break; }
    }
    var sOk = false;
    for (var si = 0; si < sufs.length; si++) {
      if (patternMatchesAddrPart(sufs[si], addr, true, ic)) { sOk = true; break; }
    }

    if (prefs.length && sufs.length) {
      if (st.match === "or") return pOk || sOk;
      if (!(pOk && sOk)) return false;
    } else if (prefs.length) {
      if (!pOk) return false;
    } else {
      if (!sOk) return false;
    }

    // Check colon-delimited excludes ("PREFIX:SUFFIX") matching opencl/src/pattern.c
    if (Array.isArray(st.excludes) && st.excludes.length) {
      for (var ei = 0; ei < st.excludes.length; ei++) {
        var rawEx = String(st.excludes[ei] || "");
        var sep = rawEx.indexOf(":");
        if (sep < 0) continue;
        var exPre = rawEx.slice(0, sep).trim();
        var exSuf = rawEx.slice(sep + 1).trim();
        if (exPre && exSuf &&
            patternMatchesAddrPart(exPre, addr, false, ic) &&
            patternMatchesAddrPart(exSuf, addr, true, ic)) {
          return false;
        }
      }
    }
    return true;
  }

  function matchTargetsListForForms(list, hitTargets, uq, eq) {
    if (!list || !list.length) return null;
    var uqHit = false;
    var eqHit = false;
    var testedLabeled = false;
    if (hitTargets.length) {
      for (var i = 0; i < list.length; i++) {
        var st = list[i];
        if (!st) continue;
        var stLbl = st.label || autoLabelForTarget(st, i);
        if (hitTargets.indexOf(st.label) < 0 && hitTargets.indexOf(stLbl) < 0) continue;
        testedLabeled = true;
        if (targetSpecMatchesAddr(st, uq)) uqHit = true;
        if (targetSpecMatchesAddr(st, eq)) eqHit = true;
      }
    }
    if (!testedLabeled || (!uqHit && !eqHit)) {
      for (var j = 0; j < list.length; j++) {
        if (targetSpecMatchesAddr(list[j], uq)) uqHit = true;
        if (targetSpecMatchesAddr(list[j], eq)) eqHit = true;
      }
    }
    if (eqHit && !uqHit) return { form: "eq", addr: eq };
    if (uqHit && !eqHit) return { form: "uq", addr: uq };
    if (uqHit && eqHit) return { form: "uq", addr: uq };
    return null;
  }

  function resolveHitMatchedAddress(h, ctx) {
    var uq = (h && h.uq) || "";
    var eq = (h && h.eq) || "";
    if (uq && !eq) return { form: "uq", addr: uq };
    if (eq && !uq) return { form: "eq", addr: eq };
    if (!uq && !eq) return { form: "uq", addr: "" };

    // 1. Authoritative matched form from hit-*.txt (UQ / EQ / 0Q / kQ / UQ+EQ / 0Q+kQ)
    var mf = String((h && h.matched_form) || "").trim().toLowerCase();
    if (mf === "eq" || mf === "kq") return { form: "eq", addr: eq };
    if (mf === "uq" || mf === "0q" || mf === "uq+eq" || mf === "0q+kq") return { form: "uq", addr: uq };

    // 2. Explicit single-form job setting (empty form for legacy/CLI jobs falls through to pattern check)
    var formLow = String((ctx && ctx.form) || "").trim().toLowerCase();
    if (formLow === "eq") return { form: "eq", addr: eq };
    if (formLow === "uq") return { form: "uq", addr: uq };

    var hitTargets = (h && h.targets && h.targets.length) ? h.targets : [];

    // 3. Test active C target specs first (avoids muted variants in all_patterns / Each mode)
    var rawRes = matchTargetsListForForms(ctx && ctx.rawTargets, hitTargets, uq, eq);
    if (rawRes) return rawRes;

    // 4. Fall back to UI display target specs
    var uiRes = matchTargetsListForForms(ctx && ctx.specTargets, hitTargets, uq, eq);
    if (uiRes) return uiRes;

    // 5. Fallback for legacy/CLI jobs without specTargets: test reported target labels directly
    if (hitTargets.length) {
      for (var pass = 0; pass < 2; pass++) {
        var ci = (pass === 1);
        var aU = ci ? uq.toLowerCase() : uq;
        var aE = ci ? eq.toLowerCase() : eq;
        var mU = false;
        var mE = false;
        for (var t = 0; t < hitTargets.length; t++) {
          var tok = String(hitTargets[t] || "").trim();
          if (!tok) continue;
          var needle = ci ? tok.toLowerCase() : tok;
          if (aU.slice(-needle.length) === needle || aU.slice(2, 2 + needle.length) === needle) mU = true;
          if (aE.slice(-needle.length) === needle || aE.slice(2, 2 + needle.length) === needle) mE = true;
        }
        if (mE && !mU) return { form: "eq", addr: eq };
        if (mU && !mE) return { form: "uq", addr: uq };
      }
    }

    return { form: "uq", addr: uq };
  }

  function buildHitCard(h, ctx) {
    var extVerified = !!(h.verified && ctx.verify === true);
    var wrap = el("div", "hit-item-wrap");
    if (!extVerified) {
      wrap.appendChild(makeBannerEl("error", tr("unverified_banner")));
    }

    var matched = resolveHitMatchedAddress(h, ctx);
    var primaryAddr = matched.addr;

    var row = el("div", "capsule-row compact" + (extVerified ? "" : " hit-unverified"));

    var main = el("div", "row-main");
    if (primaryAddr) {
      var addrLine = el("div", "hit-addr-line");
      if (extVerified) {
        var vDot = el("span", "hit-verified-dot");
        vDot.setAttribute("role", "img");
        vDot.title = tr("badge_verified");
        vDot.setAttribute("aria-label", tr("badge_verified"));
        addrLine.appendChild(vDot);
      }
      addrLine.appendChild(makeShortAddrButton(primaryAddr));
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
    if (ctx.checkpoint && h.index !== undefined && h.index !== "") {
      var revBtn = el("button", "icon-btn sm");
      revBtn.type = "button";
      revBtn.title = tr("btn_reveal");
      revBtn.setAttribute("aria-label", tr("btn_reveal"));
      revBtn.appendChild(svgIcon("ic-key", "ic ic-sm"));
      revBtn.addEventListener("click", function () { openRevealModal(ctx.checkpoint, h.index, matched.form); });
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
    // Activate is hidden outside tg-wallet (and requires verified hit) — Variant 1 soft coral pill
    if (extVerified && ctx.mode === "tg-wallet" && ctx.checkpoint && h.index !== undefined && h.index !== "") {
      var actBtn = el("button", "act-pill-btn");
      actBtn.type = "button";
      actBtn.title = tr("btn_activate");
      actBtn.appendChild(svgIcon("ic-bolt", "ic ic-xs"));
      actBtn.appendChild(el("span", "", tr("btn_activate")));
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
    selectedLiveTargetIdx = -1;
    inspectorState.live = { query: "", page: 1 };
    lastLiveTargetsSig = "";
    lastLiveVariantsSig = "";
    lastLiveHitsSig = "";
    lastRunConfigSig = "";
    lastSyncedPriorityRun = "";
    pendingReloadSeq = 0;
    if ($("liveParamsDrawer")) $("liveParamsDrawer").classList.add("hidden");
    if ($("btnLiveParamsToggle")) {
      $("btnLiveParamsToggle").classList.remove("is-open");
      $("btnLiveParamsToggle").setAttribute("aria-expanded", "false");
    }
    if ($("liveReloadBanner")) {
      setBannerState($("liveReloadBanner"), "", "");
    }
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

  function syncPowerToggleDisabled() {
    var btn = $("btnPowerToggle");
    if (!btn) return;
    var st = currentView && currentView.status ? currentView.status : null;
    var isActive = !!(currentView && currentView.active);
    var isReadOnly = isActive && !!(currentView && currentView.read_only);
    var rawState = (currentView && currentView.overlay_state) || (st && st.state) || (currentView && currentView.phase) || "idle";
    var isStopping = rawState === "stopping";
    var hasPat = hasActiveSearchPattern();
    btn.disabled = powerToggleBusy || isReadOnly || isStopping || (!isActive && !hasPat);
  }

  function updateOrbSummary() {
    var st = currentView && currentView.status ? currentView.status : null;
    var isActive = !!(currentView && currentView.active);
    var rawState = (currentView && currentView.overlay_state) || (st && st.state) || (currentView && currentView.phase) || "idle";
    var hasPat = hasActiveSearchPattern();
    var state = rawState;
    if (!isActive && idleStatusCleared) {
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
      var activeSubSig = "A|" + (multiDevLabel || "") + "|" + mode + "|" + form;
      if (subEl && activeSubSig !== lastOrbSubSig) {
        lastOrbSubSig = activeSubSig;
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
      var rateTxt = estRate > 0 ? ("~" + formatCompactRate(estRate)) : "";
      var idleSubSig = "I|" + rateTxt;
      if (subEl && idleSubSig !== lastOrbSubSig) {
        lastOrbSubSig = idleSubSig;
        clearEl(subEl);
        if (rateTxt) {
          appendMetaSpans(subEl, [rateTxt]);
        }
      }
    }
    syncPowerToggleDisabled();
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

  function addDecStr(aStr, bStr) {
    var a = normalizeTargetCountStr(aStr) || "0";
    var b = normalizeTargetCountStr(bStr) || "0";
    var ab = parseUintBig(a);
    var bb = parseUintBig(b);
    if (typeof BigInt !== "undefined" && typeof ab === "bigint" && typeof bb === "bigint") {
      return (ab + bb).toString();
    }
    return String(Math.floor((Number(a) || 0) + (Number(b) || 0)));
  }

  function mulDecStrInt(aStr, mult) {
    var a = normalizeTargetCountStr(aStr);
    if (!a || !(mult > 0)) return "";
    var ab = parseUintBig(a);
    if (typeof BigInt !== "undefined" && typeof ab === "bigint") {
      return (ab * BigInt(Math.floor(mult))).toString();
    }
    return String(Math.floor((Number(a) || 0) * Math.floor(mult)));
  }

  function formatCountPair(hits, countStr) {
    var hStr = formatIntString(String(Math.max(0, Math.floor(Number(hits) || 0))));
    var cNorm = normalizeTargetCountStr(countStr);
    return cNorm ? (hStr + "/" + formatIntString(cNorm)) : hStr;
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

  function buildLiveTargetGroups(v, st, fallbackHits) {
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

    var hitsList = (st && st.recent_hits && st.recent_hits.length)
      ? st.recent_hits
      : (Array.isArray(fallbackHits) ? fallbackHits : []);
    for (var k = 0; k < groups.length; k++) {
      var g = groups[k];
      var exp = g.spec ? expandTargetVariants(g.spec) : null;
      var totalHits = 0;
      var totalCountStr = "0";
      var anyUnlimited = false;
      var allDone = g.children.length > 0;
      var variantProgress = {};
      var activeVariantKeys = null;
      var icGroup = !!(g.spec && g.spec.ignore_case);

      if (g.children.length > 1 || (g.childSpecs.length > 1)) {
        activeVariantKeys = {};
        var childLimit = Math.max(g.children.length, g.childSpecs.length);
        allDone = childLimit > 0;
        for (var c = 0; c < childLimit; c++) {
          var ch = g.children[c] || null;
          var csp = g.childSpecs[c] || null;
          var chHits = ch ? Math.max(0, Math.floor(Number(ch.hits) || 0)) : 0;
          var chCountStr = ch ? normalizeTargetCountStr(ch.count) : (csp && csp.unlimited ? "" : normalizeTargetCountStr((csp && csp.count > 0) ? csp.count : 1));
          var chCount = parseTargetCount(chCountStr);
          if (!ch && csp && hitsList.length) {
            var cspExp = expandTargetVariants(csp);
            if (cspExp && cspExp.ok && !cspExp.overflow) {
              for (var fhi = 0; fhi < hitsList.length; fhi++) {
                var fh = hitsList[fhi];
                for (var fvi = 0; fvi < cspExp.variants.length; fvi++) {
                  if ((formVal !== "eq" && variantMatchesAddr(cspExp.variants[fvi], fh.uq, icGroup)) ||
                      (formVal !== "uq" && variantMatchesAddr(cspExp.variants[fvi], fh.eq, icGroup))) {
                    chHits++;
                    break;
                  }
                }
              }
            }
          }
          var chDone = !!(ch ? ch.done : (chCountStr && decStringGte(String(chHits), chCountStr)));
          totalHits += chHits;
          if (!chCountStr) anyUnlimited = true;
          else totalCountStr = addDecStr(totalCountStr, chCountStr);
          if (!chDone) allDone = false;
          if (csp) {
            var cPref = (csp.prefixes && csp.prefixes[0]) || "";
            var cSuf = (csp.suffixes && csp.suffixes[0]) || "";
            var cKind = (cPref && cSuf) ? "both" : (cPref ? "prefix" : "suffix");
            var vpKey = variantKey(cKind, cPref, cSuf, icGroup);
            activeVariantKeys[vpKey] = true;
            if (ch || csp) {
              variantProgress[vpKey] = {
                hits: chHits,
                count: chCount,
                countStr: chCountStr,
                done: chDone
              };
            }
          }
        }
        g.hits = totalHits;
        g.countStr = anyUnlimited ? "" : (totalCountStr !== "0" ? totalCountStr : "");
        g.done = allDone && (g.children.length === 0 || g.children.length >= g.childSpecs.length);
      } else if (g.children.length === 1) {
        var single = g.children[0];
        var sHits = Math.max(0, Math.floor(Number(single.hits) || 0));
        var sCountStr = normalizeTargetCountStr(single.count);
        var sCount = parseTargetCount(sCountStr);
        var isAllPat = !!(g.spec && g.spec.all_patterns);
        var varCount = (exp && exp.ok && !exp.overflow && exp.variants.length > 1) ? exp.variants.length : 1;
        if (isAllPat && varCount > 1 && sCountStr) {
          g.countStr = mulDecStrInt(sCountStr, varCount);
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
              done: !!(single.done || (sCountStr && decStringGte(String(matched), sCountStr)))
            };
          }
        }
      } else {
        var dHits = 0;
        var dBaseCountStr = (g.spec && !g.spec.unlimited) ? normalizeTargetCountStr(g.spec.count > 0 ? g.spec.count : 1) : "";
        var dIsAllPat = !!(g.spec && g.spec.all_patterns);
        var dExclSet = g.spec ? buildExcludedKeySet(g.spec) : null;
        var dVarCount = (exp && exp.ok && !exp.overflow && exp.variants.length > 1) ? exp.variants.length : 1;
        var dCountStr = (dIsAllPat && dVarCount > 1 && dBaseCountStr) ? mulDecStrInt(dBaseCountStr, dVarCount) : dBaseCountStr;
        var dAllDone = dIsAllPat && dVarCount > 1 && !!dBaseCountStr;
        if (exp && exp.ok && !exp.overflow) {
          if (dIsAllPat) {
            var dBaseNum = parseTargetCount(dBaseCountStr);
            for (var dvi0 = 0; dvi0 < exp.variants.length; dvi0++) {
              var dvv = exp.variants[dvi0];
              if (dExclSet && dExclSet[dvv.key]) continue;
              var dMatched = 0;
              for (var dhi0 = 0; dhi0 < hitsList.length; dhi0++) {
                var dh0 = hitsList[dhi0];
                if ((formVal !== "eq" && variantMatchesAddr(dvv, dh0.uq, icGroup)) ||
                    (formVal !== "uq" && variantMatchesAddr(dvv, dh0.eq, icGroup))) {
                  dMatched++;
                }
              }
              var dvDone = !!(dBaseCountStr && decStringGte(String(dMatched), dBaseCountStr));
              if (!dvDone) dAllDone = false;
              dHits += dMatched;
              variantProgress[dvv.key] = {
                hits: dMatched,
                count: dBaseNum || 1,
                countStr: dBaseCountStr || "1",
                done: dvDone
              };
            }
          } else if (hitsList.length) {
            for (var dhi = 0; dhi < hitsList.length; dhi++) {
              var dh = hitsList[dhi];
              for (var dvi = 0; dvi < exp.variants.length; dvi++) {
                if (dExclSet && dExclSet[exp.variants[dvi].key]) continue;
                if ((formVal !== "eq" && variantMatchesAddr(exp.variants[dvi], dh.uq, icGroup)) ||
                    (formVal !== "uq" && variantMatchesAddr(exp.variants[dvi], dh.eq, icGroup))) {
                  dHits++;
                  break;
                }
              }
            }
          }
        }
        g.hits = dHits;
        g.countStr = dCountStr;
        g.done = dIsAllPat && dVarCount > 1
          ? dAllDone
          : !!(dCountStr && decStringGte(String(dHits), dCountStr));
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
    if (countLen === 1) selectedLiveTargetIdx = 0;
    else if (selectedLiveTargetIdx >= countLen) selectedLiveTargetIdx = -1;
    var formVal = (v && v.spec && v.spec.form) || (st && st.form) || "uq";

    var totalHitsAll = 0;
    var totalCountAllStr = "0";
    var allUnlimited = false;
    var runSig = (v && (v.launch_id || v.run || v.job_id)) || "";
    var structParts = [runSig, currentLang, formVal, String(selectedLiveTargetIdx), String(!!(st && st.targets_truncated))];
    for (var si = 0; si < countLen; si++) {
      var gg = groups[si];
      totalHitsAll += (gg.hits || 0);
      var tcStr = normalizeTargetCountStr(gg.countStr);
      if (tcStr) totalCountAllStr = addDecStr(totalCountAllStr, tcStr);
      else allUnlimited = true;
      var patSig = gg.spec ? ((gg.spec.prefixes || []).join(",") + "/" + (gg.spec.suffixes || []).join(",")) : "";
      structParts.push(gg.label + ":" + patSig + ":" + String(gg.hits || 0) + ":" + gg.countStr + ":" + String(!!gg.done));
    }
    var targetsSig = structParts.join("|");

    if (targetsSig !== lastLiveTargetsSig) {
      lastLiveTargetsSig = targetsSig;
      clearEl(box);

      function selectLiveChip(nextIdx) {
        if (selectedLiveTargetIdx === nextIdx) return;
        selectedLiveTargetIdx = nextIdx;
        inspectorState.live.query = "";
        inspectorState.live.page = 1;
        lastLiveTargetsSig = "";
        lastLiveVariantsSig = "";
        lastLiveHitsSig = "";
        renderDashTargetsAndLiveVariants(v, st);
        renderDashHits(v, st);
      }

      if (countLen > 1) {
        var allChip = el("button", "live-target-chip" + (selectedLiveTargetIdx === -1 ? " active" : ""));
        allChip.type = "button";
        allChip.setAttribute("aria-pressed", String(selectedLiveTargetIdx === -1));
        allChip.appendChild(el("span", "chip-lbl", tr("targets_all_chip")));
        var allCntStr = allUnlimited ? formatCountPair(totalHitsAll, "") : formatCountPair(totalHitsAll, totalCountAllStr);
        allChip.appendChild(el("span", "chip-cnt tabular", allCntStr));
        allChip.addEventListener("click", function () { selectLiveChip(-1); });
        box.appendChild(allChip);
      }

      for (var i = 0; i < countLen; i++) {
        (function (idx) {
          var g = groups[idx];
          var isSel = idx === selectedLiveTargetIdx;
          var chip = el("button", "live-target-chip" + (isSel ? " active" : "") + (g.done ? " is-done" : ""));
          chip.type = "button";
          chip.setAttribute("aria-pressed", String(isSel));
          if (g.done || (g.hits || 0) > 0) {
            chip.appendChild(el("span", "hit-verified-dot"));
          }
          chip.appendChild(el("span", "chip-lbl", g.label));
          var cStr = formatCountPair(g.hits || 0, g.countStr);
          chip.appendChild(el("span", "chip-cnt tabular", cStr));
          chip.addEventListener("click", function () { selectLiveChip(idx); });
          box.appendChild(chip);
        })(i);
      }

      if (st && st.targets_truncated) {
        box.appendChild(el("div", "inst-pos-row", tr("targets_truncated_note")));
      }
    }

    // Rebuild live variants inspector ONLY when selected target(s)/spec/progress/form/lang changes
    if (varHost) {
      var liveRate = (st && st.rate > 0) ? st.rate : 0;
      if (selectedLiveTargetIdx === -1 && countLen > 1) {
        var multiItems = [];
        var mSigParts = [currentLang, formVal, "ALL"];
        for (var mi = 0; mi < countLen; mi++) {
          var mg = groups[mi];
          if (!mg || !mg.spec) continue;
          multiItems.push({
            label: mg.label,
            target: mg.spec,
            expected: mg.expected || 0,
            variantProgress: mg.variantProgress || null,
            activeVariantKeys: mg.activeVariantKeys || null
          });
          mSigParts.push(mg.label + ":" + Math.round(mg.expected || 0) + ":" + JSON.stringify(mg.variantProgress || {}) + ":" + JSON.stringify(mg.spec));
        }
        var mSig = mSigParts.join("|");
        if (mSig !== lastLiveVariantsSig) {
          lastLiveVariantsSig = mSig;
          if (multiItems.length) {
            renderVariantsInspector(varHost, {
              scope: "live",
              targets: multiItems,
              editable: false,
              form: formVal,
              rate: liveRate
            });
          } else {
            clearEl(varHost);
            varHost.appendChild(makeEmptyState("empty_targets_title", "empty_targets_sub"));
          }
        } else if (liveRate > 0) {
          updateLiveInspectorTimes(varHost, liveRate);
        }
      } else {
        var activeG = groups[Math.max(0, selectedLiveTargetIdx)] || null;
        var activeSpecT = activeG ? activeG.spec : null;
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
          updateLiveInspectorTimes(varHost, liveRate);
        }
      }
    }
  }

  function updateLiveInspectorTimes(varHost, liveRate) {
    var liveEsts = varHost.querySelectorAll("[data-variant-est-key]");
    for (var le = 0; le < liveEsts.length; le++) {
      var lnode = liveEsts[le];
      var lexp = parseFloat(lnode.getAttribute("data-variant-expected") || "0");
      if (!(lexp > 0)) continue;
      fillVariantEstNode(lnode, lexp, liveRate);
    }
    var liveSumNode = varHost.querySelector("[data-live-summary-expected]");
    if (liveSumNode) {
      var sumExp = parseFloat(liveSumNode.getAttribute("data-live-summary-expected") || "0");
      if (sumExp > 0) fillReadOnlyInspectorSummary(liveSumNode, sumExp, liveRate);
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
    var filterLabel = "";
    var filterChildren = null;
    if (selectedLiveTargetIdx >= 0) {
      var liveGroups = buildLiveTargetGroups(v, st);
      if (liveGroups[selectedLiveTargetIdx]) {
        filterLabel = liveGroups[selectedLiveTargetIdx].label || "";
        filterChildren = {};
        if (filterLabel) filterChildren[filterLabel] = true;
        var chs = liveGroups[selectedLiveTargetIdx].children || [];
        for (var ci = 0; ci < chs.length; ci++) {
          if (chs[ci] && chs[ci].label) filterChildren[chs[ci].label] = true;
          if (chs[ci] && chs[ci].id) filterChildren[chs[ci].id] = true;
        }
      }
    }

    var ctx = {
      checkpoint: (st && st.checkpoint) || "",
      jobDir: (st && st.job_dir) || (v && v.job_dir) || "",
      form: (v && v.spec && v.spec.form) || (st && st.form) || "",
      mode: (st && st.mode) || (v && v.spec && v.spec.mode) || "",
      net: (st && st.net) || (v && v.spec && v.spec.net) || "",
      verify: !!(st && st.verify === true),
      rawTargets: (v && v.spec && v.spec.targets && v.spec.targets.length) ? v.spec.targets : null,
      specTargets: getDisplaySpecTargets(v && v.spec)
    };
    var hitsSig = currentLang + "|" + String(selectedLiveTargetIdx) + "|" + filterLabel + "|" + ctx.form + "|" + ctx.mode + "|" + ctx.net + "|" + String(ctx.verify) + "|" + ctx.checkpoint + "|" + JSON.stringify(hits);
    if (hitsSig === lastLiveHitsSig) return;
    lastLiveHitsSig = hitsSig;

    var shownHits = [];
    for (var hi = 0; hi < hits.length; hi++) {
      var hit = hits[hi];
      if (!filterChildren) {
        shownHits.push(hit);
      } else {
        var hts = (hit && hit.targets) || [];
        var matchedChip = false;
        for (var ti = 0; ti < hts.length; ti++) {
          if (filterChildren[hts[ti]]) { matchedChip = true; break; }
        }
        if (matchedChip) shownHits.push(hit);
      }
    }

    clearEl(box);
    if (!shownHits.length) {
      box.appendChild(makeEmptyState("empty_hits_title", "empty_hits_sub"));
      return;
    }
    for (var i = 0; i < shownHits.length; i++) {
      box.appendChild(buildHitCard(shownHits[i], ctx));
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
    var bodyEl = $("runningConfigBody");
    if (!bodyEl) return;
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

  /* ==================== LIVE TARGETS HOT-RELOAD MODAL (#14) ==================== */
  function closeLiveTargetsModal() {
    liveTargetsBusy = false;
    liveTargetsDraft = [];
    clearEl($("liveTargetsEditorList"));
    if ($("liveTargetsModalBanner")) {
      setBannerState($("liveTargetsModalBanner"), "", "");
    }
    closeModal("liveTargetsModal");
  }

  function renderLiveTargetsEditor() {
    var list = $("liveTargetsEditorList");
    if (!list) return;
    clearEl(list);
    for (var i = 0; i < liveTargetsDraft.length; i++) {
      (function (idx) {
        var dt = liveTargetsDraft[idx];
        var card = el("div", "live-target-edit-card");

        var topRow = el("div", "row-between");
        var lblInp = el("input", "input");
        lblInp.type = "text";
        lblInp.maxLength = 63;
        lblInp.value = dt.label || "";
        lblInp.placeholder = autoLabelForTarget(dt, idx);
        lblInp.setAttribute("aria-label", tr("target_label"));
        lblInp.addEventListener("input", function () { dt.label = lblInp.value; });
        topRow.appendChild(lblInp);

        if (liveTargetsDraft.length > 1) {
          var rmBtn = el("button", "icon-btn xs danger");
          rmBtn.type = "button";
          rmBtn.title = tr("btn_remove_target");
          rmBtn.setAttribute("aria-label", tr("btn_remove_target"));
          rmBtn.appendChild(svgIcon("ic-trash", "ic ic-xs"));
          rmBtn.addEventListener("click", function () {
            liveTargetsDraft.splice(idx, 1);
            renderLiveTargetsEditor();
          });
          topRow.appendChild(rmBtn);
        }
        card.appendChild(topRow);

        var grid = el("div", "live-target-edit-grid");
        var pInp = el("input", "input mono");
        pInp.type = "text";
        pInp.value = dt.prefixes || "";
        pInp.placeholder = tr("target_prefixes");
        pInp.setAttribute("aria-label", tr("target_prefixes"));
        var sInp = el("input", "input mono");
        sInp.type = "text";
        sInp.value = dt.suffixes || "";
        sInp.placeholder = tr("target_suffixes");
        sInp.setAttribute("aria-label", tr("target_suffixes"));
        grid.appendChild(pInp);
        grid.appendChild(sInp);
        card.appendChild(grid);

        var foot = el("div", "live-target-edit-foot");
        var cntWrap = el("div", "target-ctrl-item");
        cntWrap.appendChild(el("span", "row-sub", tr("target_count")));
        var cntSt = makeStepper(dt.count || 1, 1, 10000, 1, "target_count", function (n) { dt.count = n; });
        cntSt.classList.add("compact");
        cntWrap.appendChild(cntSt);
        foot.appendChild(cntWrap);

        var icWrap = el("div", "target-ctrl-item");
        icWrap.appendChild(el("span", "row-sub", tr("target_ignore_case")));
        icWrap.appendChild(makeSwitch(!!dt.ignore_case, "target_ignore_case", function (on) { dt.ignore_case = !!on; }));
        foot.appendChild(icWrap);

        var mSeg = el("div", "seg-control");
        var andLbl = tr("match_and");
        var orLbl = tr("match_or");
        var isAnd = (dt.match || "and") === "and";
        var bAnd = el("button", "seg-opt" + (isAnd ? " active" : ""), andLbl);
        bAnd.type = "button";
        bAnd.setAttribute("data-label", andLbl);
        bAnd.setAttribute("aria-pressed", String(isAnd));
        var bOr = el("button", "seg-opt" + (!isAnd ? " active" : ""), orLbl);
        bOr.type = "button";
        bOr.setAttribute("data-label", orLbl);
        bOr.setAttribute("aria-pressed", String(!isAnd));

        function normPatCsv(s) {
          return splitPatterns(s).join(",");
        }

        function draftKeepsExcludes(d) {
          return !d.all_patterns &&
            splitPatterns(d.prefixes).length > 0 && splitPatterns(d.suffixes).length > 0 &&
            (d.match || "and") === "and" &&
            Array.isArray(d.excludes) && d.excludes.length > 0 &&
            normPatCsv(d.prefixes) === normPatCsv(d.origPrefixes) &&
            normPatCsv(d.suffixes) === normPatCsv(d.origSuffixes) &&
            (d.match || "and") === d.origMatch &&
            !!d.ignore_case === !!d.origIgnoreCase;
        }

        var exclTag = el("span", "tag hidden");
        function syncMatchState() {
          var bothFilled = splitPatterns(dt.prefixes).length > 0 && splitPatterns(dt.suffixes).length > 0;
          bAnd.disabled = !bothFilled;
          bOr.disabled = !bothFilled;
          mSeg.classList.toggle("disabled-seg", !bothFilled);
          if (draftKeepsExcludes(dt)) {
            exclTag.textContent = tr("live_targets_excluded_badge", { n: dt.excludes.length });
            exclTag.classList.remove("hidden");
          } else {
            exclTag.classList.add("hidden");
          }
        }
        syncMatchState();

        var icSw = icWrap.querySelector("input[type='checkbox']");
        if (icSw) {
          icSw.addEventListener("change", syncMatchState);
        }

        pInp.addEventListener("input", function () {
          dt.prefixes = pInp.value;
          lblInp.placeholder = autoLabelForTarget(dt, idx);
          syncMatchState();
        });
        sInp.addEventListener("input", function () {
          dt.suffixes = sInp.value;
          lblInp.placeholder = autoLabelForTarget(dt, idx);
          syncMatchState();
        });
        bAnd.addEventListener("click", function () {
          dt.match = "and";
          bAnd.classList.add("active"); bOr.classList.remove("active");
          bAnd.setAttribute("aria-pressed", "true"); bOr.setAttribute("aria-pressed", "false");
          syncMatchState();
        });
        bOr.addEventListener("click", function () {
          dt.match = "or";
          bOr.classList.add("active"); bAnd.classList.remove("active");
          bOr.setAttribute("aria-pressed", "true"); bAnd.setAttribute("aria-pressed", "false");
          syncMatchState();
        });
        mSeg.appendChild(bAnd);
        mSeg.appendChild(bOr);
        foot.appendChild(mSeg);
        foot.appendChild(exclTag);

        card.appendChild(foot);
        list.appendChild(card);
      })(i);
    }
  }

  function reconstructVariantOverrides(uiTarget, uiIdx, specTargets, totalUiTargets) {
    var vOv = {};
    if (!uiTarget) return vOv;
    var ic = !!uiTarget.ignore_case;
    if (Array.isArray(uiTarget.excludes) && uiTarget.excludes.length) {
      var expandedEx = expandExcludePairKeys(uiTarget.excludes, ic);
      var exKeys = Object.keys(expandedEx);
      for (var ei = 0; ei < exKeys.length; ei++) {
        vOv[exKeys[ei]] = { muted: true, count: 0 };
      }
    }
    if (uiTarget.all_patterns && Array.isArray(specTargets) && specTargets.length) {
      var children = [];
      for (var ci = 0; ci < specTargets.length; ci++) {
        var csp = specTargets[ci];
        if (typeof csp.group === "number") {
          if (csp.group === uiIdx) children.push(csp);
        } else if (totalUiTargets === 1) {
          children.push(csp);
        }
      }
      if (children.length > 0) {
        var allLiteralChildren = true;
        var childByKey = {};
        for (var j = 0; j < children.length; j++) {
          var c = children[j];
          if (c === uiTarget || c.all_patterns) { allLiteralChildren = false; break; }
          var cPrefs = Array.isArray(c.prefixes) ? c.prefixes : [];
          var cSufs = Array.isArray(c.suffixes) ? c.suffixes : [];
          if (cPrefs.length > 1 || cSufs.length > 1) { allLiteralChildren = false; break; }
          var cp = cPrefs[0] || "";
          var cs = cSufs[0] || "";
          if (cp.indexOf("[") >= 0 || cs.indexOf("[") >= 0) { allLiteralChildren = false; break; }
          var ck = (cp && cs) ? "both" : (cp ? "prefix" : "suffix");
          var k = variantKey(ck, cp, cs, ic);
          childByKey[k] = (c.count && c.count > 0) ? c.count : 1;
        }
        if (allLiteralChildren) {
          var exp = expandTargetVariants(uiTarget);
          if (exp.ok && !exp.overflow && exp.variants.length > 1) {
            var baseCnt = (uiTarget.count && uiTarget.count > 0) ? uiTarget.count : 1;
            for (var vi = 0; vi < exp.variants.length; vi++) {
              var v = exp.variants[vi];
              if (!Object.prototype.hasOwnProperty.call(childByKey, v.key)) {
                vOv[v.key] = { muted: true, count: 0 };
              } else if (childByKey[v.key] !== baseCnt) {
                vOv[v.key] = { muted: false, count: childByKey[v.key] };
              }
            }
          }
        }
      }
    }
    return vOv;
  }

  function openLiveTargetsModal() {
    if (!(currentView && currentView.active && !currentView.read_only)) return;
    var spec = currentView.spec || null;
    var src = getDisplaySpecTargets(spec);
    var rawSpecTargets = (spec && Array.isArray(spec.targets)) ? spec.targets : [];
    liveTargetsDraft = [];
    if (src && src.length) {
      for (var i = 0; i < src.length; i++) {
        var st = src[i];
        var cnt = (st.count && st.count > 0) ? st.count : 1;
        liveTargetsDraft.push({
          label: st.label || "",
          prefixes: (st.prefixes || []).join(", "),
          suffixes: (st.suffixes || []).join(", "),
          origPrefixes: (st.prefixes || []).join(", "),
          origSuffixes: (st.suffixes || []).join(", "),
          origMatch: st.match || "and",
          origIgnoreCase: !!st.ignore_case,
          origAllPatterns: !!st.all_patterns,
          origCount: cnt,
          excludes: Array.isArray(st.excludes) ? st.excludes.slice() : [],
          variantOverrides: reconstructVariantOverrides(st, i, rawSpecTargets, src.length),
          count: cnt,
          match: st.match || "and",
          ignore_case: !!st.ignore_case,
          all_patterns: !!st.all_patterns
        });
      }
    } else {
      liveTargetsDraft.push({ label: "", prefixes: "", suffixes: "", count: 1, match: "and", ignore_case: false, all_patterns: false, variantOverrides: {} });
    }
    if ($("liveTargetsModalBanner")) {
      setBannerState($("liveTargetsModalBanner"), "", "");
    }
    if ($("btnApplyLiveTargets")) $("btnApplyLiveTargets").disabled = false;
    renderLiveTargetsEditor();
    openModal("liveTargetsModal");
  }

  async function applyLiveTargets() {
    if (liveTargetsBusy || !(currentView && currentView.active && !currentView.read_only)) return;
    var banner = $("liveTargetsModalBanner");
    var outTargets = [];
    var outUITargets = [];
    var used = {};
    for (var i = 0; i < liveTargetsDraft.length; i++) {
      var d = liveTargetsDraft[i];
      var rawPrefsL = splitPatterns(d.prefixes);
      var sufs = splitPatterns(d.suffixes);
      if (!rawPrefsL.length && !sufs.length) continue;
      var prefs = effectivePrefixesForTarget(d, rawPrefsL, sufs);

      var exp = expandTargetVariants(d);
      if (!exp.ok) {
        if (banner) {
          var ek = exp.reason === "too_long" ? "variants_too_long_error" : "variants_syntax_error";
          setBannerState(banner, "error", tr(ek, { max: MAX_PATTERN_LEN }));
        }
        return;
      }

      var baseLbl = autoLabelForTarget(d, i);
      var baseCnt = (d.count && d.count > 0) ? d.count : 1;
      var effAll = !!d.all_patterns && !exp.overflow && exp.variants.length > 1 && exp.variants.length <= MAX_PER_VARIANT_TARGETS;
      var sameBaseSpec = splitPatterns(d.prefixes).join(",") === splitPatterns(d.origPrefixes).join(",") &&
        splitPatterns(d.suffixes).join(",") === splitPatterns(d.origSuffixes).join(",") &&
        (d.match || "and") === d.origMatch && !!d.ignore_case === !!d.origIgnoreCase;
      var keepExcl = !effAll && prefs.length > 0 && sufs.length > 0 && (d.match || "and") === "and" &&
        Array.isArray(d.excludes) && d.excludes.length > 0 && sameBaseSpec;
      var keepPerVarOverrides = effAll && !!d.origAllPatterns && sameBaseSpec &&
        d.variantOverrides && typeof d.variantOverrides === "object";
      var uiIdx = outUITargets.length;
      var uiRec = {
        label: baseLbl,
        prefixes: prefs,
        suffixes: sufs,
        match: d.match || "and",
        count: baseCnt,
        ignore_case: !!d.ignore_case,
        all_patterns: effAll
      };
      if (keepExcl) uiRec.excludes = d.excludes.slice();
      outUITargets.push(uiRec);

      if (!effAll) {
        var lbl = baseLbl;
        if (used[lbl]) {
          var k = 2;
          while (used[lbl + "_" + k]) k++;
          lbl = lbl + "_" + k;
        }
        used[lbl] = true;
        var outRec = {
          label: lbl,
          prefixes: prefs,
          suffixes: sufs,
          match: d.match || "and",
          count: baseCnt,
          ignore_case: !!d.ignore_case,
          all_patterns: false,
          group: uiIdx
        };
        if (keepExcl) outRec.excludes = d.excludes.slice();
        outTargets.push(outRec);
      } else {
        var addedForGroup = 0;
        for (var vi = 0; vi < exp.variants.length; vi++) {
          var ev = exp.variants[vi];
          var ov = keepPerVarOverrides ? d.variantOverrides[ev.key] : null;
          if (ov && (ov.muted || ov.count === 0)) continue;
          var varCnt = (ov && ov.count != null && ov.count > 0 && baseCnt === d.origCount) ? ov.count : baseCnt;
          var elbl = makeVariantTargetLabel(ev, baseLbl, vi, used);
          outTargets.push({
            label: elbl,
            prefixes: ev.prefix ? [ev.prefix] : [],
            suffixes: ev.suffix ? [ev.suffix] : [],
            match: ev.kind === "both" ? "and" : "or",
            count: varCnt,
            ignore_case: !!d.ignore_case,
            all_patterns: false,
            group: uiIdx
          });
          addedForGroup++;
        }
        if (addedForGroup === 0) {
          outUITargets.pop();
        }
      }
    }
    if (!outTargets.length) {
      if (banner) {
        setBannerState(banner, "error", tr("live_targets_empty_err"));
      }
      return;
    }
    liveTargetsBusy = true;
    if ($("btnApplyLiveTargets")) $("btnApplyLiveTargets").disabled = true;
    var beforeStatusGen = statusGen;
    try {
      var res = await api("POST", "/api/v1/search/targets", {
        targets: outTargets,
        ui_targets: outUITargets
      });
      var nextSeq = (res && res.seq) ? (Number(res.seq) || 0) : 0;
      if (nextSeq > 0) pendingReloadSeq = nextSeq;
      var curSt = currentView && currentView.status ? currentView.status : null;
      var curGen = (curSt && typeof curSt.targets_gen === "number") ? curSt.targets_gen : 0;
      var curErr = (curSt && curSt.reload_error) ? String(curSt.reload_error) : "";
      if (pendingReloadSeq > 0 && curGen >= pendingReloadSeq && !curErr) {
        pendingReloadSeq = 0;
        showOk(tr("live_targets_applied_toast"));
      } else if (res && res.view && statusGen === beforeStatusGen) {
        renderView(res.view);
      } else if (currentView) {
        renderView(currentView);
      }
      closeLiveTargetsModal();
    } catch (e) {
      if (banner) {
        setBannerState(banner, "error", e.message || tr("live_targets_failed"));
      }
      showError(e.message || tr("live_targets_failed"));
    } finally {
      liveTargetsBusy = false;
      if ($("btnApplyLiveTargets")) $("btnApplyLiveTargets").disabled = false;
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
    syncPowerToggleDisabled();
    if ($("btnRunBench")) $("btnRunBench").disabled = isActive || isReadOnly;

    // Live GPU power visibility (hidden if CPU-only) + 2A dock divider
    var liveCpuOnly = isLiveCpuOnly(v, st);
    if ($("livePowerBlock")) $("livePowerBlock").classList.toggle("hidden", liveCpuOnly);
    if ($("liveDockDiv")) $("liveDockDiv").classList.toggle("hidden", liveCpuOnly);
    var liveDockBar = document.querySelector(".live-dock-bar");
    if (liveDockBar) liveDockBar.classList.toggle("is-cpu-only", liveCpuOnly);
    if ($("btnEditLiveTargets")) $("btnEditLiveTargets").disabled = !isActive || isReadOnly || isStopping;

    if (!isActive || isStopping) {
      if (livePowerTimer) { clearTimeout(livePowerTimer); livePowerTimer = null; }
      var ltModal = $("liveTargetsModal");
      if (ltModal && ltModal.classList.contains("is-open")) closeLiveTargetsModal();
    }
    var activeRunKey = (v && (v.launch_id || v.run)) || "";
    if ($("fPowerLive")) {
      $("fPowerLive").disabled = isReadOnly || isStopping;
      if (isActive && st && st.power >= 1 && st.power <= 100 && activeRunKey && !livePowerTimer) {
        var shouldSyncPower = (activeRunKey !== lastSyncedPowerRun) ||
          (!livePowerInFlight && st.power !== lastObservedStatusPower);
        if (shouldSyncPower) {
          lastSyncedPowerRun = activeRunKey;
          lastObservedStatusPower = st.power;
          $("fPowerLive").value = String(st.power);
          syncSliderFill($("fPowerLive"));
          $("livePowerVal").textContent = String(st.power) + "%";
          $("fPower").value = String(st.power);
          updateAdvancedSummary();
        }
      } else if (!isActive) {
        lastSyncedPowerRun = "";
        lastObservedStatusPower = 0;
      }
    }
    if ($("fPriorityLive")) {
      var prioBtns = document.querySelectorAll('[data-seg-for="fPriorityLive"] .seg-opt');
      for (var pb = 0; pb < prioBtns.length; pb++) prioBtns[pb].disabled = !isActive || isReadOnly || isStopping;
      var stPrio = (st && st.priority) || (v && v.spec && v.spec.priority) || "";
      if (isActive && stPrio && activeRunKey) {
        var shouldSyncPrio = (activeRunKey !== lastSyncedPriorityRun) ||
          isReadOnly ||
          (!livePriorityInFlight && stPrio !== lastObservedStatusPriority);
        if (shouldSyncPrio) {
          lastSyncedPriorityRun = activeRunKey;
          lastObservedStatusPriority = stPrio;
          $("fPriorityLive").value = stPrio;
          syncSegControls("fPriorityLive");
        }
      } else if (!isActive) {
        lastSyncedPriorityRun = "";
        lastObservedStatusPriority = "";
      }
    }
    // Live hot-reload status banner (#14): check in-flight pending retry BEFORE stale relErr
    var rBanner = $("liveReloadBanner");
    if (rBanner) {
      var relErr = (st && st.reload_error) ? String(st.reload_error) : "";
      var relGen = (st && typeof st.targets_gen === "number") ? st.targets_gen : 0;
      var relSeq = (st && typeof st.reload_seq === "number") ? st.reload_seq : 0;
      if (isActive && pendingReloadSeq > 0 && relGen >= pendingReloadSeq && !relErr) {
        pendingReloadSeq = 0;
        setBannerState(rBanner, "", "");
        showOk(tr("live_targets_applied_toast"));
      } else if (isActive && pendingReloadSeq > 0 && relSeq < pendingReloadSeq && relGen < pendingReloadSeq) {
        setBannerState(rBanner, "warn", tr("live_targets_syncing"));
      } else if (isActive && relErr) {
        setBannerState(rBanner, "error", tr("live_targets_reload_err", { err: relErr }));
        if (pendingReloadSeq && relSeq >= pendingReloadSeq) pendingReloadSeq = 0;
      } else {
        if (pendingReloadSeq > 0 && relGen >= pendingReloadSeq) pendingReloadSeq = 0;
        setBannerState(rBanner, "", "");
      }
    }
    if (wasViewActive !== isActive) {
      if (!isActive) {
        refreshBenchProfiles();
        if (activeTab === "logs") refreshLogs(selectedLogFile);
      }
      if (activeTab === "history") loadJobs();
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

        if (st.devices && st.devices.length > 1) {
          var rateUnit = tr("unit_per_sec_short");
          var devSigParts = [currentLang];
          for (var dsi = 0; dsi < st.devices.length; dsi++) {
            var sd0 = st.devices[dsi];
            devSigParts.push(String(sd0.index) + ":" + String(sd0.backend || "") + ":" + String(sd0.rate ? Math.round(sd0.rate) : 0));
          }
          var devSig = devSigParts.join("|");
          if (devSig !== lastDevStripSig) {
            lastDevStripSig = devSig;
            clearEl(devStrip);
            for (var di = 0; di < st.devices.length; di++) {
              var sd = st.devices[di];
              var chip = el("span", "mon-dev-chip");
              chip.appendChild(el("span", "", "#" + String(sd.index) + " " + formatBackendName(sd.backend || "")));
              chip.appendChild(el("strong", "", (sd.rate ? formatNumber(sd.rate) : "0") + rateUnit));
              devStrip.appendChild(chip);
            }
          }
          devStrip.classList.remove("hidden");
        } else {
          if (lastDevStripSig !== "") {
            lastDevStripSig = "";
            clearEl(devStrip);
          }
          devStrip.classList.add("hidden");
        }

        var idxStr = String(st.index || "0");
        var confStr = String(st.confirmed || "0");
        var phrStr = String(st.phrases || "0");
        if (idxStr !== phrStr || idxStr !== confStr) {
          var posSig = currentLang + "|" + idxStr + "|" + confStr;
          if (posSig !== lastPosRowSig) {
            lastPosRowSig = posSig;
            clearEl(posRow);
            appendMetaSpans(posRow, [
              tr("metric_position") + " #" + formatIntString(idxStr),
              idxStr !== confStr ? (tr("metric_confirmed_short") + " #" + formatIntString(confStr)) : null
            ]);
          }
          posRow.classList.remove("hidden");
        } else {
          if (lastPosRowSig !== "") {
            lastPosRowSig = "";
            clearEl(posRow);
          }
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
    var left = Math.max(14, Math.min(rect.left, window.innerWidth - popRect.width - 14));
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
    if (mergeBusy) return;
    var inputs = Object.keys(selectedMergePaths);
    if (inputs.length < 2) return;
    mergeBusy = true;
    if ($("btnConfirmMerge")) $("btnConfirmMerge").disabled = true;
    try {
      var res = await api("POST", "/api/v1/jobs/merge", { inputs: inputs });
      closeMergeModal();
      exitMergeMode({ skipRender: true });
      showOk(tr("job_merged_toast", { id: res.job_id || "" }));
      await loadJobs();
    } catch (e) {
      closeMergeModal();
      showError(e.message);
    } finally {
      mergeBusy = false;
      if ($("btnConfirmMerge")) $("btnConfirmMerge").disabled = false;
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
    if (deleteBusy || !pendingDeleteJob || !pendingDeleteJob.dir) return;
    deleteBusy = true;
    if ($("btnConfirmDelete")) $("btnConfirmDelete").disabled = true;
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
    } finally {
      deleteBusy = false;
      if ($("btnConfirmDelete")) $("btnConfirmDelete").disabled = false;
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
      priority: ($("fPriority") && $("fPriority").value) || "normal",
      threads: flags.cpuOnly ? threadsVal : 0,
      device: primaryDev,
      backend: backendVal,
      verify: true,
      lang: engineLang()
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
      setTimeout(function () { if (activeTab === "logs") refreshLogs(""); }, 800);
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
    if (currentView && currentView.active) return;
    if (!j || !j.ui_job || !j.ui_job.spec) return;
    var sp = j.ui_job.spec;
    if (sp.mode) { $("fMode").value = sp.mode; syncSegControls("fMode"); }
    if (sp.form) { $("fForm").value = sp.form; syncSegControls("fForm"); }
    $("fTries").value = String(sp.tries || 0);
    syncZeroChip("fTries");
    $("fStopAfter").value = String(sp.stop_after || 0);
    syncZeroChip("fStopAfter");

    var srcTargets = getDisplaySpecTargets(sp);
    var rawSpecTargets = Array.isArray(sp.targets) ? sp.targets : [];
    if (srcTargets && srcTargets.length) {
      targetsState = [];
      for (var i = 0; i < srcTargets.length; i++) {
        var st = srcTargets[i];
        var vOv = reconstructVariantOverrides(st, i, rawSpecTargets, srcTargets.length);
        targetsState.push({
          label: st.label || ("t" + (i + 1)),
          prefixes: (st.prefixes || []).join(", "),
          suffixes: (st.suffixes || []).join(", "),
          match: st.match || "and",
          count: (st.count && st.count > 0) ? st.count : 1,
          ignore_case: !!st.ignore_case,
          all_patterns: !!st.all_patterns,
          variantOverrides: vOv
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
    var formExplicit = (spec && spec.form) || (j.status && j.status.form) || "";
    var formRaw = formExplicit || "uq";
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
      repBtn.disabled = !!j.live || !!(currentView && currentView.active);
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
          form: formExplicit,
          mode: (j.status && j.status.mode) || j.mode || "",
          net: (j.status && j.status.net) || (spec && spec.net) || "",
          verify: j.status ? (j.status.verify === true) : true,
          rawTargets: (spec && spec.targets && spec.targets.length) ? spec.targets : null,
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

        // Unified Variants Inspector in History (sleek target filter chips including "All" + Variant 3 2-col grid)
        var histGroups = buildLiveTargetGroups({ spec: spec }, j.status || null, recentHits);
        var selT = specTargets[0];
        if (specTargets.length > 1) {
          var tPickRow = el("div", "inspector-target-chips");
          var chosenIdx = -1; // -1 = All targets
          var inspWrap = el("div", "");
          var renderPicked = function () {
            if (chosenIdx === -1) {
              var allItems = [];
              for (var ai = 0; ai < specTargets.length; ai++) {
                var ahg = histGroups[ai] || null;
                allItems.push({
                  label: (ahg && ahg.label) || specTargets[ai].label || autoLabelForTarget(specTargets[ai], ai),
                  target: specTargets[ai],
                  expected: ahg ? (ahg.expected || 0) : 0,
                  variantProgress: ahg ? ahg.variantProgress : null,
                  activeVariantKeys: ahg ? ahg.activeVariantKeys : null
                });
              }
              renderVariantsInspector(inspWrap, {
                scope: "history",
                targets: allItems,
                editable: false,
                form: formRaw,
                rate: totalSelectedEstimatedRate()
              });
            } else {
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
            }
          };
          var syncHistChips = function () {
            var siblings = tPickRow.querySelectorAll("button");
            for (var s = 0; s < siblings.length; s++) {
              var isOn = siblings[s].getAttribute("data-hist-tidx") === String(chosenIdx);
              siblings[s].classList.toggle("active", isOn);
              siblings[s].setAttribute("aria-pressed", String(isOn));
            }
          };
          var histAllHits = 0;
          var histAllCountStr = "0";
          var histAllUnlim = false;
          var histHasAnyCnt = false;
          for (var hc = 0; hc < histGroups.length; hc++) {
            var hcg = histGroups[hc];
            if (!hcg) continue;
            histHasAnyCnt = true;
            histAllHits += (hcg.hits || 0);
            var htcStr = normalizeTargetCountStr(hcg.countStr);
            if (htcStr) histAllCountStr = addDecStr(histAllCountStr, htcStr);
            else histAllUnlim = true;
          }
          var allBtn = el("button", "live-target-chip active");
          allBtn.type = "button";
          allBtn.setAttribute("data-hist-tidx", "-1");
          allBtn.setAttribute("aria-pressed", "true");
          allBtn.appendChild(el("span", "chip-lbl", tr("targets_all_chip")));
          var allHistCntStr = histHasAnyCnt
            ? (histAllUnlim ? formatCountPair(histAllHits, "") : formatCountPair(histAllHits, histAllCountStr))
            : formatIntString(String(specTargets.length));
          allBtn.appendChild(el("span", "chip-cnt tabular", allHistCntStr));
          allBtn.addEventListener("click", function () {
            chosenIdx = -1;
            inspectorState.history.query = "";
            inspectorState.history.page = 1;
            syncHistChips();
            renderPicked();
          });
          tPickRow.appendChild(allBtn);

          for (var ti = 0; ti < specTargets.length; ti++) {
            (function (tIdx) {
              var hgT = histGroups[tIdx] || null;
              var lblT = (hgT && hgT.label) || specTargets[tIdx].label || autoLabelForTarget(specTargets[tIdx], tIdx);
              var pb = el("button", "live-target-chip");
              pb.type = "button";
              pb.setAttribute("data-hist-tidx", String(tIdx));
              pb.setAttribute("aria-pressed", "false");
              pb.appendChild(el("span", "chip-lbl", lblT));
              if (hgT && (hgT.countStr || (hgT.hits || 0) > 0)) {
                pb.appendChild(el("span", "chip-cnt tabular", formatCountPair(hgT.hits || 0, hgT.countStr)));
              }
              pb.addEventListener("click", function () {
                chosenIdx = tIdx;
                inspectorState.history.query = "";
                inspectorState.history.page = 1;
                syncHistChips();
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
      box.appendChild(makeBannerEl("error", e.message));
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
      box.appendChild(makeBannerEl("error", errMsg));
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
    if (currentLang === "ru" || currentLang === "uk") {
      var m100 = v % 100;
      var m10 = v % 10;
      if (m100 > 10 && m100 < 20) return tr("device_avg_runs", { n: fmt });
      if (m10 === 1) return tr("device_avg_run_one", { n: fmt });
      if (m10 >= 2 && m10 <= 4) return tr("device_avg_run_few", { n: fmt });
      return tr("device_avg_runs", { n: fmt });
    }
    if (currentLang === "ar") {
      if (v === 1 || v >= 11) return tr("device_avg_run_one", { n: fmt });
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
    s = s.replace(/(\d+)\s*bytes/gi, function (_, numStr) {
      return formatBytes(parseInt(numStr, 10));
    });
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
          cBtn.setAttribute("data-i18n", "env_copy_cmd");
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
    if ($("selftestResultBanner")) { setBannerState($("selftestResultBanner"), "", ""); }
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
    lastSelftestBanner = { tone: "warn", key: "diag_selftest_running", raw: "" };
    setBannerState(banner, "warn", tr("diag_selftest_running"));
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
        lastSelftestBanner = { tone: "ok", key: "diag_selftest_ok", raw: "" };
        setBannerState(banner, "ok", tr("diag_selftest_ok"));
        showOk(tr("diag_selftest_ok"));
      } else {
        var stErr = res.error || tr("err_selftest_failed");
        lastSelftestBanner = { tone: "error", key: res.error ? "" : "err_selftest_failed", raw: stErr };
        setBannerState(banner, "error", stErr);
        det.open = true;
        showError(stErr);
      }
    } catch (e) {
      if (sec) sec.classList.remove("hidden");
      det.classList.remove("hidden");
      lastSelftestBanner = { tone: "error", key: "", raw: e.message };
      setBannerState(banner, "error", e.message);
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
    settingsSaveTimer = setTimeout(function () {
      settingsSaveTimer = null;
      saveSettings();
    }, 250);
  }

  function restoreSettingsControlsUI(s) {
    if (!s) return;
    var animLevel = (s.animation_level === "fast" || s.animation_level === "off") ? s.animation_level : "full";
    applyAnimationLevel(animLevel);
    if ($("sAnim")) { $("sAnim").value = animLevel; syncSegControls("sAnim"); }
    var themePref = normalizeThemePref(s.theme);
    applyTheme(themePref);
    if ($("sTheme")) { $("sTheme").value = themePref; syncSegControls("sTheme"); }
    if ($("sLang")) $("sLang").value = normalizeUILang(s.lang || currentLang);
    if ($("sMode")) { $("sMode").value = s.default_mode || "tg-wallet"; syncSegControls("sMode"); }
    if ($("sForm")) { $("sForm").value = s.default_form || "uq"; syncSegControls("sForm"); }
    if ($("sPower")) $("sPower").value = String(s.default_power || 65);
    var tVal = s.default_cpu_threads || s.default_threads || 0;
    if ($("sThreads")) { $("sThreads").value = String(tVal); syncZeroChip("sThreads"); }
    if ($("sDevice")) $("sDevice").value = String(s.default_device || 0);
    defaultDeviceKeys = Array.isArray(s.default_devices) ? s.default_devices.slice() : [];
    if ($("sBackend")) { $("sBackend").value = s.default_backend || "auto"; syncSegControls("sBackend"); }
    if ($("sPriority")) { $("sPriority").value = s.default_priority || "normal"; syncSegControls("sPriority"); }
    if ($("sNotifications")) $("sNotifications").checked = !!s.notifications_enabled;
    if ($("sTray")) $("sTray").checked = !!s.tray_enabled;
    var vol = (typeof s.sound_volume === "number" && s.sound_volume >= 0 && s.sound_volume <= 100) ? s.sound_volume : 65;
    syncSoundControlsUI(!!s.sound_enabled, vol);
    renderAllDevicePickers();
  }

  async function loadSettings() {
    try {
      var s = await api("GET", "/api/v1/settings");
      currentSettings = s;
      var animLevel = (s.animation_level === "fast" || s.animation_level === "off") ? s.animation_level : "full";
      applyAnimationLevel(animLevel);
      $("sAnim").value = animLevel;
      syncSegControls("sAnim");

      var themePref = normalizeThemePref(s.theme);
      applyTheme(themePref);
      if ($("sTheme")) {
        $("sTheme").value = themePref;
        syncSegControls("sTheme");
      }

      $("sLang").value = normalizeUILang(s.lang);
      $("sMode").value = s.default_mode || "tg-wallet";
      $("sForm").value = s.default_form || "uq";
      syncSegControls("sMode");
      syncSegControls("sForm");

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
      syncSliderFill($("fPowerLive"));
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

      var defPrio = s.default_priority || "normal";
      if ($("fPriority")) { $("fPriority").value = defPrio; syncSegControls("fPriority"); }
      if ($("sPriority")) { $("sPriority").value = defPrio; syncSegControls("sPriority"); }
      if ($("fPriorityLive")) { $("fPriorityLive").value = defPrio; syncSegControls("fPriorityLive"); }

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
    if (settingsSaveTimer) {
      clearTimeout(settingsSaveTimer);
      settingsSaveTimer = null;
    }
    settingsDirty = true;
    if (settingsInFlight) return;
    settingsInFlight = true;
    try {
      while (settingsDirty) {
        settingsDirty = false;
        var rawPower = parseInt($("sPower").value, 10);
        var powerVal = isNaN(rawPower) ? 65 : Math.max(1, Math.min(100, rawPower));
        var rawThreads = parseInt($("sThreads").value, 10);
        var threadsVal = isNaN(rawThreads) ? 0 : Math.max(0, Math.min(1024, rawThreads));
        var volVal = currentSoundVolume();
        var animVal = $("sAnim") ? $("sAnim").value : "full";
        var themeVal = normalizeThemePref($("sTheme") ? $("sTheme").value : currentThemePref);
        var sBackendVal = $("sBackend") ? $("sBackend").value : "auto";
        var sFlags = selectionDeviceFlags(resolveDeviceIndicesFromKeys(defaultDeviceKeys, "sDevice"), sBackendVal);
        var payload = {
          v: 1,
          lang: $("sLang").value,
          theme: themeVal,
          default_mode: $("sMode").value,
          default_form: $("sForm").value,
          default_net: "mainnet",
          default_power: powerVal,
          default_threads: sFlags.cpuOnly ? threadsVal : 0,
          default_device: parseInt($("sDevice").value, 10) || 0,
          default_devices: defaultDeviceKeys.slice(),
          default_cpu_threads: threadsVal,
          default_backend: sBackendVal,
          default_priority: ($("sPriority") && $("sPriority").value) || "normal",
          default_verify: true,
          notifications_enabled: !!$("sNotifications").checked,
          sound_enabled: !!$("sSound").checked,
          sound_volume: volVal,
          animation_level: animVal,
          tray_enabled: !!$("sTray").checked
        };
        var saved = await api("PUT", "/api/v1/settings", payload);
        currentSettings = saved;
        // Never overwrite active DOM controls (e.g. an ongoing slider drag) while newer edits are pending.
        if (!settingsDirty && !settingsSaveTimer) {
          applyTheme(saved.theme);
          applyAnimationLevel(saved.animation_level);
          syncSoundControlsUI(!!saved.sound_enabled, saved.sound_volume);
          if (saved.lang && saved.lang !== currentLang) {
            await loadLang(saved.lang);
          }
        }
      }
    } catch (e) {
      settingsDirty = false;
      if (settingsSaveTimer) {
        clearTimeout(settingsSaveTimer);
        settingsSaveTimer = null;
      }
      restoreSettingsControlsUI(currentSettings);
      showError(e.message);
    } finally {
      settingsInFlight = false;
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
    if ($("sTheme")) {
      $("sTheme").addEventListener("change", function () {
        applyTheme($("sTheme").value);
        syncSegControls("sTheme");
        if (currentSettings) saveSettings();
      });
    }
    try {
      var colorSchemeMQ = window.matchMedia && window.matchMedia("(prefers-color-scheme: light)");
      if (colorSchemeMQ) {
        var onSystemSchemeChange = function () {
          if (currentThemePref === "auto") applyTheme("auto");
        };
        if (typeof colorSchemeMQ.addEventListener === "function") {
          colorSchemeMQ.addEventListener("change", onSystemSchemeChange);
        } else if (typeof colorSchemeMQ.addListener === "function") {
          colorSchemeMQ.addListener(onSystemSchemeChange);
        }
      }
    } catch (e) {}
    $("sAnim").addEventListener("change", function () {
      applyAnimationLevel($("sAnim").value);
      syncSegControls("sAnim");
      if (currentSettings) saveSettings();
    });
    $("sLang").addEventListener("change", function () {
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
    if ($("sPriority")) {
      $("sPriority").addEventListener("change", function () {
        syncSegControls("sPriority");
        if (currentSettings) saveSettings();
      });
    }
    if ($("fPriority")) {
      $("fPriority").addEventListener("change", function () {
        syncSegControls("fPriority");
        updateAdvancedSummary();
      });
    }
    if ($("fPriorityLive")) {
      $("fPriorityLive").addEventListener("change", function () {
        syncSegControls("fPriorityLive");
        var newPrio = $("fPriorityLive").value || "normal";
        if ($("fPriority")) { $("fPriority").value = newPrio; syncSegControls("fPriority"); updateAdvancedSummary(); }
        if (currentView && currentView.active && !currentView.read_only) {
          var pSeq = ++livePrioritySeq;
          livePriorityInFlight = true;
          api("POST", "/api/v1/search/priority", { priority: newPrio }).then(function () {
            if (pSeq === livePrioritySeq) livePriorityInFlight = false;
          }).catch(function (e) {
            if (pSeq !== livePrioritySeq) return;
            livePriorityInFlight = false;
            showError(e.message);
            var confirmed = (currentView && currentView.status && currentView.status.priority) ||
              (currentView && currentView.spec && currentView.spec.priority) || "normal";
            $("fPriorityLive").value = confirmed;
            syncSegControls("fPriorityLive");
            if ($("fPriority")) { $("fPriority").value = confirmed; syncSegControls("fPriority"); updateAdvancedSummary(); }
          });
        }
      });
    }
    if ($("btnLiveParamsToggle")) {
      $("btnLiveParamsToggle").addEventListener("click", function () {
        var dr = $("liveParamsDrawer");
        if (!dr) return;
        var isOpen = dr.classList.toggle("hidden") === false;
        $("btnLiveParamsToggle").classList.toggle("is-open", isOpen);
        $("btnLiveParamsToggle").setAttribute("aria-expanded", String(isOpen));
      });
    }
    if ($("btnEditLiveTargets")) {
      $("btnEditLiveTargets").addEventListener("click", openLiveTargetsModal);
    }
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
      syncSliderFill($("fPowerLive"));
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
      syncSliderFill($("fPowerLive"));
      $("livePowerVal").textContent = String(newPow) + "%";
      $("fPower").value = String(newPow);
      updateAdvancedSummary();
      if (currentView && currentView.active && !currentView.read_only) {
        if (livePowerTimer) clearTimeout(livePowerTimer);
        var pSeq = ++livePowerSeq;
        livePowerTimer = setTimeout(function () {
          livePowerTimer = null;
          if (!(currentView && currentView.active && !currentView.read_only)) return;
          livePowerInFlight = true;
          api("POST", "/api/v1/search/power", { power: newPow }).then(function () {
            if (pSeq === livePowerSeq) livePowerInFlight = false;
          }).catch(function (e) {
            if (pSeq !== livePowerSeq) return;
            livePowerInFlight = false;
            showError(e.message);
            var confirmed = (currentView && currentView.status && currentView.status.power >= 1 && currentView.status.power <= 100)
              ? currentView.status.power
              : ((currentView && currentView.spec && currentView.spec.power >= 1 && currentView.spec.power <= 100) ? currentView.spec.power : null);
            if (confirmed !== null) {
              $("fPowerLive").value = String(confirmed);
              syncSliderFill($("fPowerLive"));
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
          setTimeout(function () { if (activeTab === "logs") refreshLogs(""); }, 800);
        } else {
          suppressFirstResumeHit = false;
          lastShownErrorKey = "";
          var vStart = await api("POST", "/api/v1/search/start", buildSpec());
          resetLiveUIState();
          renderView(vStart);
          setTimeout(function () { if (activeTab === "logs") refreshLogs(""); }, 800);
        }
      } catch (e) {
        showError(e.message);
      } finally {
        powerToggleBusy = false;
        syncPowerToggleDisabled();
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
    if ($("termPopover")) {
      $("termPopover").addEventListener("focusout", function () {
        requestAnimationFrame(function () {
          var tp = $("termPopover");
          if (tp && tp.classList.contains("is-open") &&
              !tp.contains(document.activeElement) &&
              document.activeElement !== activeTermBtn) {
            closeTermPopover(false);
          }
        });
      });
    }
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

    // Modals: Info (stacked), Reveal, Donate, Live Targets, Activate (+ QR Lightbox)
    $("btnCloseInfo").addEventListener("click", closeInfoModal);
    $("infoModal").addEventListener("click", function (ev) { if (ev.target === $("infoModal")) closeInfoModal(); });

    $("btnCloseReveal").addEventListener("click", closeRevealModal);
    $("revealModal").addEventListener("click", function (ev) { if (ev.target === $("revealModal")) closeRevealModal(); });
    $("btnCopyPhrase").addEventListener("click", function () { copyText(currentRevealPhrase, $("btnCopyPhrase")); });

    if ($("btnDonate")) $("btnDonate").addEventListener("click", openDonateModal);
    if ($("btnCloseDonate")) $("btnCloseDonate").addEventListener("click", closeDonateModal);
    if ($("donateModal")) $("donateModal").addEventListener("click", function (ev) { if (ev.target === $("donateModal")) closeDonateModal(); });
    if ($("btnCopyDonateAddr")) {
      $("btnCopyDonateAddr").addEventListener("click", function () {
        copyText(DONATE_ADDR_UQ, $("btnCopyDonateAddr"));
      });
    }

    if ($("btnCloseLiveTargets")) $("btnCloseLiveTargets").addEventListener("click", closeLiveTargetsModal);
    if ($("btnCancelLiveTargets")) $("btnCancelLiveTargets").addEventListener("click", closeLiveTargetsModal);
    if ($("liveTargetsModal")) $("liveTargetsModal").addEventListener("click", function (ev) { if (ev.target === $("liveTargetsModal")) closeLiveTargetsModal(); });
    if ($("btnLiveTargetsAdd")) {
      $("btnLiveTargetsAdd").addEventListener("click", function () {
        liveTargetsDraft.push({ label: "", prefixes: "", suffixes: "", count: 1, match: "and", ignore_case: false });
        renderLiveTargetsEditor();
      });
    }
    if ($("btnApplyLiveTargets")) $("btnApplyLiveTargets").addEventListener("click", applyLiveTargets);

    $("btnCloseActivate").addEventListener("click", closeActivateModal);
    $("activateModal").addEventListener("click", function (ev) { if (ev.target === $("activateModal")) closeActivateModal(); });
    $("btnCopyActivateAddr").addEventListener("click", function () { copyText($("activateAddrUQ").textContent, $("btnCopyActivateAddr")); });
    if ($("btnActivateEnlargeQR")) $("btnActivateEnlargeQR").addEventListener("click", openActivateQrLightbox);
    if ($("btnActivateEnlargeQRText")) $("btnActivateEnlargeQRText").addEventListener("click", openActivateQrLightbox);
    if ($("btnCloseActivateQrLightbox")) $("btnCloseActivateQrLightbox").addEventListener("click", closeActivateQrLightbox);
    if ($("activateQrLightbox")) $("activateQrLightbox").addEventListener("click", function (ev) { if (ev.target === $("activateQrLightbox")) closeActivateQrLightbox(); });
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

    document.addEventListener("visibilitychange", function () {
      if (!document.hidden) document.title = baseTitle;
      if (heroBlobCtrl && heroBlobCtrl.syncVisibility) heroBlobCtrl.syncVisibility();
    });
    window.addEventListener("focus", function () { document.title = baseTitle; });
    window.addEventListener("pagehide", function (ev) {
      closeRevealModal();
      if (heroBlobCtrl) {
        if (ev && ev.persisted && heroBlobCtrl.syncVisibility) heroBlobCtrl.syncVisibility();
        else if (heroBlobCtrl.destroy) heroBlobCtrl.destroy();
      }
      if (sseRetryTimer) { clearTimeout(sseRetryTimer); sseRetryTimer = null; }
      stopPolling();
      if (activeEventSource) {
        try { activeEventSource.close(); } catch (e) {}
        activeEventSource = null;
      }
    });
    window.addEventListener("pageshow", function (ev) {
      if (ev && ev.persisted) {
        if (heroBlobCtrl && heroBlobCtrl.syncVisibility) heroBlobCtrl.syncVisibility();
        startStream();
      }
    });
    window.addEventListener("beforeunload", function () {
      closeRevealModal();
    });

    // Boot sequence
    if ($("sTheme")) {
      $("sTheme").value = currentThemePref;
      syncSegControls("sTheme");
    }
    heroBlobCtrl = initHeroLiquidBlob();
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

  /* ==================== HERO B2 VELVET OBSIDIAN & AMBER PRISM LIQUID GLASS ENGINE ==================== */
  function initHeroLiquidBlob() {
    var blobCanvas = $("orbBlobCanvas");
    var auraCanvas = $("orbAuraCanvas");
    var iconLayer = $("orbIconLayer");
    var btnPower = $("btnPowerToggle");
    if (!blobCanvas || !auraCanvas || !btnPower) return null;
    var bCtx = blobCanvas.getContext("2d");
    var aCtx = auraCanvas.getContext("2d");
    if (!bCtx || !aCtx) return null;

    var RES = 124;
    var CANVAS_SCALE = 1.44;
    blobCanvas.width = RES;
    blobCanvas.height = RES;
    var img = bCtx.createImageData(RES, RES);
    auraCanvas.width = 72;
    auraCanvas.height = 72;

    var IDLE_AURA_DARK = [[164, 178, 212, 0.28], [132, 144, 184, 0.18], [198, 166, 172, 0.14]];
    var LIVE_AURA_DARK = [[246, 136, 106, 0.78], [234, 178, 92, 0.58], [162, 58, 98, 0.52]];
    var IDLE_AURA_LIGHT = [[232, 144, 124, 0.28], [242, 178, 160, 0.19], [208, 204, 198, 0.14]];
    var LIVE_AURA_LIGHT = [[236, 118, 92, 0.48], [244, 166, 106, 0.36], [208, 86, 82, 0.30]];

    var liveT = document.documentElement.getAttribute("data-state") === "running" ? 1 : 0;
    var t = 7.4, hover = 0, press = 0;
    var mx = 0, my = 0, mvx = 0, mvy = 0, inside = false;
    var pullX = 0, pullY = 0, pullStr = 0;
    var iconX = 0, iconY = 0;
    var drops = [];
    for (var di = 0; di < 4; di++) drops.push({ x: 0, y: 0, vx: 0, vy: 0, r: 0, targetR: 0, life: 0 });
    var dropCursor = 0, spawnCooldown = 0;
    var rafId = 0, lastTs = performance.now(), lastRenderTs = 0;

    btnPower.addEventListener("pointerenter", function (e) {
      var r = btnPower.getBoundingClientRect();
      mx = ((e.clientX - r.left) / r.width) * 2 - 1;
      my = ((e.clientY - r.top) / r.height) * 2 - 1;
      mvx = 0; mvy = 0; inside = true;
    });
    btnPower.addEventListener("pointermove", function (e) {
      var r = btnPower.getBoundingClientRect();
      var nx = ((e.clientX - r.left) / r.width) * 2 - 1;
      var ny = ((e.clientY - r.top) / r.height) * 2 - 1;
      mvx = nx - mx; mvy = ny - my; mx = nx; my = ny; inside = true;
    });
    btnPower.addEventListener("pointerleave", function () { inside = false; });
    btnPower.addEventListener("pointerdown", function () {
      press = 1;
      if (document.documentElement.getAttribute("data-anim") === "off") return;
      for (var bi = 0; bi < 3; bi++) {
        var ang = Math.random() * Math.PI * 2;
        var d = drops[dropCursor++ % drops.length];
        d.x = Math.cos(ang) * 0.45; d.y = Math.sin(ang) * 0.45;
        d.vx = Math.cos(ang) * 1.1; d.vy = Math.sin(ang) * 1.1;
        d.r = 0.055; d.targetR = 0.13; d.life = 1;
      }
    });
    function releasePointer() { press = 0; }
    function cancelPointer() { press = 0; inside = false; }
    window.addEventListener("pointerup", releasePointer);
    window.addEventListener("pointercancel", cancelPointer);

    function tick(now) {
      rafId = 0;
      var anim = document.documentElement.getAttribute("data-anim");
      if (anim === "off" || document.hidden || activeTab !== "constructor" || modalStack.length > 0) return;
      if (btnPower.disabled) { inside = false; press = 0; }

      var stAttr = document.documentElement.getAttribute("data-state");
      var targetLive = (stAttr === "running" || stAttr === "stopping") ? 1 : 0;
      var hasActiveDrops = false;
      for (var hd = 0; hd < drops.length; hd++) {
        if (drops[hd].life > 0.001 || drops[hd].r > 0.002) { hasActiveDrops = true; break; }
      }
      var interactive = inside || press > 0 || hover > 0.01 || pullStr > 0.01 || Math.abs(targetLive - liveT) > 0.01 || hasActiveDrops;
      var minFrameMs = interactive ? 14 : 30;
      if (lastRenderTs > 0 && (now - lastRenderTs) < minFrameMs) {
        rafId = requestAnimationFrame(tick);
        return;
      }
      lastRenderTs = now;

      var rawDt = Math.min((now - lastTs) / 1000, 0.05);
      lastTs = now;

      // Ambient breathing & aura tempo stay calm (1.0x) in both Full and Fast;
      // Fast accelerates only interactive settling (color morph, hover, droplet snap-back).
      var respMul = anim === "fast" ? 1.85 : 1.0;

      t += rawDt * (0.72 + 0.50 * liveT);
      liveT += (targetLive - liveT) * Math.min(1, rawDt * 6.0 * respMul);
      hover += ((inside ? 1 : 0) - hover) * Math.min(1, rawDt * 8.5 * respMul);
      spawnCooldown = Math.max(0, spawnCooldown - rawDt);

      var dist = Math.hypot(mx, my), spd = Math.hypot(mvx, mvy);
      var wantPull = inside && dist < 0.94 ? (0.85 + 0.25 * Math.min(1, dist)) : 0;
      pullStr += (wantPull - pullStr) * Math.min(1, rawDt * 10.5 * respMul);
      if (inside) {
        var cd = Math.min(dist, 0.78), ang = Math.atan2(my, mx);
        pullX += (Math.cos(ang) * cd - pullX) * Math.min(1, rawDt * 15 * respMul);
        pullY += (Math.sin(ang) * cd - pullY) * Math.min(1, rawDt * 15 * respMul);
      }
      if (inside && dist > 0.22 && dist < 0.90 && spd > 0.018 && spawnCooldown <= 0) {
        spawnCooldown = 0.085;
        var sd = drops[dropCursor++ % drops.length];
        sd.x = pullX; sd.y = pullY;
        sd.vx = mvx * 7.8 + pullX * 0.52; sd.vy = mvy * 7.8 + pullY * 0.52;
        sd.r = 0.055; sd.targetR = 0.13; sd.life = 1;
      }
      mvx *= 0.72; mvy *= 0.72;

      var dtPhys = rawDt * respMul;
      for (var k = 0; k < drops.length; k++) {
        var dr = drops[k];
        if (dr.life <= 0.001 && dr.r <= 0.002) continue;
        var damp = Math.exp(-3.5 * dtPhys);
        dr.vx = (dr.vx - dr.x * 8.2 * dtPhys) * damp;
        dr.vy = (dr.vy - dr.y * 8.2 * dtPhys) * damp;
        dr.x += dr.vx * dtPhys; dr.y += dr.vy * dtPhys;
        var drDist = Math.hypot(dr.x, dr.y);
        if (drDist > 1.06) {
          var invDr = 1.06 / drDist;
          dr.x *= invDr; dr.y *= invDr;
          dr.vx *= 0.35; dr.vy *= 0.35;
        }
        dr.life = Math.max(0, dr.life - dtPhys * 0.65);
        var wantR = Math.hypot(dr.x, dr.y) < 0.28 ? 0 : dr.targetR * Math.min(1, dr.life * 2.2);
        dr.r += (wantR - dr.r) * Math.min(1, dtPhys * 12);
      }

      if (iconLayer) {
        var wantIx = Math.cos(t * 0.67) * 1.4 + (inside ? mx * 2.6 : 0);
        var wantIy = Math.sin(t * 0.83) * 1.4 + (inside ? my * 2.6 : 0);
        iconX += (wantIx - iconX) * Math.min(1, rawDt * 7.5 * respMul);
        iconY += (wantIy - iconY) * Math.min(1, rawDt * 7.5 * respMul);
        iconLayer.style.transform = "translate3d(" + iconX.toFixed(2) + "px, " + iconY.toFixed(2) + "px, 0)";
      }

      // External Volumetric Aura (bounded inside aura box so zero pane edge clipping)
      var isLight = document.documentElement.getAttribute("data-theme") === "light";
      var IDLE_AURA = isLight ? IDLE_AURA_LIGHT : IDLE_AURA_DARK;
      var LIVE_AURA = isLight ? LIVE_AURA_LIGHT : LIVE_AURA_DARK;
      var inv = 1 - liveT;
      var W = 72, cx = 36, cy = 36;
      aCtx.clearRect(0, 0, W, W);
      aCtx.globalCompositeOperation = isLight ? "source-over" : "screen";
      function mixC(idx, mul) {
        var a = IDLE_AURA[idx], b = LIVE_AURA[idx];
        var rr = Math.round(a[0] * inv + b[0] * liveT);
        var gg = Math.round(a[1] * inv + b[1] * liveT);
        var bb = Math.round(a[2] * inv + b[2] * liveT);
        var al = Math.min(1, (a[3] * inv + b[3] * liveT) * mul * (1 + 0.14 * hover));
        return "rgba(" + rr + "," + gg + "," + bb + "," + al.toFixed(3) + ")";
      }
      var clouds = [
        { ox: Math.cos(t * 0.52) * 3.6 + pullX * 2.5, oy: Math.sin(t * 0.44) * 3.4 + pullY * 2.5, rx: 15.5, ry: 12.2, rot: t * 0.25, ci: 0 },
        { ox: Math.cos(-t * 0.39 + 2.1) * 4.2, oy: Math.sin(t * 0.61 + 1.0) * 4.0, rx: 16.2, ry: 11.8, rot: -t * 0.2 + 1.2, ci: 1 },
        { ox: Math.cos(t * 0.33 + 4.2) * 3.6, oy: Math.sin(-t * 0.48 + 3.1) * 3.6, rx: 13.5, ry: 14.8, rot: t * 0.18 + 2.4, ci: 2 }
      ];
      for (var ci = 0; ci < clouds.length; ci++) {
        var cl = clouds[ci];
        aCtx.save(); aCtx.translate(cx + cl.ox, cy + cl.oy); aCtx.rotate(cl.rot); aCtx.scale(1, cl.ry / cl.rx);
        var cg = aCtx.createRadialGradient(0, 0, 2, 0, 0, cl.rx);
        cg.addColorStop(0, mixC(cl.ci, 1)); cg.addColorStop(0.55, mixC(cl.ci, 0.35)); cg.addColorStop(1, "rgba(0,0,0,0)");
        aCtx.fillStyle = cg; aCtx.beginPath(); aCtx.arc(0, 0, cl.rx, 0, Math.PI * 2); aCtx.fill(); aCtx.restore();
      }
      var rayA = 0.78 * (0.35 * inv + 1.0 * liveT);
      for (var ri = 0; ri < 7; ri++) {
        var rang = (ri / 7) * Math.PI * 2 + t * (0.16 + (ri % 2) * 0.08) + Math.sin(t * 0.4 + ri) * 0.35;
        var rlen = 16.5 + 3.8 * Math.sin(t * 0.85 + ri * 1.7);
        var rwid = 3.8 + 1.4 * Math.cos(t * 0.6 + ri);
        aCtx.save(); aCtx.translate(cx, cy); aCtx.rotate(rang);
        var rg = aCtx.createLinearGradient(4, 0, rlen, 0);
        rg.addColorStop(0, mixC(ri % 3, rayA)); rg.addColorStop(0.65, mixC((ri + 1) % 3, rayA * 0.35)); rg.addColorStop(1, "rgba(0,0,0,0)");
        aCtx.fillStyle = rg; aCtx.beginPath(); aCtx.ellipse(rlen * 0.5, 0, rlen * 0.5, rwid, 0, 0, Math.PI * 2); aCtx.fill(); aCtx.restore();
      }
      aCtx.globalCompositeOperation = "source-over";

      // B2 Translucent Liquid Glass Droplet
      var amp = 0.132 * (0.85 + 0.30 * liveT);
      var pulse = 1 + (0.018 + 0.025 * liveT) * Math.sin(t * 1.9);
      var baseR = 0.39 * (1 - press * 0.05) * pulse;
      var lobes = [
        [Math.cos(t * 0.67) * 0.03, Math.sin(t * 0.83) * 0.03, baseR * baseR],
        [Math.cos(t * 1.07 + 0.5) * amp * 1.45, Math.sin(t * 0.81 + 1.1) * amp * 1.35, 0.068],
        [Math.cos(-t * 0.89 + 2.2) * amp * 1.48, Math.sin(t * 1.19 + 0.3) * amp * 1.38, 0.062],
        [Math.cos(t * 0.59 + 4.0) * amp * 1.52, Math.sin(-t * 1.03 + 2.6) * amp * 1.42, 0.058],
        [Math.cos(-t * 1.24 + 5.1) * amp * 1.32, Math.sin(-t * 0.69 + 4.3) * amp * 1.46, 0.052]
      ];
      if (pullStr > 0.01) lobes.push([pullX, pullY, 0.06 * pullStr]);
      for (var dl = 0; dl < drops.length; dl++) {
        if (drops[dl].r > 0.01) lobes.push([drops[dl].x, drops[dl].y, drops[dl].r * drops[dl].r]);
      }

      var lx = -0.42 + mx * 0.16 * hover, ly = -0.60 + my * 0.16 * hover, lz = 0.68;
      var ll = Math.hypot(lx, ly, lz); lx /= ll; ly /= ll; lz /= ll;
      var hx = lx, hy = ly, hz = lz + 1;
      var hl = Math.hypot(hx, hy, hz); hx /= hl; hy /= hl; hz /= hl;

      var bodyR, bodyG, bodyB, coreR, coreG, coreB, rimR, rimG, rimB, baseA;
      if (isLight) {
        // Light Theme: frosted porcelain-pearl glass droplet in Idle -> warm coral-amber prism in Live
        bodyR = 216; bodyG = 98; bodyB = 78;
        coreR = 255; coreG = 220; coreB = 190;
        rimR = 255; rimG = 242; rimB = 232;
        baseA = 0.88 * inv + 0.90 * liveT;
      } else {
        bodyR = 26 * inv + 212 * liveT; bodyG = 28 * inv + 106 * liveT; bodyB = 36 * inv + 92 * liveT;
        coreR = 148 * inv + 255 * liveT; coreG = 158 * inv + 224 * liveT; coreB = 182 * inv + 184 * liveT;
        rimR = 244 * inv + 255 * liveT; rimG = 246 * inv + 244 * liveT; rimB = 255 * inv + 226 * liveT;
        baseA = 0.46 * inv + 0.50 * liveT;
      }
      var data = img.data, invN = (2 * CANVAS_SCALE) / RES, nL = lobes.length;

      var p = 0;
      for (var py = 0; py < RES; py++) {
        var y = (py + 0.5) * invN - CANVAS_SCALE;
        for (var px = 0; px < RES; px++) {
          var x = (px + 0.5) * invN - CANVAS_SCALE;
          var F = 0, gx = 0, gy = 0;
          for (var li = 0; li < nL; li++) {
            var L = lobes[li], dx = x - L[0], dy = y - L[1], d2 = dx * dx + dy * dy + 0.008;
            var cc = L[2] / d2; F += cc; var gf = -2 * cc / d2; gx += gf * dx; gy += gf * dy;
          }
          var edge = F - 1.02;
          if (edge <= -0.072) { data[p] = data[p + 1] = data[p + 2] = data[p + 3] = 0; p += 4; continue; }
          var mk = edge >= 0.072 ? 1 : (edge + 0.072) / 0.144;
          var sm = mk * mk * (3 - 2 * mk);
          var glen = Math.hypot(gx, gy) + 1e-4;
          var depth = Math.min(1, Math.max(0, edge * 1.08));
          var slope = Math.pow(1 - depth, 0.76);
          var nx = (-gx / glen) * slope, ny = (-gy / glen) * slope;
          var nz = Math.sqrt(Math.max(0.04, 1 - nx * nx - ny * ny));
          var fres = Math.pow(1 - nz, 2.25);
          var ndh = Math.max(0, nx * hx + ny * hy + nz * hz);
          var sp = Math.pow(ndh, 28) * 0.76, spB = Math.pow(ndh, 5) * 0.20;
          var bounce = Math.max(0, nx * 0.48 + ny * 0.64 + nz * 0.60) * fres * 0.48;
          var rm = fres * 0.78 * (1 + 0.16 * hover);
          var cr, cg2, cb, ga;
          if (isLight) {
            // Blend pearl studio glass (Idle) with coral-amber liquid prism (Live)
            var idleShade = 0.89 + 0.11 * depth - 0.12 * fres;
            var iR = 248 * idleShade + 14 * sp + 12 * spB + 8 * bounce;
            var iG = 247 * idleShade + 13 * sp + 11 * spB + 4 * bounce;
            var iB = 244 * idleShade + 12 * sp + 10 * spB + 2 * bounce;
            var lR = bodyR * (0.76 + 0.24 * depth) + coreR * spB * 0.56 + rimR * rm * 0.48 + 255 * sp * 0.72 + coreR * bounce * 0.42;
            var lG = bodyG * (0.76 + 0.24 * depth) + coreG * spB * 0.56 + rimG * rm * 0.48 + 252 * sp * 0.72 + coreG * bounce * 0.42;
            var lB = bodyB * (0.76 + 0.24 * depth) + coreB * spB * 0.56 + rimB * rm * 0.48 + 250 * sp * 0.72 + coreB * bounce * 0.42;
            cr = iR * inv + lR * liveT;
            cg2 = iG * inv + lG * liveT;
            cb = iB * inv + lB * liveT;
            ga = Math.min(0.98, baseA + fres * 0.12 + sp * 0.14);
          } else {
            cr = bodyR * (0.62 + 0.34 * depth) + coreR * spB * 0.72 + rimR * rm + 255 * sp + coreR * bounce;
            cg2 = bodyG * (0.62 + 0.34 * depth) + coreG * spB * 0.72 + rimG * rm + 252 * sp + coreG * bounce;
            cb = bodyB * (0.62 + 0.34 * depth) + coreB * spB * 0.72 + rimB * rm + 250 * sp + coreB * bounce;
            ga = Math.min(0.98, baseA + fres * 0.42 + sp * 0.50);
          }
          data[p] = Math.min(255, Math.max(0, cr)); data[p + 1] = Math.min(255, Math.max(0, cg2)); data[p + 2] = Math.min(255, Math.max(0, cb)); data[p + 3] = Math.min(255, ga * sm * 255);
          p += 4;
        }
      }
      bCtx.putImageData(img, 0, 0);
      rafId = requestAnimationFrame(tick);
    }

    function start() {
      if (!rafId && !document.hidden && activeTab === "constructor" && modalStack.length === 0 &&
          document.documentElement.getAttribute("data-anim") !== "off") {
        lastTs = performance.now();
        lastRenderTs = 0;
        rafId = requestAnimationFrame(tick);
      }
    }
    start();

    return {
      onAnimChange: function (level) {
        if (level === "off") {
          if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
          if (iconLayer) iconLayer.style.transform = "";
        } else {
          start();
        }
      },
      onThemeChange: function () {
        if (document.documentElement.getAttribute("data-anim") !== "off") {
          start();
        }
      },
      syncVisibility: function () {
        if (document.hidden || activeTab !== "constructor" || modalStack.length > 0) {
          if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
          inside = false;
          press = 0;
        } else {
          start();
        }
      },
      destroy: function () {
        if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
        window.removeEventListener("pointerup", releasePointer);
        window.removeEventListener("pointercancel", cancelPointer);
      }
    };
  }
})();
