/* gramvanity UI frontend (ES2017 baseline, strict CSP, no inline code, no innerHTML). */
(function () {
  "use strict";

  var SVG_NS = "http://www.w3.org/2000/svg";
  var NNBSP = "\u202F";
  var EM_DASH = "\u2014";

  var dict = {};
  var currentLang = "en";
  var currentSettings = null;
  var currentDevices = [];
  var currentView = null;
  var desiredDevice = 0;
  var targetsState = [];
  var estimateTimer = null;
  var estimateSeq = 0;
  var estimateOpen = false;
  var lastSpecMeta = [];
  var notifInit = false;
  var lastNotifRun = "";
  var lastNotifHits = 0;
  var lastNotifState = "";
  var baseTitle = "gramvanity";
  var activeStartedAt = 0;
  var timerTickId = null;
  var currentRevealPhrase = "";
  var suppressFirstResumeHit = false;
  var historyJobs = [];
  var selectedJobId = "";
  var mergeSelectMode = false;
  var selectedMergePaths = {};
  var activeCkptJob = null;
  var pendingDeleteJob = null;
  var lastDoctorReport = null;
  var qrAddrs = { uq: "", eq: "" };
  var qrSelectedForm = "uq";
  var qrTransferMode = false;
  var activeActivateCtx = null;
  var lastModalFocus = null;
  var settingsSaveTimer = null;
  var settingsSavedHideTimer = null;

  function $(id) { return document.getElementById(id); }

  function tr(key, vars) {
    var s = dict[key] || key;
    if (vars) {
      var ks = Object.keys(vars);
      for (var i = 0; i < ks.length; i++) {
        s = s.replace("{" + ks[i] + "}", String(vars[ks[i]]));
      }
    }
    return s;
  }

  function clearEl(node) {
    while (node.firstChild) node.removeChild(node.firstChild);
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

  function makeEmptyState(iconId, titleKey, subKey) {
    var box = el("div", "empty-state");
    var icWrap = el("span", "empty-ic");
    icWrap.appendChild(svgIcon(iconId, "ic ic-lg"));
    box.appendChild(icWrap);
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

  function showError(msg) {
    if (!msg) return;
    pushToast(msg, true);
  }

  function showOk(msg) {
    if (!msg) return;
    pushToast(msg, false);
  }

  function openModal(id) {
    var modal = $(id);
    if (!modal) return;
    if (document.activeElement && document.activeElement !== document.body) {
      lastModalFocus = document.activeElement;
    }
    modal.classList.remove("hidden");
    var focusable = modal.querySelector("button:not([disabled]), input:not([disabled])");
    if (focusable) {
      try { focusable.focus(); } catch (e) {}
    }
  }

  function closeModal(id) {
    var modal = $(id);
    if (modal) modal.classList.add("hidden");
    if (lastModalFocus && lastModalFocus.isConnected) {
      try { lastModalFocus.focus(); } catch (e) {}
    }
    lastModalFocus = null;
  }

  function readCookie(name) {
    var parts = (document.cookie || "").split(";");
    for (var i = 0; i < parts.length; i++) {
      var p = parts[i].trim();
      if (p.indexOf(name + "=") === 0) {
        return decodeURIComponent(p.slice(name.length + 1));
      }
    }
    return "";
  }

  async function api(method, path, body) {
    var opts = {
      method: method,
      credentials: "same-origin",
      headers: {}
    };
    if (method !== "GET" && method !== "HEAD" && method !== "OPTIONS") {
      var csrf = readCookie("gv_csrf");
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

  /* ==================== TYPOGRAPHY & NUMBER FORMATTING ==================== */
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
    var m = /^job-(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})/.exec(s);
    if (m) {
      d = new Date(Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3]), Number(m[4]), Number(m[5]), Number(m[6])));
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

  function shortenKey(key) {
    var s = String(key || "");
    if (s.length <= 18) return s;
    return s.slice(0, 10) + "\u2026" + s.slice(-4);
  }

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
  }

  function updateAdvancedSummary() {
    var node = $("advancedSummary");
    if (!node) return;
    var th = parseInt($("fThreads").value, 10) || 0;
    var tries = parseInt($("fTries").value, 10) || 0;
    var stop = parseInt($("fStopAfter").value, 10) || 0;
    var parts = [];
    parts.push(th > 0 ? (formatNumber(th) + " CPU") : tr("val_auto"));
    if (tries > 0 || stop > 0) {
      if (tries > 0) parts.push(tr("field_tries_short") + ": " + formatCompactCount(tries));
      if (stop > 0) parts.push(tr("field_stop_short") + ": " + formatCompactCount(stop));
    } else {
      parts.push(tr("val_unlimited"));
    }
    node.textContent = "· " + parts.join(" · ");
  }

  function updateBenchGpuLabel() {
    var node = $("benchGpuLabel");
    if (!node) return;
    var idx = parseInt($("fDevice").value, 10) || 0;
    var chosen = null;
    for (var i = 0; i < currentDevices.length; i++) {
      if (currentDevices[i].index === idx) { chosen = currentDevices[i]; break; }
    }
    node.textContent = chosen ? ("GPU " + idx + " · " + chosen.name) : ("GPU " + idx);
  }

  function syncSegLabels() {
    var opts = document.querySelectorAll(".seg-opt");
    for (var i = 0; i < opts.length; i++) {
      opts[i].setAttribute("data-label", opts[i].textContent || "");
    }
  }

  function syncZeroChip(inputId) {
    var st = document.querySelector('[data-stepper-for="' + inputId + '"]');
    if (!st) return;
    var chipId = st.getAttribute("data-zero-chip");
    if (!chipId) return;
    var chip = $(chipId);
    var inp = $(inputId);
    if (!chip || !inp) return;
    var v = parseInt(inp.value, 10) || 0;
    chip.classList.toggle("hidden", v !== 0);
  }

  function formatFormLabel(form, net) {
    var f = String(form || "uq").toLowerCase();
    var tn = String(net || "mainnet").toLowerCase() === "testnet";
    if (f === "both" || f === "uq/eq") return tn ? "0Q/kQ" : "UQ/EQ";
    if (f === "0q/kq") return "0Q/kQ";
    if (tn) return (f === "eq" || f === "kq") ? "kQ" : "0Q";
    return (f === "eq" || f === "kq") ? "EQ" : "UQ";
  }

  function formatPrefixBase(form, net) {
    var lbl = formatFormLabel(form, net);
    return lbl.indexOf("/") >= 0 ? (lbl + " ") : lbl;
  }

  function updateRailSummary() {
    var mode = $("fMode").value || "tg-wallet";
    var form = formatFormLabel($("fForm").value);
    var dev = $("fDevice").value || "0";
    var st = currentView && currentView.status ? currentView.status : null;
    var isActive = !!(currentView && currentView.active);
    var state = (currentView && currentView.overlay_state) || (st && st.state) || (currentView && currentView.phase) || "idle";
    var isStopping = state === "stopping";

    var prim = $("heroPrimaryLine");
    if (isStopping) {
      prim.textContent = tr("hero_stopping_hint");
    } else if (isActive) {
      prim.textContent = (st && st.rate > 0) ? formatCompactRate(st.rate) : tr("hero_running_hint");
    } else {
      prim.textContent = tr("hero_idle_hint");
    }

    var devLabel = "GPU " + dev;
    var selDevs = resolveSelectedDeviceIndices();
    if (selDevs.length > 1) {
      devLabel = String(selDevs.length) + " dev";
    }
    $("heroSubText").textContent = isActive
      ? (devLabel + " · " + mode)
      : (devLabel + " · " + mode + " · " + form);
  }

  function updatePowerLabel() {
    $("powerValLabel").textContent = String(parseInt($("fPower").value, 10) || 65) + "%";
  }

  function applyTheme() {
    document.documentElement.setAttribute("data-theme", "dark");
  }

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
    var phNodes = document.querySelectorAll("[data-i18n-placeholder]");
    for (var p = 0; p < phNodes.length; p++) {
      var pk = phNodes[p].getAttribute("data-i18n-placeholder");
      if (dict[pk]) phNodes[p].setAttribute("placeholder", dict[pk]);
    }
    syncSegLabels();
  }

  async function loadLang(lang) {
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
    renderAllDevicePickers();
    renderDevicesTable();
    renderProfilesTable();
    refreshAllTargetPreviews();
    updateAdvancedSummary();
    updateBenchGpuLabel();
    updateDeviceWarning();
    updateNotifPermLabel();
    updateRailSummary();
    if (lastDoctorReport) renderDoctorChecks(lastDoctorReport);
    if (currentView) renderView(currentView);
    scheduleEstimate();
  }

  /* ==================== INFO MODAL (real UL lists, CSP-safe) ==================== */
  function openInfoModal(key) {
    $("infoModalTitle").textContent = tr("info_" + key + "_title");
    var bodyEl = $("infoModalBody");
    clearEl(bodyEl);
    var blocks = tr("info_" + key + "_body").split("\n\n");
    for (var i = 0; i < blocks.length; i++) {
      var chunk = blocks[i].trim();
      if (!chunk) continue;
      var lines = chunk.split("\n");
      var isList = lines.length > 0 && lines[0].trim().indexOf("•") === 0;
      if (isList) {
        var ul = el("ul", "info-list");
        for (var j = 0; j < lines.length; j++) {
          var line = lines[j].trim().replace(/^•\s*/, "");
          if (!line) continue;
          var li = el("li");
          var sep = line.indexOf(" — ");
          if (sep > 0) {
            li.appendChild(el("strong", "", line.slice(0, sep)));
            li.appendChild(document.createTextNode(line.slice(sep)));
          } else {
            li.textContent = line;
          }
          ul.appendChild(li);
        }
        bodyEl.appendChild(ul);
      } else {
        bodyEl.appendChild(el("p", "", chunk));
      }
    }
    openModal("infoModal");
  }

  function closeInfoModal() {
    closeModal("infoModal");
  }

  /* ==================== TABS ==================== */
  function switchTab(name) {
    closeAllDeviceMenus();
    var btns = document.querySelectorAll(".tab");
    for (var i = 0; i < btns.length; i++) {
      var on = btns[i].getAttribute("data-tab") === name;
      btns[i].classList.toggle("active", on);
      if (btns[i].getAttribute("role") === "tab") {
        btns[i].setAttribute("aria-selected", String(on));
      } else {
        btns[i].setAttribute("aria-pressed", String(on));
      }
    }
    var panels = document.querySelectorAll(".tab-panel");
    for (var j = 0; j < panels.length; j++) {
      panels[j].classList.toggle("hidden", panels[j].id !== "tab-" + name);
    }
    if (name === "history") loadJobs();
    if (name === "diagnostics") { loadDevices(false); renderProfilesTable(); updateBenchGpuLabel(); }
    if (name === "logs") refreshLogs();
  }

  /* ==================== SHARED CUSTOM GPU DEVICE PICKERS ==================== */
  function closeAllDeviceMenus() {
    var pickers = document.querySelectorAll("[data-device-picker]");
    for (var i = 0; i < pickers.length; i++) {
      var menu = pickers[i].querySelector(".device-menu");
      var btn = pickers[i].querySelector(".device-trigger");
      if (menu) { menu.classList.add("hidden"); menu.classList.remove("drop-up"); }
      if (btn) btn.setAttribute("aria-expanded", "false");
    }
  }

  function selectDeviceFor(inputId, idx) {
    var inp = $(inputId);
    if (!inp) return;
    inp.value = String(idx);
    renderDevicePicker(inputId);
    closeAllDeviceMenus();
    if (inputId === "fDevice") {
      selectedDeviceKeys = [];
      renderMultiDeviceSelector();
      renderDevicesTable();
      updateDeviceWarning();
      updateBenchGpuLabel();
      updateRailSummary();
      scheduleEstimate();
      if (currentSettings) saveSettings(true);
    } else if (inputId === "sDevice") {
      if (currentSettings) saveSettings(true);
    }
  }

  function renderDevicePicker(inputId) {
    var wrap = document.querySelector('[data-device-picker="' + inputId + '"]');
    if (!wrap) return;
    var inp = $(inputId);
    var curIdx = parseInt(inp.value, 10);
    if (isNaN(curIdx)) curIdx = desiredDevice || 0;

    var chosen = null;
    for (var i = 0; i < currentDevices.length; i++) {
      if (currentDevices[i].index === curIdx) { chosen = currentDevices[i]; break; }
    }
    if (!chosen && currentDevices.length > 0 && inputId === "fDevice") {
      chosen = currentDevices[0];
      curIdx = chosen.index;
      inp.value = String(curIdx);
    }

    var badge = wrap.querySelector(".device-idx-badge");
    var nameEl = wrap.querySelector(".device-trigger-name");
    var cuEl = wrap.querySelector(".device-trigger .chip");
    badge.textContent = String(curIdx);
    nameEl.textContent = chosen ? chosen.name : tr("device_default");
    if (chosen && chosen.compute_units > 0) {
      cuEl.textContent = String(chosen.compute_units) + " CU";
      cuEl.classList.remove("hidden");
    } else {
      cuEl.textContent = "";
      cuEl.classList.add("hidden");
    }

    var menu = wrap.querySelector(".device-menu");
    clearEl(menu);
    var list = currentDevices.length ? currentDevices : [{ index: 0, name: tr("device_default"), compute_units: 0 }];
    for (var j = 0; j < list.length; j++) {
      (function (d) {
        var isSel = d.index === curIdx;
        var opt = el("button", "device-opt" + (isSel ? " selected" : ""));
        opt.type = "button";
        opt.setAttribute("role", "option");
        opt.setAttribute("aria-selected", String(isSel));
        opt.appendChild(el("span", "device-idx-badge tabular", String(d.index)));
        opt.appendChild(el("span", "device-trigger-name", d.name));
        if (d.compute_units > 0) opt.appendChild(el("span", "chip", String(d.compute_units) + " CU"));
        if (isSel) opt.appendChild(svgIcon("ic-check", "ic ic-sm device-opt-check"));
        opt.addEventListener("click", function () { selectDeviceFor(inputId, d.index); });
        menu.appendChild(opt);
      })(list[j]);
    }
  }

  var selectedDeviceKeys = [];

  function resolveSelectedDeviceIndices() {
    if (!selectedDeviceKeys.length || !currentDevices.length) return [];
    var out = [];
    for (var i = 0; i < currentDevices.length; i++) {
      var d = currentDevices[i];
      if (d.device_key && selectedDeviceKeys.indexOf(d.device_key) >= 0) {
        out.push(d.index);
      }
    }
    return out;
  }

  function deviceSupportsBackend(dev, be) {
    if (!be || be === "auto") return true;
    if (!dev) return false;
    if (dev.backends && dev.backends.length) {
      return dev.backends.indexOf(be) >= 0;
    }
    return dev.backend === be;
  }

  function ensureBackendCompatibleWithSelectedDevices(silent) {
    var selIdxs = resolveSelectedDeviceIndices();
    if (selIdxs.length < 2) return false;
    var beEl = $("fBackend");
    if (!beEl) return false;
    var curBe = beEl.value || "auto";
    if (curBe === "auto") return false;
    for (var k = 0; k < selIdxs.length; k++) {
      for (var i = 0; i < currentDevices.length; i++) {
        if (currentDevices[i].index === selIdxs[k]) {
          if (!deviceSupportsBackend(currentDevices[i], curBe)) {
            beEl.value = "auto";
            syncSegControls("fBackend");
            if ($("sBackend") && $("sBackend").value === curBe) {
              $("sBackend").value = "auto";
              syncSegControls("sBackend");
            }
            updateRailSummary();
            if (!silent) showOk(tr("warn_backend_auto_mixed"));
            return true;
          }
          break;
        }
      }
    }
    return false;
  }

  function renderMultiDeviceSelector() {
    var row = $("fDevicesRow");
    var box = $("fDevicesPills");
    if (!row || !box) return;
    clearEl(box);
    if (currentDevices.length < 2) {
      row.classList.add("hidden");
      return;
    }
    row.classList.remove("hidden");
    for (var i = 0; i < currentDevices.length; i++) {
      (function (d) {
        var isOn = d.device_key && selectedDeviceKeys.indexOf(d.device_key) >= 0;
        var btn = el("button", "multi-dev-pill" + (isOn ? " active" : ""));
        btn.type = "button";
        btn.setAttribute("aria-pressed", isOn ? "true" : "false");
        btn.appendChild(el("span", "tabular", "#" + String(d.index)));
        btn.appendChild(el("span", "", d.name));
        if (d.warning === "low_cu_igpu") {
          btn.appendChild(el("span", "chip warn", tr("device_warn_low_cu")));
        }
        btn.addEventListener("click", function () {
          if (!d.device_key) return;
          var pos = selectedDeviceKeys.indexOf(d.device_key);
          if (pos >= 0) {
            selectedDeviceKeys.splice(pos, 1);
          } else {
            selectedDeviceKeys.push(d.device_key);
          }
          var idxs = resolveSelectedDeviceIndices();
          if (idxs.length >= 1) {
            $("fDevice").value = String(idxs[0]);
            renderDevicePicker("fDevice");
          }
          ensureBackendCompatibleWithSelectedDevices();
          renderMultiDeviceSelector();
          updateDeviceWarning();
          scheduleEstimate();
          if (currentSettings) saveSettings(true);
        });
        box.appendChild(btn);
      })(currentDevices[i]);
    }
  }

  function renderAllDevicePickers() {
    renderDevicePicker("fDevice");
    renderDevicePicker("sDevice");
    renderMultiDeviceSelector();
  }

  async function loadDevices(forceRefresh) {
    try {
      var data = await api("GET", "/api/v1/devices" + (forceRefresh ? "?refresh=1" : ""));
      currentDevices = data.devices || [];
      ensureBackendCompatibleWithSelectedDevices(true);
      renderAllDevicePickers();
      renderDevicesTable();
      updateDeviceWarning();
      updateRailSummary();
    } catch (e) {
      renderDevicesTable(e.message);
    }
  }

  function updateDeviceWarning() {
    var warn = $("deviceWarn");
    var selIdxs = resolveSelectedDeviceIndices();
    var checkList = selIdxs.length > 0 ? selIdxs : [parseInt($("fDevice").value, 10) || 0];
    var lowDev = null;
    var hasFastDgpu = false;
    var hasCpu = false;
    for (var k = 0; k < checkList.length; k++) {
      for (var i = 0; i < currentDevices.length; i++) {
        var dev = currentDevices[i];
        if (dev.index === checkList[k]) {
          var isCpu = dev.kind === "cpu" || dev.type === "cpu";
          if (isCpu) hasCpu = true;
          else if ((dev.kind === "dgpu" || dev.type === "dgpu") && dev.compute_units >= 20) hasFastDgpu = true;
          if (!isCpu && dev.compute_units > 0 && dev.compute_units <= 2 && !lowDev) {
            lowDev = dev;
          }
          break;
        }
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

  function renderDevicesTable(errMsg) {
    var box = $("devicesList");
    clearEl(box);
    if (errMsg) {
      box.appendChild(el("div", "banner error", errMsg));
      return;
    }
    if (!currentDevices.length) {
      box.appendChild(makeEmptyState("ic-gpu", "empty_devices_title", "empty_devices_sub"));
      return;
    }
    var selectedIdx = parseInt($("fDevice").value, 10) || 0;
    var listEl = el("div", "grouped-list");
    for (var i = 0; i < currentDevices.length; i++) {
      (function (d) {
        var isSel = d.index === selectedIdx;
        var row = el("div", "grouped-item clickable" + (isSel ? " selected" : ""));
        row.addEventListener("click", function () { selectDeviceFor("fDevice", d.index); });

        var left = el("div", "row-left");
        left.appendChild(el("div", "row-icon-badge tabular" + (d.compute_units > 2 ? " ok" : " warn"), String(d.index)));
        var txt = el("div", "row-text");
        var title = el("div", "row-title");
        title.appendChild(el("span", "", d.name));
        title.appendChild(el("span", "chip", String(d.compute_units) + " CU"));
        if (d.backends && d.backends.length) {
          title.appendChild(el("span", "chip quiet", d.backends.join(" / ").toUpperCase()));
        } else if (d.backend) {
          title.appendChild(el("span", "chip quiet", String(d.backend).toUpperCase()));
        }
        if (d.warning === "low_cu_igpu") {
          title.appendChild(el("span", "chip warn", tr("device_warn_low_cu")));
        }
        txt.appendChild(title);
        var sub = el("div", "row-sub");
        sub.appendChild(document.createTextNode((d.version || "OpenCL") + " · "));
        var keySpan = el("span", "mono", shortenKey(d.device_key || ""));
        if (d.device_key) keySpan.title = d.device_key;
        sub.appendChild(keySpan);
        txt.appendChild(sub);
        left.appendChild(txt);
        row.appendChild(left);

        if (isSel) {
          var right = el("div", "row-right");
          right.appendChild(el("span", "chip accent", tr("device_selected")));
          right.appendChild(svgIcon("ic-check", "ic ic-sm selected-check"));
          row.appendChild(right);
        }
        listEl.appendChild(row);
      })(currentDevices[i]);
    }
    box.appendChild(listEl);
  }

  /* ==================== TARGETS COMPOSER V2 (Ultra-compact 2x2) ==================== */
  var MAX_EXPAND_VARIANTS = 64;

  function defaultTarget(idx) {
    return {
      label: idx === 0 ? "HELLO" : ("t" + (idx + 1)),
      prefixes: "",
      suffixes: idx === 0 ? "HELLO" : "",
      match: "and",
      count: 1,
      ignore_case: false,
      all_patterns: false,
      variantOverrides: {}
    };
  }

  function isB64CharCode(c) {
    return (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || (c >= 48 && c <= 57) || c === 45 || c === 95;
  }

  function parsePatternTokens(pat, ignoreCase) {
    var slots = [];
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
        i = close + 1;
      } else {
        if (!pushChar(pat[i])) return { ok: false };
        i++;
      }
      slots.push(choices);
      total = Math.min(total * choices.length, 1e9);
    }
    if (!slots.length) return { ok: false };
    return { ok: true, slots: slots, total: total };
  }

  function expandPatternList(rawList, ignoreCase, maxVariants) {
    var parsed = [];
    var rawTotal = 0;
    for (var i = 0; i < rawList.length; i++) {
      var p = parsePatternTokens(rawList[i], ignoreCase);
      if (!p.ok) return { ok: false, overflow: false, total: 0, items: [] };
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
    var prefs = splitPatterns(target.prefixes);
    var sufs = splitPatterns(target.suffixes);
    var ic = !!target.ignore_case;
    var match = target.match || "and";
    var hasMask = /[\[\],]/.test(String(target.prefixes || "")) || /[\[\],]/.test(String(target.suffixes || ""));

    if (!prefs.length && !sufs.length) {
      return { ok: true, overflow: false, total: 0, hasMask: false, variants: [] };
    }
    var pExp = prefs.length ? expandPatternList(prefs, ic, MAX_EXPAND_VARIANTS) : { ok: true, overflow: false, total: 0, items: [] };
    var sExp = sufs.length ? expandPatternList(sufs, ic, MAX_EXPAND_VARIANTS) : { ok: true, overflow: false, total: 0, items: [] };
    if (!pExp.ok || !sExp.ok) {
      return { ok: false, overflow: false, total: 0, hasMask: hasMask, variants: [] };
    }

    if (prefs.length && !sufs.length) {
      if (pExp.overflow) return { ok: true, overflow: true, total: pExp.total, hasMask: hasMask, variants: [] };
      var pv = [];
      for (var i = 0; i < pExp.items.length; i++) {
        pv.push({ key: variantKey("prefix", pExp.items[i], "", ic), kind: "prefix", prefix: pExp.items[i], suffix: "" });
      }
      return { ok: true, overflow: false, total: pv.length, hasMask: hasMask, variants: pv };
    }

    if (!prefs.length && sufs.length) {
      if (sExp.overflow) return { ok: true, overflow: true, total: sExp.total, hasMask: hasMask, variants: [] };
      var sv = [];
      for (var j = 0; j < sExp.items.length; j++) {
        sv.push({ key: variantKey("suffix", "", sExp.items[j], ic), kind: "suffix", prefix: "", suffix: sExp.items[j] });
      }
      return { ok: true, overflow: false, total: sv.length, hasMask: hasMask, variants: sv };
    }

    // Both prefix and suffix are present
    if (match === "and") {
      if (pExp.overflow || sExp.overflow || pExp.items.length * sExp.items.length > MAX_EXPAND_VARIANTS) {
        var estTotal = Math.min((pExp.overflow ? pExp.total : pExp.items.length) * (sExp.overflow ? sExp.total : sExp.items.length), 1e9);
        return { ok: true, overflow: true, total: estTotal, hasMask: hasMask, variants: [] };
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
      return { ok: true, overflow: false, total: bv.length, hasMask: hasMask, variants: bv };
    }

    // match === "or"
    if (pExp.overflow || sExp.overflow || pExp.items.length + sExp.items.length > MAX_EXPAND_VARIANTS) {
      var orTotal = Math.min((pExp.overflow ? pExp.total : pExp.items.length) + (sExp.overflow ? sExp.total : sExp.items.length), 1e9);
      return { ok: true, overflow: true, total: orTotal, hasMask: hasMask, variants: [] };
    }
    var uv = [];
    for (var up = 0; up < pExp.items.length; up++) {
      uv.push({ key: variantKey("prefix", pExp.items[up], "", ic), kind: "prefix", prefix: pExp.items[up], suffix: "" });
    }
    for (var us = 0; us < sExp.items.length; us++) {
      uv.push({ key: variantKey("suffix", "", sExp.items[us], ic), kind: "suffix", prefix: "", suffix: sExp.items[us] });
    }
    return { ok: true, overflow: false, total: uv.length, hasMask: hasMask, variants: uv };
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
    if (!cur.muted && cur.count === null) {
      delete target.variantOverrides[key];
    } else {
      target.variantOverrides[key] = cur;
    }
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

  function makeSwitch(checked, onChange) {
    var wrap = el("label", "switch");
    var cb = el("input");
    cb.type = "checkbox";
    cb.checked = !!checked;
    cb.addEventListener("change", function () { onChange(cb.checked); });
    wrap.appendChild(cb);
    wrap.appendChild(el("span", "switch-track"));
    return wrap;
  }

  function makeStepper(value, min, max, step, ariaKey, onChange) {
    var st = el("div", "stepper");
    var dec = el("button", "stepper-btn", "−");
    dec.type = "button";
    dec.setAttribute("data-i18n-aria", "aria_dec");
    dec.setAttribute("aria-label", tr("aria_dec"));
    var inp = el("input", "stepper-input tabular");
    inp.type = "number";
    inp.min = String(min);
    inp.max = String(max);
    inp.value = String(value);
    inp.setAttribute("data-i18n-aria", ariaKey);
    inp.setAttribute("aria-label", tr(ariaKey));
    var inc = el("button", "stepper-btn", "+");
    inc.type = "button";
    inc.setAttribute("data-i18n-aria", "aria_inc");
    inc.setAttribute("aria-label", tr("aria_inc"));

    function commit(v) {
      var n = parseInt(v, 10);
      if (isNaN(n) || n < min) n = min;
      if (n > max) n = max;
      inp.value = String(n);
      onChange(n);
    }
    dec.addEventListener("click", function () { commit((parseInt(inp.value, 10) || min) - step); });
    inc.addEventListener("click", function () { commit((parseInt(inp.value, 10) || min) + step); });
    inp.addEventListener("input", function () {
      var n = parseInt(inp.value, 10);
      if (!isNaN(n) && n >= min && n <= max) onChange(n);
    });
    inp.addEventListener("blur", function () { commit(inp.value); });

    st.appendChild(dec);
    st.appendChild(inp);
    st.appendChild(inc);
    return st;
  }

  function fillAddressPreview(codeNode, target) {
    clearEl(codeNode);
    var formTag = formatPrefixBase($("fForm").value);
    var pref = splitPatterns(target.prefixes)[0] || "";
    var suf = splitPatterns(target.suffixes)[0] || "";
    codeNode.appendChild(el("span", "base", formTag));
    if (pref) codeNode.appendChild(el("span", "hl", pref));
    var dotsLen = Math.max(8, 36 - pref.length - suf.length);
    var dots = "";
    for (var k = 0; k < dotsLen; k++) dots += "\u00B7";
    codeNode.appendChild(document.createTextNode(dots));
    if (suf) codeNode.appendChild(el("span", "hl", suf));
  }

  function fillVariantPattern(node, v) {
    clearEl(node);
    var formTag = formatPrefixBase($("fForm").value);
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

  function makeTargetPatPill(specTarget, formTag, prefixLabel) {
    var prefs = (specTarget && specTarget.prefixes) ? specTarget.prefixes : [];
    var sufs = (specTarget && specTarget.suffixes) ? specTarget.suffixes : [];
    var pill = el("span", "pat-pill");
    if (prefixLabel) {
      pill.appendChild(document.createTextNode(prefixLabel + ": "));
    }
    var p0 = prefs[0] || "";
    var s0 = sufs[0] || "";
    var formPref = formatPrefixBase(formTag);
    if (p0) {
      pill.appendChild(el("span", "base", formPref));
      pill.appendChild(el("span", "hl", p0));
    }
    pill.appendChild(document.createTextNode("\u00B7\u00B7\u00B7"));
    if (s0) {
      pill.appendChild(el("span", "hl", s0));
    }
    var fullParts = [];
    if (prefs.length) fullParts.push(formPref + prefs.join(", "));
    if (sufs.length) fullParts.push("\u2026" + sufs.join(", "));
    if (fullParts.length) pill.title = fullParts.join("  |  ");
    return pill;
  }

  function renderTargetVariants(container, target) {
    clearEl(container);
    var exp = expandTargetVariants(target);
    if (!exp.ok || (!exp.overflow && exp.variants.length <= 1 && !exp.hasMask)) {
      container.classList.add("hidden");
      return;
    }
    container.classList.remove("hidden");

    var head = el("div", "variants-head");
    var headLeft = el("div", "variants-head-left");
    headLeft.appendChild(el("span", "variants-title", tr("variants_title")));

    if (exp.overflow) {
      headLeft.appendChild(el("span", "chip tabular", formatNumber(exp.total)));
      if (target.ignore_case) {
        headLeft.appendChild(el("span", "chip", tr("variants_case_merged")));
      }
      head.appendChild(headLeft);
      container.appendChild(head);
      container.appendChild(el("div", "variants-overflow-note", tr("variants_overflow", { n: formatNumber(exp.total) })));
      return;
    }

    var activeCount = 0;
    for (var i = 0; i < exp.variants.length; i++) {
      var ov0 = getVariantOverride(target, exp.variants[i].key);
      if (!ov0 || (!ov0.muted && ov0.count !== 0)) activeCount++;
    }
    var countText = activeCount === exp.variants.length
      ? String(exp.variants.length)
      : (String(activeCount) + " / " + String(exp.variants.length));
    headLeft.appendChild(el("span", "chip tabular" + (activeCount > 0 ? " accent" : " danger"), countText));
    if (target.ignore_case) {
      headLeft.appendChild(el("span", "chip", tr("variants_case_merged")));
    }
    head.appendChild(headLeft);
    if (activeCount === 0) {
      head.appendChild(el("span", "chip danger", tr("variants_all_muted")));
    }
    container.appendChild(head);

    var baseCount = (target.count && target.count > 0) ? target.count : 1;
    var list = el("div", "grouped-list variants-list");
    for (var j = 0; j < exp.variants.length; j++) {
      (function (v) {
        var ov = getVariantOverride(target, v.key);
        var isMuted = !!(ov && (ov.muted || ov.count === 0));
        var effCount = isMuted ? 0 : ((ov && ov.count != null && ov.count > 0) ? ov.count : baseCount);
        var isCustomCount = !isMuted && !!(ov && ov.count != null && ov.count !== baseCount);

        var row = el("div", "variant-row" + (isMuted ? " is-muted" : ""));
        var patEl = el("div", "variant-pattern mono");
        fillVariantPattern(patEl, v);
        row.appendChild(patEl);

        var ctrls = el("div", "variant-controls");
        var st = makeStepper(effCount, 0, 10000, 1, "aria_variant_count", function (n) {
          if (n === 0) {
            setVariantOverride(target, v.key, { muted: true, count: 0 });
            renderTargetVariants(container, target);
          } else {
            var wasMuted = isMuted;
            setVariantOverride(target, v.key, { muted: false, count: n === baseCount ? null : n });
            if (wasMuted) {
              renderTargetVariants(container, target);
            } else {
              st.classList.toggle("is-custom", n !== baseCount);
              st.classList.remove("is-zero");
            }
          }
          scheduleEstimate();
        });
        st.classList.add("compact");
        if (isCustomCount) st.classList.add("is-custom");
        if (isMuted) st.classList.add("is-zero");
        ctrls.appendChild(st);

        var muteBtn = el("button", "variant-mute-btn");
        muteBtn.type = "button";
        muteBtn.setAttribute("aria-pressed", String(isMuted));
        var ariaKey = isMuted ? "aria_unmute_variant" : "aria_mute_variant";
        muteBtn.setAttribute("aria-label", tr(ariaKey));
        muteBtn.title = tr(ariaKey);
        muteBtn.appendChild(svgIcon(isMuted ? "ic-eye-off" : "ic-eye", "ic ic-sm"));
        muteBtn.addEventListener("click", function () {
          if (isMuted) {
            setVariantOverride(target, v.key, { muted: false, count: null });
          } else {
            setVariantOverride(target, v.key, { muted: true, count: 0 });
          }
          renderTargetVariants(container, target);
          scheduleEstimate();
        });
        ctrls.appendChild(muteBtn);

        row.appendChild(ctrls);
        list.appendChild(row);
      })(exp.variants[j]);
    }
    container.appendChild(list);
  }

  function refreshAllTargetPreviews() {
    var formTag = formatFormLabel($("fForm").value);
    var tags = document.querySelectorAll("[data-prefix-form-tag]");
    for (var i = 0; i < tags.length; i++) tags[i].textContent = formTag;
    var previews = document.querySelectorAll("[data-target-preview-idx]");
    for (var j = 0; j < previews.length; j++) {
      var idx = parseInt(previews[j].getAttribute("data-target-preview-idx"), 10);
      if (targetsState[idx]) fillAddressPreview(previews[j], targetsState[idx]);
    }
    var varBoxes = document.querySelectorAll("[data-target-variants-idx]");
    for (var k = 0; k < varBoxes.length; k++) {
      var vidx = parseInt(varBoxes[k].getAttribute("data-target-variants-idx"), 10);
      if (targetsState[vidx]) renderTargetVariants(varBoxes[k], targetsState[vidx]);
    }
  }

  function renderTargets() {
    var wrap = $("targetsList");
    clearEl(wrap);
    var formTag = formatFormLabel($("fForm").value);

    for (var i = 0; i < targetsState.length; i++) {
      (function (idx) {
        var t = targetsState[idx];
        var blk = el("div", "target-block");

        // Header: #idx chip + inline name input + (i) + inline address preview + Remove button
        var head = el("div", "target-head");
        var headLeft = el("div", "target-head-left");
        headLeft.appendChild(el("span", "chip accent tabular", "#" + (idx + 1)));
        var inpLabel = el("input", "target-name-inline");
        inpLabel.type = "text";
        inpLabel.value = t.label;
        inpLabel.setAttribute("data-i18n-placeholder", "target_label_ph");
        inpLabel.setAttribute("placeholder", tr("target_label_ph"));
        inpLabel.setAttribute("data-i18n-aria", "target_label");
        inpLabel.setAttribute("aria-label", tr("target_label"));
        inpLabel.addEventListener("input", function () {
          t.label = inpLabel.value;
          scheduleEstimate();
        });
        headLeft.appendChild(inpLabel);
        var prevCode = el("span", "target-inline-preview");
        prevCode.setAttribute("data-target-preview-idx", String(idx));
        fillAddressPreview(prevCode, t);
        headLeft.appendChild(prevCode);
        head.appendChild(headLeft);

        if (targetsState.length > 1) {
          var rm = el("button", "btn sm danger", tr("btn_remove_target"));
          rm.type = "button";
          rm.setAttribute("data-i18n", "btn_remove_target");
          rm.addEventListener("click", function () {
            targetsState.splice(idx, 1);
            renderTargets();
            scheduleEstimate();
          });
          head.appendChild(rm);
        }
        blk.appendChild(head);

        // 2-col Pattern Composer: Prefix (with UQ/EQ tag) + Suffix (with … tag)
        var patGrid = el("div", "pattern-grid");

        var prefCol = el("div", "pattern-col");
        var prefLbl = el("span", "pattern-col-label");
        var prefSpan = el("span", "", tr("target_prefixes"));
        prefSpan.setAttribute("data-i18n", "target_prefixes");
        prefLbl.appendChild(prefSpan);
        prefLbl.appendChild(makeInfoBtn("target_prefixes"));
        prefCol.appendChild(prefLbl);

        var prefWrap = el("div", "affix-input");
        var prefTag = el("span", "affix-tag", formTag);
        prefTag.setAttribute("data-prefix-form-tag", "1");
        var inpPref = el("input", "affix-field");
        inpPref.type = "text";
        inpPref.value = t.prefixes;
        inpPref.placeholder = "A–D…";
        prefWrap.appendChild(prefTag);
        prefWrap.appendChild(inpPref);
        prefCol.appendChild(prefWrap);
        patGrid.appendChild(prefCol);

        var sufCol = el("div", "pattern-col");
        var sufLbl = el("span", "pattern-col-label");
        var sufSpan = el("span", "", tr("target_suffixes"));
        sufSpan.setAttribute("data-i18n", "target_suffixes");
        sufLbl.appendChild(sufSpan);
        sufLbl.appendChild(makeInfoBtn("target_suffixes"));
        sufCol.appendChild(sufLbl);

        var sufWrap = el("div", "affix-input");
        sufWrap.appendChild(el("span", "affix-tag", "\u2026"));
        var inpSuf = el("input", "affix-field");
        inpSuf.type = "text";
        inpSuf.value = t.suffixes;
        inpSuf.placeholder = "VIBE,DOGS,_777,----";
        sufWrap.appendChild(inpSuf);
        sufCol.appendChild(sufWrap);
        patGrid.appendChild(sufCol);

        blk.appendChild(patGrid);

        // Compact 2x2 options grid
        var optsGrid = el("div", "target-opts-grid");

        function makeOptRow(labelKey, infoKey, controlNode) {
          var r = el("div", "inline-opt-row");
          var nr = el("span", "setting-name-row");
          var sp = el("span", "setting-name", tr(labelKey));
          sp.setAttribute("data-i18n", labelKey);
          nr.appendChild(sp);
          if (infoKey) nr.appendChild(makeInfoBtn(infoKey));
          r.appendChild(nr);
          r.appendChild(controlNode);
          return r;
        }

        // 1. Count stepper
        var variantsBox = el("div", "variants-section hidden");
        variantsBox.setAttribute("data-target-variants-idx", String(idx));

        var countRow = makeOptRow("target_count", null,
          makeStepper(t.count || 1, 1, 10000, 1, "target_count", function (n) {
            t.count = n;
            renderTargetVariants(variantsBox, t);
            scheduleEstimate();
          }));
        optsGrid.appendChild(countRow);

        // 2. Ignore case switch
        var icRow = makeOptRow("target_ignore_case", null,
          makeSwitch(t.ignore_case, function (v) {
            t.ignore_case = v;
            renderTargetVariants(variantsBox, t);
            scheduleEstimate();
          }));
        optsGrid.appendChild(icRow);

        // 3. Match rule (and / or)
        var seg = el("div", "seg-control");
        var segBtns = [];
        ["and", "or"].forEach(function (val) {
          var b = el("button", "seg-opt" + ((t.match || "and") === val ? " active" : ""), val);
          b.type = "button";
          b.setAttribute("data-label", val);
          b.addEventListener("click", function () {
            t.match = val;
            for (var k = 0; k < segBtns.length; k++) segBtns[k].classList.toggle("active", segBtns[k] === b);
            renderTargetVariants(variantsBox, t);
            scheduleEstimate();
          });
          segBtns.push(b);
          seg.appendChild(b);
        });
        var matchRow = makeOptRow("target_match", "target_match", seg);
        optsGrid.appendChild(matchRow);

        // 4. All patterns switch
        var allRow = makeOptRow("target_all_patterns", "target_all_patterns",
          makeSwitch(t.all_patterns, function (v) {
            t.all_patterns = v;
            scheduleEstimate();
          }));
        optsGrid.appendChild(allRow);

        function syncDimming() {
          var prefs = splitPatterns(t.prefixes);
          var sufs = splitPatterns(t.suffixes);
          matchRow.classList.toggle("dimmed", !(prefs.length > 0 && sufs.length > 0));
          allRow.classList.toggle("dimmed", (prefs.length + sufs.length) <= 1);
        }
        syncDimming();

        inpPref.addEventListener("input", function () {
          t.prefixes = inpPref.value;
          fillAddressPreview(prevCode, t);
          syncDimming();
          renderTargetVariants(variantsBox, t);
          scheduleEstimate();
        });
        inpSuf.addEventListener("input", function () {
          t.suffixes = inpSuf.value;
          fillAddressPreview(prevCode, t);
          syncDimming();
          renderTargetVariants(variantsBox, t);
          scheduleEstimate();
        });

        blk.appendChild(optsGrid);
        renderTargetVariants(variantsBox, t);
        blk.appendChild(variantsBox);
        wrap.appendChild(blk);
      })(i);
    }
  }

  function sanitizeTargetLabel(raw, fallback) {
    var s = String(raw || "").trim().replace(/[^A-Za-z0-9_-]+/g, "_").replace(/^-+/, "");
    return s || fallback;
  }

  function buildSpec() {
    var targets = [];
    var meta = [];
    for (var i = 0; i < targetsState.length; i++) {
      var t = targetsState[i];
      var prefs = splitPatterns(t.prefixes);
      var sufs = splitPatterns(t.suffixes);
      if (!prefs.length && !sufs.length) continue;
      var baseLabel = sanitizeTargetLabel(t.label, "t" + (i + 1));
      var baseCount = (t.count && t.count > 0) ? t.count : 1;

      var exp = expandTargetVariants(t);
      var hasOverrides = false;
      if (exp.ok && !exp.overflow && exp.variants.length > 0) {
        for (var vi = 0; vi < exp.variants.length; vi++) {
          var ov = getVariantOverride(t, exp.variants[vi].key);
          if (ov && (ov.muted || ov.count === 0 || (ov.count != null && ov.count !== baseCount))) {
            hasOverrides = true;
            break;
          }
        }
      }

      if (!hasOverrides) {
        targets.push({
          label: baseLabel,
          prefixes: prefs,
          suffixes: sufs,
          match: t.match || "and",
          count: baseCount,
          ignore_case: !!t.ignore_case,
          all_patterns: !!t.all_patterns
        });
        meta.push({ parentLabel: baseLabel, prefixes: prefs, suffixes: sufs, count: baseCount, isCustomCount: false });
        continue;
      }

      // Filter active (unmuted) variants and inspect custom counts
      var active = [];
      var hasCustomCount = false;
      for (var ai = 0; ai < exp.variants.length; ai++) {
        var av = exp.variants[ai];
        var aov = getVariantOverride(t, av.key);
        if (aov && (aov.muted || aov.count === 0)) continue;
        var ec = (aov && aov.count != null && aov.count > 0) ? aov.count : baseCount;
        if (ec !== baseCount) hasCustomCount = true;
        active.push({ v: av, count: ec, isCustom: ec !== baseCount });
      }
      if (!active.length) continue;

      if (!hasCustomCount && !t.all_patterns) {
        // Preserve single-target "any of these" semantics whenever representable as 1 TargetSpec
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
        if (canCollapse) {
          targets.push({
            label: baseLabel,
            prefixes: ap,
            suffixes: as,
            match: hasBothKind ? "and" : (t.match || "or"),
            count: baseCount,
            ignore_case: !!t.ignore_case,
            all_patterns: false
          });
          meta.push({ parentLabel: baseLabel, prefixes: ap, suffixes: as, count: baseCount, isCustomCount: false });
          continue;
        }
      }

      // Emit individual TargetSpecs for custom counts or non-rectangular (prefix AND suffix) subsets
      for (var ei = 0; ei < active.length; ei++) {
        var ev = active[ei].v;
        var elabel = active.length === 1 ? baseLabel : (baseLabel + "_" + (ei + 1));
        var ep = ev.prefix ? [ev.prefix] : [];
        var es = ev.suffix ? [ev.suffix] : [];
        targets.push({
          label: elabel,
          prefixes: ep,
          suffixes: es,
          match: ev.kind === "both" ? "and" : "or",
          count: active[ei].count,
          ignore_case: !!t.ignore_case,
          all_patterns: false
        });
        meta.push({ parentLabel: baseLabel, prefixes: ep, suffixes: es, count: active[ei].count, isCustomCount: active[ei].isCustom });
      }
    }
    lastSpecMeta = meta;
    var tries = parseInt($("fTries").value, 10) || 0;
    var stopAfter = parseInt($("fStopAfter").value, 10) || 0;
    var selIdxs = resolveSelectedDeviceIndices();
    var primaryDev = selIdxs.length > 0 ? selIdxs[0] : (parseInt($("fDevice").value, 10) || 0);
    var specObj = {
      mode: $("fMode").value,
      form: $("fForm").value,
      net: "mainnet",
      power: parseInt($("fPower").value, 10) || 65,
      threads: parseInt($("fThreads").value, 10) || 0,
      device: primaryDev,
      backend: $("fBackend") ? $("fBackend").value : "auto",
      verify: true,
      tries: tries > 0 ? tries : 0,
      stop_after: stopAfter > 0 ? stopAfter : 0,
      lang: currentLang,
      targets: targets
    };
    if (selIdxs.length > 1) specObj.devices = selIdxs;
    return specObj;
  }

  /* ==================== LIVE ESTIMATE CAPSULE V2 (350ms DEBOUNCE) ==================== */
  function scheduleEstimate() {
    if (estimateTimer) clearTimeout(estimateTimer);
    estimateTimer = setTimeout(runEstimate, 350);
  }

  async function runEstimate() {
    var box = $("estimateBox");
    var details = $("estimateDetails");
    var spec = buildSpec();
    var metaSnap = lastSpecMeta.slice();
    if (!spec.targets.length) {
      clearEl(box);
      box.classList.add("muted");
      box.classList.remove("clickable", "open");
      box.onclick = null;
      box.textContent = tr("estimate_waiting");
      clearEl(details);
      details.classList.add("hidden");
      return;
    }
    var seq = ++estimateSeq;
    try {
      var res = await api("POST", "/api/v1/pattern-info", spec);
      if (seq !== estimateSeq) return;
      renderEstimate(res, metaSnap);
    } catch (e) {
      if (seq !== estimateSeq) return;
      clearEl(box);
      box.classList.remove("muted", "clickable", "open");
      box.onclick = null;
      box.appendChild(el("span", "chip danger", e.message));
      clearEl(details);
      details.classList.add("hidden");
    }
  }

  function renderEstimate(res, metaSnap) {
    var box = $("estimateBox");
    var details = $("estimateDetails");
    clearEl(box);
    clearEl(details);
    box.classList.remove("muted");

    var tlist = res.targets || [];
    var hasImpossible = false;
    for (var i = 0; i < tlist.length; i++) {
      if (!tlist[i].possible) hasImpossible = true;
    }

    var est = res.estimate || { quality: "unknown" };

    // Item 1: Average time
    var timeItem = el("span", "est-item");
    timeItem.appendChild(el("span", "muted", tr("estimate_expected_time") + ":"));
    if (res.combined_expected === null || res.combined_expected === undefined) {
      timeItem.appendChild(el("span", "muted", EM_DASH));
    } else if (est.quality !== "unknown" && est.expected_seconds) {
      timeItem.appendChild(el("span", "est-val accent", "~" + formatDuration(est.expected_seconds)));
    } else {
      timeItem.appendChild(el("span", "muted", tr("estimate_unknown_speed")));
    }
    box.appendChild(timeItem);

    // Item 2: Expected phrases (compact with exact tooltip)
    if (res.combined_expected) {
      var phrItem = el("span", "est-item");
      phrItem.appendChild(el("span", "muted", tr("estimate_expected_phrases") + ":"));
      var phrVal = el("span", "est-val", "~" + formatCompactCount(res.combined_expected));
      phrVal.title = formatNumber(res.combined_expected) + " " + tr("unit_phrases");
      phrItem.appendChild(phrVal);
      box.appendChild(phrItem);
    }

    // Item 3: Speed profile (only when known)
    if (est.quality !== "unknown" && est.rate > 0) {
      var profItem = el("span", "est-item");
      profItem.appendChild(el("span", "muted", tr("estimate_profile_short") + ":"));
      profItem.appendChild(el("span", "est-val", formatCompactRate(est.rate)));
      var qKey = "estimate_quality_" + est.quality;
      profItem.appendChild(el("span", "muted", "(" + tr(qKey) + ")"));
      box.appendChild(profItem);
    }

    // Collapsible breakdown (V2): click capsule to expand/collapse real patterns (no HELLO_1 / HELLO_2)
    var canExpand = tlist.length >= 2 || hasImpossible;
    if (canExpand) {
      var formTag = formatFormLabel($("fForm").value);
      if (hasImpossible) estimateOpen = true;

      var toggleItem = el("span", "est-item");
      var isSingleCardSplit = targetsState.length === 1 && tlist.length >= 2;
      var chipText = tr(isSingleCardSplit ? "estimate_variants_toggle" : "estimate_targets_toggle", { n: tlist.length });
      toggleItem.appendChild(el("span", "chip " + (hasImpossible ? "danger" : "quiet") + " tabular", chipText));
      toggleItem.appendChild(svgIcon("ic-chevron-down", "ic ic-xs est-toggle-chev"));
      box.appendChild(toggleItem);

      box.classList.add("clickable");
      box.classList.toggle("open", estimateOpen);
      box.onclick = function () {
        estimateOpen = !estimateOpen;
        box.classList.toggle("open", estimateOpen);
        details.classList.toggle("hidden", !estimateOpen);
      };

      for (var j = 0; j < tlist.length; j++) {
        var t = tlist[j];
        var m = (metaSnap && metaSnap[j]) ? metaSnap[j] : null;
        var row = el("div", "grouped-item plain-sep tabular");
        var left = el("span", "est-detail-left");
        left.appendChild(el("strong", "", m ? m.parentLabel : t.label));
        if (m) {
          left.appendChild(makeTargetPatPill(m, formTag));
          if (m.count > 1 || m.isCustomCount) {
            left.appendChild(el("span", "chip " + (m.isCustomCount ? "accent" : "quiet"), "\u00D7" + formatNumber(m.count)));
          }
        }
        row.appendChild(left);
        if (t.possible) {
          var v = el("span", "secondary", "~" + formatCompactCount(t.expected) + " " + tr("unit_phrases"));
          v.title = formatNumber(t.expected);
          row.appendChild(v);
        } else {
          row.appendChild(el("span", "chip danger", tr("estimate_impossible")));
        }
        details.appendChild(row);
      }
      details.classList.toggle("hidden", !estimateOpen);
    } else {
      box.classList.remove("clickable", "open");
      box.onclick = null;
      details.classList.add("hidden");
    }
  }

  /* ==================== CLIPBOARD, NOTIFICATIONS & REVEAL ==================== */
  function flashCopyButton(btn) {
    if (!btn) return;
    var hint = btn.querySelector(".addr-copy-hint") || btn.querySelector("span:last-child");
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

  async function copyText(text, triggerBtn) {
    if (!text) return false;
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) {
        await navigator.clipboard.writeText(text);
        if (triggerBtn) flashCopyButton(triggerBtn);
        else showOk(tr("copied_toast"));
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
      if (ok) {
        if (triggerBtn) flashCopyButton(triggerBtn);
        else showOk(tr("copied_toast"));
      }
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

  function playChime() {
    if (!currentSettings || !currentSettings.sound_enabled) return;
    try {
      var AC = window.AudioContext || window.webkitAudioContext;
      if (!AC) return;
      var ctx = new AC();
      var osc = ctx.createOscillator();
      var gain = ctx.createGain();
      osc.type = "sine";
      osc.frequency.setValueAtTime(880, ctx.currentTime);
      gain.gain.setValueAtTime(0.08, ctx.currentTime);
      gain.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.35);
      osc.connect(gain);
      gain.connect(ctx.destination);
      osc.onended = function () {
        try { if (ctx.close) ctx.close(); } catch (e) {}
      };
      osc.start();
      osc.stop(ctx.currentTime + 0.36);
    } catch (e) {}
  }

  function emitNotification(title, body, withSound) {
    if (document.hidden) {
      document.title = "* " + title;
    }
    showOk(title + " — " + body);
    if (withSound) playChime();
    if (currentSettings && currentSettings.notifications_enabled && typeof Notification !== "undefined" && Notification.permission === "granted") {
      try {
        var n = new Notification(title, { body: body });
        n.onclick = function () {
          try { window.focus(); } catch (e) {}
          switchTab("dashboard");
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
        if (st && suppressFirstResumeHit) {
          suppressFirstResumeHit = false;
        } else if (hits > 0) {
          emitNotification(tr("notif_hit_title"), tr("notif_hit_body", { hits: hits }), true);
        }
        if (state === "completed") {
          emitNotification(tr("notif_done_title"), tr("notif_done_body", { hits: hits }), true);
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
    if (hits > lastNotifHits) {
      emitNotification(tr("notif_hit_title"), tr("notif_hit_body", { hits: hits }), true);
    }
    if (state !== lastNotifState) {
      if (state === "completed") {
        emitNotification(tr("notif_done_title"), tr("notif_done_body", { hits: hits }), true);
      } else if (state === "failed") {
        var reason = (v && v.overlay_reason) || (st && st.reason) || "failed";
        emitNotification(tr("notif_fail_title"), tr("notif_fail_body", { reason: reason }), false);
      }
    }
    lastNotifHits = hits;
    lastNotifState = state;
  }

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

  function openQRModal(addrUQ, addrEQ) {
    var uq = addrUQ || "";
    var eq = addrEQ || "";
    if (!uq && !eq) return;
    qrAddrs = { uq: uq, eq: eq };
    var prefForm = ($("fForm").value || "uq").toLowerCase();
    qrSelectedForm = (prefForm === "eq" && eq) ? "eq" : (uq ? "uq" : "eq");
    qrTransferMode = false;
    updateQRDisplay();
    openModal("qrModal");
  }

  function setActivateFunded(checked) {
    var on = !!checked;
    $("chkActivateFunded").checked = on;
    $("btnActivateFundedCheck").setAttribute("aria-checked", String(on));
    $("btnActivateSend").disabled = !on;
  }

  function closeActivateModal() {
    activeActivateCtx = null;
    $("activateAddrUQ").textContent = "";
    setActivateFunded(false);
    $("activateQRWrap").classList.add("hidden");
    clearEl($("activateQRStage"));
    $("activateStatusBanner").textContent = "";
    $("activateStatusBanner").className = "banner hidden";
    $("activateOutput").textContent = "";
    $("activateDetails").classList.add("hidden");
    $("activateDetails").open = false;
    closeModal("activateModal");
  }

  function openActivateModal(ckpt, idx, addrUQ, net) {
    if (!ckpt || idx === undefined || idx === "") return;
    activeActivateCtx = { checkpoint: ckpt, index: String(idx), uq: addrUQ || "", net: net || "mainnet" };
    $("activateAddrUQ").textContent = addrUQ || "";
    setActivateFunded(false);
    $("activateQRWrap").classList.add("hidden");
    clearEl($("activateQRStage"));
    $("activateStatusBanner").textContent = "";
    $("activateStatusBanner").className = "banner hidden";
    $("activateOutput").textContent = "";
    $("activateDetails").classList.add("hidden");
    $("activateDetails").open = false;
    openModal("activateModal");
  }

  async function runActivate(action) {
    if (!activeActivateCtx) return;
    var outBox = $("activateOutput");
    var stBanner = $("activateStatusBanner");
    var det = $("activateDetails");
    stBanner.className = "banner warn";
    stBanner.textContent = tr("activate_running");
    outBox.textContent = tr("activate_running");
    det.classList.remove("hidden");
    $("btnActivateCheck").disabled = true;
    $("btnActivateSend").disabled = true;
    try {
      var res = await api("POST", "/api/v1/activate", {
        checkpoint: activeActivateCtx.checkpoint,
        index: activeActivateCtx.index,
        action: action,
        net: activeActivateCtx.net,
        confirm_funded: !!$("chkActivateFunded").checked
      });
      outBox.textContent = res.output || res.error || "";
      if (res.ok) {
        var okMsg = action === "check" ? tr("activate_check_ok_toast") : tr("activate_ok_toast");
        stBanner.className = "banner ok";
        stBanner.textContent = okMsg;
        showOk(okMsg);
      } else {
        stBanner.className = "banner error";
        stBanner.textContent = res.error || "activation failed";
        det.open = true;
        showError(res.error || "activation failed");
      }
    } catch (e) {
      outBox.textContent = e.message;
      stBanner.className = "banner error";
      stBanner.textContent = e.message;
      det.open = true;
      showError(e.message);
    } finally {
      $("btnActivateCheck").disabled = false;
      $("btnActivateSend").disabled = !$("chkActivateFunded").checked;
    }
  }

  function closeRevealModal() {
    currentRevealPhrase = "";
    clearEl($("revealPhraseGrid"));
    clearEl($("revealMeta"));
    closeModal("revealModal");
  }

  async function openRevealModal(checkpointPath, indexStr) {
    try {
      var data = await api("POST", "/api/v1/reveal", {
        checkpoint: checkpointPath || "",
        index: String(indexStr)
      });
      var meta = $("revealMeta");
      clearEl(meta);
      if (data.mode) meta.appendChild(el("span", "chip accent", data.mode));
      if (data.index !== undefined && data.index !== "") {
        meta.appendChild(el("span", "muted tabular", "#" + formatIntString(data.index)));
      }
      if (data.uq) meta.appendChild(el("span", "mono muted", data.uq));

      currentRevealPhrase = String(data.phrase || "").trim();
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
      showError(e.message);
    }
  }

  async function openFolder(path) {
    if (!path) return;
    showError("");
    try {
      await api("POST", "/api/v1/open-folder", { path: path });
    } catch (e) {
      showError(e.message);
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

  function renderDashTargets(v, st) {
    var box = $("dashTargets");
    clearEl(box);
    var tlist = (st && st.targets) ? st.targets : [];
    if (!tlist.length) {
      box.appendChild(makeEmptyState("ic-search", "empty_targets_title", "empty_targets_sub"));
      return;
    }
    var formTag = formatFormLabel((v && v.spec && v.spec.form) || $("fForm").value, v && v.spec && v.spec.net);
    var listEl = el("div", "grouped-list");
    for (var i = 0; i < tlist.length; i++) {
      var t = tlist[i];
      var stSpec = findSpecTarget(v, t, i);
      var row = el("div", "grouped-item");
      var left = el("div", "row-left align-top");
      left.appendChild(el("div", "row-icon-badge tabular" + (t.done ? " ok" : ""), "#" + (i + 1)));
      var txt = el("div", "row-text");

      var titleRow = el("div", "row-title");
      titleRow.appendChild(el("span", "", t.label || t.id));
      if (stSpec && ((stSpec.prefixes && stSpec.prefixes.length) || (stSpec.suffixes && stSpec.suffixes.length))) {
        titleRow.appendChild(makeTargetPatPill(stSpec, formTag));
        var extraCount = Math.max(0, (stSpec.prefixes ? stSpec.prefixes.length : 0) - 1) +
          Math.max(0, (stSpec.suffixes ? stSpec.suffixes.length : 0) - 1);
        if (extraCount > 0) titleRow.appendChild(el("span", "chip quiet tabular", "+" + extraCount));
        if (stSpec.ignore_case) titleRow.appendChild(el("span", "chip quiet", "Aa"));
        if (stSpec.prefixes && stSpec.prefixes.length && stSpec.suffixes && stSpec.suffixes.length) {
          titleRow.appendChild(el("span", "chip quiet", stSpec.match || "and"));
        }
      }
      txt.appendChild(titleRow);

      var subParts = [];
      if (t.expected) subParts.push("~" + formatCompactCount(t.expected) + " " + tr("unit_phrases"));
      if (stSpec) {
        if (stSpec.ignore_case) subParts.push(tr("flag_ignore_case"));
        if (stSpec.prefixes && stSpec.prefixes.length && stSpec.suffixes && stSpec.suffixes.length) {
          subParts.push(tr((stSpec.match || "and") === "or" ? "flag_both_or" : "flag_both_and"));
        }
        if (stSpec.all_patterns) subParts.push(tr("flag_all_patterns"));
      }
      if (subParts.length > 0) {
        var subEl = el("div", "row-sub tabular", subParts.join(" · "));
        if (t.expected) subEl.title = formatNumber(t.expected) + " " + tr("unit_phrases");
        txt.appendChild(subEl);
      }
      left.appendChild(txt);
      row.appendChild(left);

      var right = el("div", "row-right tabular");
      var countStr = formatNumber(t.hits || 0) + " / " + (t.count ? formatNumber(t.count) : EM_DASH);
      if (t.done) {
        var doneWrap = el("span", "target-done-right");
        doneWrap.appendChild(el("span", "", countStr));
        doneWrap.appendChild(svgIcon("ic-check", "ic ic-sm"));
        right.appendChild(doneWrap);
      } else {
        right.appendChild(el("span", "target-active-right", countStr));
      }
      row.appendChild(right);
      listEl.appendChild(row);
    }
    box.appendChild(listEl);
    if (st.targets_truncated) {
      box.appendChild(el("div", "muted inst-pos-row", tr("targets_truncated_note")));
    }
  }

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

  function renderDashHits(v, st) {
    var box = $("dashHits");
    clearEl(box);
    var hits = (st && st.recent_hits) ? st.recent_hits : [];
    if (!hits.length) {
      box.appendChild(makeEmptyState("ic-search", "empty_hits_title", "empty_hits_sub"));
      return;
    }
    var ckpt = (st && st.checkpoint) || "";
    var jobDir = (st && st.job_dir) || (v && v.job_dir) || "";
    var primaryForm = ((v && v.spec && v.spec.form) || (st && st.form) || $("fForm").value || "uq").toLowerCase();
    var hitNet = ((st && st.net) || (v && v.spec && v.spec.net) || "mainnet").toLowerCase();
    var uqTag = hitNet === "testnet" ? "0Q" : "UQ";
    var eqTag = hitNet === "testnet" ? "kQ" : "EQ";

    for (var i = 0; i < hits.length; i++) {
      (function (h) {
        var extVerified = !!(h.verified && st && st.verify === true);
        var card = el("div", "hit-card" + (extVerified ? "" : " unverified"));
        if (!extVerified) {
          card.appendChild(el("div", "banner error", tr("unverified_banner")));
        }

        var head = el("div", "hit-head");
        var badges = el("div", "hit-badges");
        var verChip = el("span", "chip " + (extVerified ? "ok" : "danger"));
        if (extVerified) verChip.appendChild(svgIcon("ic-check", "ic ic-xs"));
        verChip.appendChild(el("span", "", extVerified ? tr("badge_verified") : tr("badge_unverified")));
        badges.appendChild(verChip);
        if (h.saved === false) {
          badges.appendChild(el("span", "chip warn", tr("badge_unsaved")));
        }
        if (h.targets && h.targets.length) {
          badges.appendChild(el("span", "chip", h.targets.join(", ")));
        }
        head.appendChild(badges);
        var tsStr = formatHitTimestamp(h.ts);
        var rightMeta = "#" + formatIntString(h.index || "0") + (tsStr ? (" · " + tsStr) : "");
        head.appendChild(el("span", "muted tabular", rightMeta));
        card.appendChild(head);

        // Primary clickable copy bar (click address directly to copy with inline flash)
        var primLabel = primaryForm === "eq" && h.eq ? eqTag : uqTag;
        var primAddr = (primaryForm === "eq" && h.eq) ? h.eq : (h.uq || h.eq || "");
        var secLabel = primLabel === uqTag ? eqTag : uqTag;
        var secAddr = primLabel === uqTag ? h.eq : h.uq;

        if (primAddr) {
          var pBtn = el("button", "addr-copy-btn");
          pBtn.type = "button";
          pBtn.title = primAddr;
          pBtn.appendChild(el("span", "addr-tag", primLabel));
          pBtn.appendChild(el("span", "addr-val", primAddr));
          pBtn.appendChild(el("span", "addr-copy-hint", tr("btn_copy")));
          pBtn.addEventListener("click", function () { copyText(primAddr, pBtn); });
          card.appendChild(pBtn);
        }
        if (secAddr && secAddr !== primAddr) {
          var sBtn = el("button", "addr-copy-btn");
          sBtn.type = "button";
          sBtn.title = secAddr;
          sBtn.appendChild(el("span", "addr-tag", secLabel));
          sBtn.appendChild(el("span", "addr-val secondary-addr", secAddr));
          sBtn.appendChild(el("span", "addr-copy-hint", tr("btn_copy")));
          sBtn.addEventListener("click", function () { copyText(secAddr, sBtn); });
          card.appendChild(sBtn);
        }

        // Clean split action row: primary actions left (Phrase, Activate ONLY if verified!), util icons right (QR, Folder)
        var act = el("div", "hit-actions");
        var actMain = el("div", "hit-actions-main");
        var actUtil = el("div", "hit-actions-util");

        if (ckpt && h.index !== undefined && h.index !== "") {
          var revBtn = el("button", "btn sm soft-accent");
          revBtn.type = "button";
          revBtn.appendChild(svgIcon("ic-eye", "ic ic-sm"));
          revBtn.appendChild(el("span", "", tr("btn_reveal")));
          revBtn.addEventListener("click", function () { openRevealModal(ckpt, h.index); });
          actMain.appendChild(revBtn);
        }
        if (extVerified && st && st.mode === "tg-wallet" && ckpt && h.index !== undefined && h.index !== "") {
          var actBtn = el("button", "btn sm");
          actBtn.type = "button";
          actBtn.appendChild(svgIcon("ic-zap", "ic ic-sm"));
          actBtn.appendChild(el("span", "", tr("btn_activate")));
          actBtn.addEventListener("click", function () { openActivateModal(ckpt, h.index, h.uq || h.eq, st.net || "mainnet"); });
          actMain.appendChild(actBtn);
        }
        if (h.uq || h.eq) {
          var qrBtn = el("button", "btn sm icon-only");
          qrBtn.type = "button";
          qrBtn.title = tr("btn_qr");
          qrBtn.setAttribute("aria-label", tr("btn_qr"));
          qrBtn.appendChild(svgIcon("ic-qr", "ic ic-sm"));
          qrBtn.addEventListener("click", function () { openQRModal(h.uq, h.eq); });
          actUtil.appendChild(qrBtn);
        }
        if (jobDir) {
          var foldBtn = el("button", "btn sm icon-only");
          foldBtn.type = "button";
          foldBtn.title = h.file || tr("btn_open_folder");
          foldBtn.setAttribute("aria-label", tr("btn_open_folder"));
          foldBtn.appendChild(svgIcon("ic-folder", "ic ic-sm"));
          foldBtn.addEventListener("click", function () { openFolder(jobDir); });
          actUtil.appendChild(foldBtn);
        }
        act.appendChild(actMain);
        act.appendChild(actUtil);
        card.appendChild(act);
        box.appendChild(card);
      })(hits[i]);
    }
  }

  /* ==================== LIVE TIMER ==================== */
  function updateHeroTimer() {
    var elTimer = $("heroTimer");
    if (activeStartedAt > 0) {
      elTimer.textContent = formatClock((Date.now() - activeStartedAt) / 1000);
    } else {
      elTimer.textContent = "00:00:00";
    }
  }

  function setTimerRunning(running) {
    if (running) {
      if (!activeStartedAt) activeStartedAt = Date.now();
      if (!timerTickId) timerTickId = setInterval(updateHeroTimer, 1000);
      updateHeroTimer();
    } else {
      activeStartedAt = 0;
      if (timerTickId) { clearInterval(timerTickId); timerTickId = null; }
      updateHeroTimer();
    }
  }

  /* ==================== LIVE VIEW / MONITOR ==================== */
  function setTeleValue(id, text, isEmpty) {
    var node = $(id);
    node.textContent = text;
    node.classList.toggle("muted", !!isEmpty);
  }

  function renderView(v) {
    currentView = v;
    checkNotifications(v);
    var st = v && v.status ? v.status : null;
    var state = (v && v.overlay_state) || (st && st.state) || (v && v.phase) || "idle";
    var isActive = !!(v && v.active);
    var isStopping = state === "stopping";
    var isReadOnly = !!(v && v.active && v.read_only);

    var uiState = "idle";
    if (isStopping) uiState = "stopping";
    else if (isActive) uiState = "running";
    else if (state === "failed") uiState = "failed";
    document.documentElement.setAttribute("data-state", uiState);

    setTimerRunning(isActive);

    var badge = $("stateBadge");
    badge.textContent = tr("status_" + state);
    badge.className = "chip " + state;

    $("roBadge").classList.toggle("hidden", !isReadOnly);
    $("btnPowerToggle").disabled = isReadOnly || isStopping;
    if ($("btnRunBench")) $("btnRunBench").disabled = isActive || isReadOnly;
    $("railStatusLine").textContent = tr("status_" + state);

    var hitsCount = st ? (st.hits || 0) : 0;
    var navBadge = $("navHitsBadge");
    navBadge.textContent = formatNumber(hitsCount);
    navBadge.classList.toggle("hidden", hitsCount <= 0);

    var verChip = $("mVerifiedChip");
    var skipChip = $("mSkippedChip");
    var posRow = $("mPositionRow");
    var devStrip = $("mDevicesStrip");
    var rateEl = $("mRate");

    if (st) {
      if (devStrip) {
        clearEl(devStrip);
        if (st.devices && st.devices.length >= 1) {
          var rateUnit = tr("unit_per_sec_short");
          for (var di = 0; di < st.devices.length; di++) {
            var sd = st.devices[di];
            var chip = el("span", "mon-dev-chip");
            chip.appendChild(el("span", "", "#" + String(sd.index) + " " + String(sd.backend || "").toUpperCase()));
            chip.appendChild(el("strong", "", (sd.rate ? formatNumber(sd.rate) : "0") + rateUnit));
            devStrip.appendChild(chip);
          }
          devStrip.classList.remove("hidden");
        } else {
          devStrip.classList.add("hidden");
        }
      }
      rateEl.textContent = st.rate ? formatNumber(st.rate) : "0";
      rateEl.classList.toggle("idle-muted", !st.rate && !isActive);
      $("mHits").textContent = formatNumber(hitsCount);

      var verifiedN = st.verified || 0;
      clearEl(verChip);
      if (st.verify === true && verifiedN > 0) {
        verChip.appendChild(svgIcon("ic-check", "ic ic-xs"));
        verChip.appendChild(el("span", "", tr("metric_verified_short", { n: formatNumber(verifiedN) })));
        verChip.classList.remove("hidden");
      } else {
        verChip.classList.add("hidden");
      }

      var skippedN = st.skipped || 0;
      if (skippedN > 0) {
        skipChip.textContent = tr("metric_skipped_short", { n: formatNumber(skippedN) });
        skipChip.classList.remove("hidden");
      } else {
        skipChip.classList.add("hidden");
      }

      var chancePct = 0;
      var chanceStr = EM_DASH;
      if (typeof st.chance === "number" && isFinite(st.chance)) {
        chancePct = Math.max(0, Math.min(100, st.chance * 100));
        chanceStr = formatPercent(st.chance);
      }
      $("mChance").textContent = chanceStr;
      $("chanceProgress").value = chancePct;

      setTeleValue("mPhrases", formatIntString(st.phrases || "0"), false);

      if (st.expected_phrases > 0 && st.rate > 0) {
        setTeleValue("mAvgTime", "~" + formatDuration(st.expected_phrases / st.rate), false);
      } else {
        setTeleValue("mAvgTime", EM_DASH, true);
      }

      var hasBound = st.end !== null && st.end !== undefined && st.end !== "";
      if (hasBound) {
        if (st.rate > 0) {
          var rem = parseFloat(st.end) - parseFloat(st.index || "0");
          setTeleValue("mEta", rem > 0 ? formatDuration(rem / st.rate) : tr("unit_zero_sec"), false);
        } else {
          setTeleValue("mEta", EM_DASH, true);
        }
      } else {
        setTeleValue("mEta", tr("eta_unbounded"), true);
      }

      if (typeof st.checkpoint_age_s === "number" && st.checkpoint_age_s >= 0) {
        setTeleValue("mCkptAge", formatCheckpointAge(st.checkpoint_age_s), false);
      } else {
        setTeleValue("mCkptAge", EM_DASH, true);
      }

      // Smart position line: shown ONLY if index differs from phrases or confirmed
      var idxStr = String(st.index || "0");
      var confStr = String(st.confirmed || "0");
      var phrStr = String(st.phrases || "0");
      if (idxStr !== phrStr || idxStr !== confStr) {
        var posText = tr("metric_position") + " #" + formatIntString(idxStr);
        if (idxStr !== confStr) posText += " · " + tr("metric_confirmed_short") + " #" + formatIntString(confStr);
        posRow.textContent = posText;
        posRow.classList.remove("hidden");
      } else {
        posRow.classList.add("hidden");
      }

      renderDashTargets(v, st);
      renderDashHits(v, st);
    } else {
      rateEl.textContent = "0";
      rateEl.classList.add("idle-muted");
      $("mHits").textContent = "0";
      verChip.classList.add("hidden");
      skipChip.classList.add("hidden");
      $("mChance").textContent = EM_DASH;
      $("chanceProgress").value = 0;
      setTeleValue("mPhrases", "0", false);
      setTeleValue("mAvgTime", EM_DASH, true);
      setTeleValue("mEta", EM_DASH, true);
      setTeleValue("mCkptAge", EM_DASH, true);
      posRow.classList.add("hidden");
      if (devStrip) { clearEl(devStrip); devStrip.classList.add("hidden"); }
      renderDashTargets(v, null);
      renderDashHits(v, null);
    }

    updateRailSummary();

    if (v && v.overlay_message) {
      showError(v.overlay_message);
    } else if (st && st.state === "failed" && st.message) {
      showError(st.message);
    }
  }

  /* ==================== LOGS ==================== */
  async function refreshLogs() {
    var box = $("logBox");
    var empty = $("logsEmpty");
    try {
      var data = await api("GET", "/api/v1/logs");
      var lines = data.lines || [];
      if (!lines.length) {
        box.textContent = "";
        box.classList.add("hidden");
        clearEl(empty);
        empty.appendChild(makeEmptyState("ic-terminal", "empty_logs_title", "empty_logs_sub"));
        empty.classList.remove("hidden");
      } else {
        empty.classList.add("hidden");
        box.classList.remove("hidden");
        box.textContent = lines.join("\n");
      }
    } catch (e) {}
  }

  /* ==================== HISTORY (V2 Master-Detail + Select Mode Merge) ==================== */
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
    var keys = Object.keys(selectedMergePaths);
    var n = keys.length;
    var btn = $("btnMergeJobs");
    var lbl = $("btnMergeJobsLabel");
    var cancelBtn = $("btnCancelMerge");
    if (!btn || !lbl) return;
    if (!mergeSelectMode) {
      btn.disabled = false;
      lbl.textContent = tr("btn_merge");
      if (cancelBtn) cancelBtn.classList.add("hidden");
    } else {
      btn.disabled = n < 2;
      lbl.textContent = n >= 2 ? tr("btn_merge_n", { n: n }) : tr("btn_merge_pick", { n: n });
      if (cancelBtn) cancelBtn.classList.remove("hidden");
    }
  }

  function exitMergeMode() {
    mergeSelectMode = false;
    selectedMergePaths = {};
    updateMergeButton();
    renderHistoryList();
  }

  function closeCkptModal() {
    activeCkptJob = null;
    clearEl($("ckptMetaRow"));
    clearEl($("ckptTargetsBox"));
    closeModal("ckptModal");
  }

  async function openCkptModal(j) {
    if (!j || !j.checkpoint_path) return;
    activeCkptJob = j;
    $("rTries").value = "0";
    $("rCount").value = "0";
    syncZeroChip("rTries");
    syncZeroChip("rCount");

    var busy = !!(currentView && currentView.active && !currentView.read_only);
    var canResume = !j.live && j.has_checkpoint;
    var hasSpec = !!(j.ui_job && j.ui_job.spec && j.ui_job.spec.targets && j.ui_job.spec.targets.length);
    $("ckptResumePanel").classList.toggle("hidden", !canResume);
    $("btnConfirmResume").classList.toggle("hidden", !canResume);
    $("btnConfirmResume").disabled = busy;
    $("btnCkptToSearch").classList.toggle("hidden", !hasSpec);

    try {
      var info = await api("GET", "/api/v1/jobs/checkpoint-info?path=" + encodeURIComponent(j.checkpoint_path));
      var meta = $("ckptMetaRow");
      clearEl(meta);
      var formUp = formatFormLabel(info.form, info.net);
      meta.appendChild(el("strong", "accent-txt", (info.mode || "") + " · " + formUp));
      var metaText = " · " + tr("metric_phrases") + " " + formatIntString(info.done || "0") +
        " · " + tr("metric_hits") + " " + formatIntString(info.unique_hits || "0");
      meta.appendChild(document.createTextNode(metaText));

      var tbox = $("ckptTargetsBox");
      clearEl(tbox);
      var tlist = info.targets || [];
      if (tlist.length) {
        var gl = el("div", "grouped-list nested plain");
        for (var i = 0; i < tlist.length; i++) {
          var t = tlist[i];
          var row = el("div", "grouped-item");
          var left = el("div", "row-left");
          var txt = el("div", "row-text");
          var title = el("div", "row-title");
          title.appendChild(el("span", "", t.label || t.id));
          if (t.ignore_case) title.appendChild(el("span", "chip quiet", "Aa"));
          if (t.all_patterns) title.appendChild(el("span", "chip quiet", tr("flag_all_patterns")));
          txt.appendChild(title);

          var pats = [];
          var formPref = formatPrefixBase(info.form, info.net);
          var pi;
          for (pi = 0; t.prefix && pi < t.prefix.length; pi++) pats.push(formPref + t.prefix[pi].pattern);
          for (pi = 0; t.suffix && pi < t.suffix.length; pi++) pats.push("\u2026" + t.suffix[pi].pattern);
          txt.appendChild(el("div", "row-sub mono", pats.join(", ") || EM_DASH));
          left.appendChild(txt);
          row.appendChild(left);

          var right = el("div", "row-right");
          var lim = t.count ? formatIntString(t.count) : "\u221E";
          right.appendChild(el("span", "secondary tabular", formatIntString(t.hits || "0") + " / " + lim));
          row.appendChild(right);
          gl.appendChild(row);
        }
        tbox.appendChild(gl);
      }
      openModal("ckptModal");
    } catch (e) {
      activeCkptJob = null;
      showError(e.message);
    }
  }

  async function confirmResume(jobOverride, triesOverride, countOverride) {
    var targetJob = jobOverride || activeCkptJob;
    if (!targetJob || !targetJob.checkpoint_path) return;
    var triesVal = triesOverride !== undefined ? triesOverride : (parseInt($("rTries").value, 10) || 0);
    var countVal = countOverride !== undefined ? countOverride : (parseInt($("rCount").value, 10) || 0);
    var selIdxs = resolveSelectedDeviceIndices();
    var primaryDev = selIdxs.length > 0 ? selIdxs[0] : (parseInt($("fDevice").value, 10) || 0);
    var payload = {
      checkpoint: targetJob.checkpoint_path,
      tries: triesVal > 0 ? triesVal : 0,
      resume_count: countVal > 0 ? countVal : 0,
      power: parseInt($("fPower").value, 10) || 65,
      threads: parseInt($("fThreads").value, 10) || 0,
      device: primaryDev,
      backend: $("fBackend") ? $("fBackend").value : "auto",
      verify: true,
      lang: currentLang
    };
    if (selIdxs.length > 1) payload.devices = selIdxs;
    try {
      suppressFirstResumeHit = true;
      var v = await api("POST", "/api/v1/jobs/resume", payload);
      if (!jobOverride) closeCkptModal();
      renderView(v);
      switchTab("dashboard");
      setTimeout(refreshLogs, 800);
    } catch (e) {
      suppressFirstResumeHit = false;
      showError(e.message);
    }
  }

  async function mergeSelectedJobs() {
    if (!mergeSelectMode) {
      mergeSelectMode = true;
      selectedMergePaths = {};
      updateMergeButton();
      renderHistoryList();
      return;
    }
    var inputs = Object.keys(selectedMergePaths);
    if (inputs.length < 2) return;
    try {
      var res = await api("POST", "/api/v1/jobs/merge", { inputs: inputs });
      exitMergeMode();
      showOk(tr("job_merged_toast", { id: res.job_id || "" }));
      await loadJobs();
    } catch (e) {
      showError(e.message);
    }
  }

  function closeDeleteModal() {
    pendingDeleteJob = null;
    $("deleteJobPath").textContent = "";
    closeModal("confirmDeleteModal");
  }

  function openDeleteModal(j) {
    if (!j || !j.dir) return;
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

  function loadJobIntoSearch(j) {
    if (!j || !j.ui_job || !j.ui_job.spec) return;
    var sp = j.ui_job.spec;
    if (sp.mode) {
      $("fMode").value = sp.mode;
      syncSegControls("fMode");
    }
    if (sp.form) {
      $("fForm").value = sp.form;
      syncSegControls("fForm");
    }
    $("fTries").value = String(sp.tries || 0);
    syncZeroChip("fTries");
    $("fStopAfter").value = String(sp.stop_after || 0);
    syncZeroChip("fStopAfter");

    if (sp.targets && sp.targets.length) {
      targetsState = [];
      for (var i = 0; i < sp.targets.length; i++) {
        var st = sp.targets[i];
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
    }
    renderTargets();
    refreshAllTargetPreviews();
    updateAdvancedSummary();
    updateRailSummary();
    scheduleEstimate();
    switchTab("constructor");
    showOk(tr("job_loaded_toast"));
  }

  function renderJobDetail(j) {
    var pane = $("jobDetailPane");
    if (!pane) return;
    clearEl(pane);
    if (!j) {
      pane.appendChild(makeEmptyState("ic-history", "section_history", "history_select_hint"));
      return;
    }

    var spec = (j.ui_job && j.ui_job.spec) ? j.ui_job.spec : null;
    var specTargets = (spec && spec.targets && spec.targets.length) ? spec.targets : null;
    var formTag = formatFormLabel(spec && spec.form ? spec.form : "uq", spec && spec.net);
    var busy = !!(currentView && currentView.active && !currentView.read_only);
    var stateText = j.live ? tr("status_running") : (j.state ? tr("status_" + j.state) : EM_DASH);

    var card = el("div", "job-detail-card");
    var head = el("div", "job-detail-head");
    var titleWrap = el("div", "row-title");
    titleWrap.appendChild(el("span", "", formatHumanDate(j.id)));
    if (j.mode) titleWrap.appendChild(el("span", "chip accent", j.mode + " · " + formTag));
    if (j.source === "cli") titleWrap.appendChild(el("span", "chip quiet", "CLI"));
    head.appendChild(titleWrap);
    head.appendChild(el("span", "chip " + (j.live ? "running" : (j.state || "")), stateText));
    card.appendChild(head);

    var metaText = formatIntString(j.phrases || "0") + " " + tr("unit_phrases");
    if (j.hits > 0) metaText += " · " + tr("history_found_chip", { n: formatNumber(j.hits) });
    card.appendChild(el("div", "job-detail-meta tabular", metaText));

    // Targets list from spec or status
    var stTargets = (j.status && j.status.targets && j.status.targets.length) ? j.status.targets : null;
    if (specTargets || stTargets) {
      var tList = el("div", "grouped-list nested plain");
      var len = specTargets ? specTargets.length : stTargets.length;
      for (var i = 0; i < len; i++) {
        var spT = specTargets ? specTargets[i] : null;
        var stT = stTargets ? stTargets[i] : null;
        var row = el("div", "grouped-item");
        var left = el("div", "row-left");
        var txt = el("div", "row-text");
        var trTitle = el("div", "row-title");
        trTitle.appendChild(el("span", "", (spT && spT.label) || (stT && (stT.label || stT.id)) || ("#" + (i + 1))));
        if (spT) {
          trTitle.appendChild(makeTargetPatPill(spT, formTag));
          if (spT.ignore_case) trTitle.appendChild(el("span", "chip quiet", "Aa"));
          if (spT.all_patterns) trTitle.appendChild(el("span", "chip quiet", tr("flag_all_patterns")));
        }
        txt.appendChild(trTitle);
        left.appendChild(txt);
        row.appendChild(left);

        if (stT) {
          var lim = stT.count ? formatNumber(stT.count) : "\u221E";
          row.appendChild(el("span", "secondary tabular", formatNumber(stT.hits || 0) + " / " + lim));
        } else if (spT && spT.count) {
          row.appendChild(el("span", "muted tabular", "\u00D7" + formatNumber(spT.count)));
        }
        tList.appendChild(row);
      }
      card.appendChild(tList);
    }

    // Found hits from this run (allows Reveal / QR / Activate directly from History)
    var recentHits = (j.status && j.status.recent_hits && j.status.recent_hits.length) ? j.status.recent_hits : null;
    if (recentHits) {
      var hitsCap = el("span", "step-caption", tr("section_recent_hits"));
      card.appendChild(hitsCap);
      var hitsWrap = el("div", "hits-stack");
      var hCkpt = j.checkpoint_path || (j.status && j.status.checkpoint) || "";
      var hMode = (j.status && j.status.mode) || j.mode || "";
      var hNet = (j.status && j.status.net) || (spec && spec.net) || "mainnet";
      var hFormRaw = ((spec && spec.form) || (j.status && j.status.form) || "uq").toLowerCase();
      var hForm = hFormRaw === "eq" ? "eq" : "uq";

      for (var hi = 0; hi < recentHits.length; hi++) {
        (function (h) {
          var extVer = !!(h.verified && j.status && j.status.verify === true);
          var hBox = el("div", "modal-inset");
          var hHead = el("div", "hit-head");
          var hBadges = el("div", "hit-badges");
          var vChip = el("span", "chip " + (extVer ? "ok" : "danger"));
          if (extVer) vChip.appendChild(svgIcon("ic-check", "ic ic-xs"));
          vChip.appendChild(el("span", "", extVer ? tr("badge_verified") : tr("badge_unverified")));
          hBadges.appendChild(vChip);
          if (h.targets && h.targets.length) {
            hBadges.appendChild(el("span", "chip", h.targets.join(", ")));
          }
          hHead.appendChild(hBadges);
          hHead.appendChild(el("span", "muted tabular", "#" + formatIntString(h.index || "0")));
          hBox.appendChild(hHead);

          var hUqTag = String(hNet).toLowerCase() === "testnet" ? "0Q" : "UQ";
          var hEqTag = String(hNet).toLowerCase() === "testnet" ? "kQ" : "EQ";
          var pLbl = hForm === "eq" && h.eq ? hEqTag : hUqTag;
          var pAddr = (hForm === "eq" && h.eq) ? h.eq : (h.uq || h.eq || "");
          var sLbl = pLbl === hEqTag ? hUqTag : hEqTag;
          var sAddr = pLbl === hEqTag ? (h.uq || "") : (h.eq || "");
          if (pAddr) {
            var aBtn = el("button", "addr-copy-btn");
            aBtn.type = "button";
            aBtn.title = pAddr;
            aBtn.appendChild(el("span", "addr-tag", pLbl));
            aBtn.appendChild(el("span", "addr-val", pAddr));
            aBtn.appendChild(el("span", "addr-copy-hint", tr("btn_copy")));
            aBtn.addEventListener("click", function () { copyText(pAddr, aBtn); });
            hBox.appendChild(aBtn);
          }
          if (sAddr && sAddr !== pAddr) {
            var sBtn = el("button", "addr-copy-btn");
            sBtn.type = "button";
            sBtn.title = sAddr;
            sBtn.appendChild(el("span", "addr-tag", sLbl));
            sBtn.appendChild(el("span", "addr-val secondary-addr", sAddr));
            sBtn.appendChild(el("span", "addr-copy-hint", tr("btn_copy")));
            sBtn.addEventListener("click", function () { copyText(sAddr, sBtn); });
            hBox.appendChild(sBtn);
          }

          var hAct = el("div", "hit-actions");
          var hMain = el("div", "hit-actions-main");
          var hUtil = el("div", "hit-actions-util");
          if (hCkpt && h.index !== undefined && h.index !== "") {
            var revB = el("button", "btn sm soft-accent");
            revB.type = "button";
            revB.appendChild(svgIcon("ic-eye", "ic ic-sm"));
            revB.appendChild(el("span", "", tr("btn_reveal")));
            revB.addEventListener("click", function () { openRevealModal(hCkpt, h.index); });
            hMain.appendChild(revB);
          }
          if (extVer && hMode === "tg-wallet" && hCkpt && h.index !== undefined && h.index !== "") {
            var actB = el("button", "btn sm");
            actB.type = "button";
            actB.appendChild(svgIcon("ic-zap", "ic ic-sm"));
            actB.appendChild(el("span", "", tr("btn_activate")));
            actB.addEventListener("click", function () { openActivateModal(hCkpt, h.index, h.uq || h.eq, hNet); });
            hMain.appendChild(actB);
          }
          if (h.uq || h.eq) {
            var qrB = el("button", "btn sm icon-only");
            qrB.type = "button";
            qrB.title = tr("btn_qr");
            qrB.setAttribute("aria-label", tr("btn_qr"));
            qrB.appendChild(svgIcon("ic-qr", "ic ic-sm"));
            qrB.addEventListener("click", function () { openQRModal(h.uq, h.eq); });
            hUtil.appendChild(qrB);
          }
          hAct.appendChild(hMain);
          hAct.appendChild(hUtil);
          hBox.appendChild(hAct);
          hitsWrap.appendChild(hBox);
        })(recentHits[hi]);
      }
      card.appendChild(hitsWrap);
    }

    // Inline collapsible checkpoint limits (when resumable)
    var canResume = !j.live && j.has_checkpoint && j.state !== "completed";
    var inlineTries = 0;
    var inlineCount = 0;
    if (!j.live && j.has_checkpoint) {
      var limDet = el("details", "clean-acc");
      var limSum = el("summary", "clean-acc-sum");
      limSum.appendChild(el("span", "", tr("history_ckpt_limits")));
      limSum.appendChild(svgIcon("ic-chevron-down", "ic ic-sm acc-chev"));
      limDet.appendChild(limSum);
      var limBody = el("div", "clean-acc-body setting-list");

      var r1 = el("div", "setting-row");
      r1.appendChild(el("span", "setting-name", tr("ckpt_resume_tries")));
      r1.appendChild(makeStepper(0, 0, 999999999999, 100000, "ckpt_resume_tries", function (n) { inlineTries = n; }));
      limBody.appendChild(r1);

      var r2 = el("div", "setting-row");
      r2.appendChild(el("span", "setting-name", tr("ckpt_resume_count")));
      r2.appendChild(makeStepper(0, 0, 10000, 1, "ckpt_resume_count", function (n) { inlineCount = n; }));
      limBody.appendChild(r2);

      limDet.appendChild(limBody);
      card.appendChild(limDet);
    }

    // Action row
    var acts = el("div", "job-detail-actions");
    if (canResume) {
      var resBtn = el("button", "btn sm primary");
      resBtn.type = "button";
      resBtn.disabled = busy;
      resBtn.appendChild(svgIcon("ic-play", "ic ic-sm"));
      resBtn.appendChild(el("span", "", tr("btn_resume")));
      resBtn.addEventListener("click", function () { confirmResume(j, inlineTries, inlineCount); });
      acts.appendChild(resBtn);
    } else if (!j.live && j.has_checkpoint) {
      var inspBtn = el("button", "btn sm soft-accent");
      inspBtn.type = "button";
      inspBtn.appendChild(svgIcon("ic-play", "ic ic-sm"));
      inspBtn.appendChild(el("span", "", tr("btn_inspect")));
      inspBtn.addEventListener("click", function () { openCkptModal(j); });
      acts.appendChild(inspBtn);
    }
    if (!j.live && specTargets) {
      var repBtn = el("button", "btn sm");
      repBtn.type = "button";
      repBtn.appendChild(svgIcon("ic-refresh", "ic ic-sm"));
      repBtn.appendChild(el("span", "", tr("btn_repeat")));
      repBtn.addEventListener("click", function () { loadJobIntoSearch(j); });
      acts.appendChild(repBtn);
    }
    if (j.dir) {
      var cpBtn = el("button", "btn sm icon-only");
      cpBtn.type = "button";
      cpBtn.title = tr("btn_copy_path");
      cpBtn.setAttribute("aria-label", tr("btn_copy_path"));
      cpBtn.appendChild(svgIcon("ic-copy", "ic ic-sm"));
      cpBtn.addEventListener("click", function () { copyText(j.dir); });
      acts.appendChild(cpBtn);

      var fBtn = el("button", "btn sm icon-only");
      fBtn.type = "button";
      fBtn.title = tr("btn_open_folder");
      fBtn.setAttribute("aria-label", tr("btn_open_folder"));
      fBtn.appendChild(svgIcon("ic-folder", "ic ic-sm"));
      fBtn.addEventListener("click", function () { openFolder(j.dir); });
      acts.appendChild(fBtn);

      if (!j.live) {
        var delBtn = el("button", "btn sm icon-only danger");
        delBtn.type = "button";
        delBtn.title = tr("btn_delete");
        delBtn.setAttribute("aria-label", tr("btn_delete"));
        delBtn.appendChild(svgIcon("ic-trash", "ic ic-sm"));
        delBtn.addEventListener("click", function () { openDeleteModal(j); });
        acts.appendChild(delBtn);
      }
    }
    card.appendChild(acts);
    pane.appendChild(card);
  }

  function renderHistoryList() {
    var box = $("jobsList");
    var pane = $("jobDetailPane");
    clearEl(box);
    if (!historyJobs.length) {
      box.appendChild(makeEmptyState("ic-history", "empty_jobs_title", "empty_jobs_sub"));
      if (pane) clearEl(pane);
      return;
    }

    var selectedJob = null;
    for (var s = 0; s < historyJobs.length; s++) {
      if (historyJobs[s].id === selectedJobId) { selectedJob = historyJobs[s]; break; }
    }
    if (!selectedJob) {
      selectedJob = historyJobs[0];
      selectedJobId = selectedJob.id;
    }

    var compatLock = mergeSelectMode ? activeMergeCompat() : "";
    var listEl = el("div", "grouped-list");
    for (var i = 0; i < historyJobs.length; i++) {
      (function (j) {
        var canMergeRow = !j.live && j.has_checkpoint && !!j.checkpoint_path;
        var isIncompat = mergeSelectMode && (!canMergeRow || (compatLock && jobCompatKey(j) !== compatLock));
        var isSel = !mergeSelectMode && j.id === selectedJobId;
        var isChecked = !!(j.checkpoint_path && selectedMergePaths[j.checkpoint_path]);

        var row = el("div", "grouped-item clickable" + (isSel ? " selected" : "") + (isIncompat ? " is-dimmed" : ""));
        var left = el("div", "row-left align-top");

        if (mergeSelectMode) {
          var cb = el("button", "custom-check" + (isChecked ? " checked" : ""));
          cb.type = "button";
          cb.setAttribute("aria-label", tr("aria_select_merge"));
          cb.setAttribute("aria-pressed", String(isChecked));
          cb.appendChild(svgIcon("ic-check", "ic ic-xs"));
          left.appendChild(cb);
        }

        // Status icon badge (replaces ambiguous bare '0')
        var stIcon = "ic-pause";
        var badgeCls = "";
        if (j.state === "completed") { stIcon = "ic-check"; badgeCls = " ok"; }
        else if (j.state === "failed") { stIcon = "ic-alert"; badgeCls = ""; }
        else if (j.has_checkpoint && !j.live) { stIcon = "ic-pause"; badgeCls = " warn"; }
        var badge = el("div", "row-icon-badge" + badgeCls);
        badge.appendChild(svgIcon(stIcon, "ic ic-sm"));
        left.appendChild(badge);

        var txt = el("div", "row-text");
        var title = el("div", "row-title");
        var spec = (j.ui_job && j.ui_job.spec) ? j.ui_job.spec : null;
        var specTargets = (spec && spec.targets && spec.targets.length) ? spec.targets : null;
        var formTag = formatFormLabel(spec && spec.form ? spec.form : "uq", spec && spec.net);

        if (specTargets) {
          var shown = Math.min(2, specTargets.length);
          for (var k = 0; k < shown; k++) {
            title.appendChild(makeTargetPatPill(specTargets[k], formTag, specTargets[k].label || ""));
          }
          if (specTargets.length > shown) {
            title.appendChild(el("span", "chip quiet tabular", "+" + (specTargets.length - shown)));
          }
        } else {
          title.appendChild(el("span", "", formatHumanDate(j.id)));
        }
        if (j.hits > 0) {
          title.appendChild(el("span", "chip ok tabular", tr("history_found_chip", { n: formatNumber(j.hits) })));
        }
        txt.appendChild(title);

        var stateText = j.live ? tr("status_running") : (j.state ? tr("status_" + j.state) : EM_DASH);
        var subParts = [stateText, formatHumanDate(j.id)];
        if (j.mode) subParts.push(j.mode + (spec && spec.form ? (" · " + formTag) : ""));
        txt.appendChild(el("div", "row-sub tabular", subParts.join(" · ")));
        left.appendChild(txt);
        row.appendChild(left);

        row.addEventListener("click", function () {
          if (mergeSelectMode) {
            if (!canMergeRow) return;
            if (selectedMergePaths[j.checkpoint_path]) delete selectedMergePaths[j.checkpoint_path];
            else selectedMergePaths[j.checkpoint_path] = true;
            updateMergeButton();
            renderHistoryList();
          } else {
            selectedJobId = j.id;
            renderHistoryList();
          }
        });
        listEl.appendChild(row);
      })(historyJobs[i]);
    }
    box.appendChild(listEl);
    renderJobDetail(selectedJob);
  }

  async function loadJobs() {
    var box = $("jobsList");
    try {
      var data = await api("GET", "/api/v1/jobs");
      historyJobs = data.jobs || [];
      var presentCPs = {};
      for (var i = 0; i < historyJobs.length; i++) {
        if (historyJobs[i].checkpoint_path) presentCPs[historyJobs[i].checkpoint_path] = true;
      }
      var selKeys = Object.keys(selectedMergePaths);
      for (var sk = 0; sk < selKeys.length; sk++) {
        if (!presentCPs[selKeys[sk]]) delete selectedMergePaths[selKeys[sk]];
      }
      updateMergeButton();
      renderHistoryList();
    } catch (e) {
      clearEl(box);
      box.appendChild(el("div", "banner error", e.message));
    }
  }

  /* ==================== DIAGNOSTICS (V2 2-Col Split, localized Doctor) ==================== */
  function formatDoctorDetail(detail) {
    var s = String(detail || "");
    var ru = currentLang === "ru";
    s = s.replace(/(\d+)\s*bytes/gi, function (_, numStr) {
      var b = parseInt(numStr, 10);
      if (isNaN(b)) return numStr;
      if (b >= 1048576) return (b / 1048576).toFixed(1) + (ru ? " МБ" : " MB");
      if (b >= 1024) return (b / 1024).toFixed(0) + (ru ? " КБ" : " KB");
      return formatNumber(b) + (ru ? " Б" : " B");
    });
    if (ru) {
      s = s.replace(/^found\b/i, "Найден");
      s = s.replace(/^missing\b/i, "Не найден");
      s = s.replace(/^no compute devices detected$/i, "Вычислительные устройства не обнаружены");
      s = s.replace(/^could not query compute devices:/i, "Не удалось опросить вычислительные устройства:");
      s = s.replace(/(\d+)\s+(?:OpenCL|compute)\s+device\(s\)/i, "Найдено устройств: $1");
    }
    return s;
  }

  function renderEnvProbe(envRep) {
    var box = $("envProbeBox");
    if (!box) return;
    clearEl(box);
    if (!envRep) {
      box.classList.add("hidden");
      return;
    }

    // PCI GPUs
    if (envRep.pci_gpus && envRep.pci_gpus.length) {
      box.appendChild(el("div", "env-section-label", tr("env_pci_gpus")));
      var gpuRow = el("div", "env-pill-row");
      for (var i = 0; i < envRep.pci_gpus.length; i++) {
        var g = envRep.pci_gpus[i];
        var label = (g.name || g.vendor || "GPU");
        if (g.basic_adapter) label += " (" + tr("env_basic_adapter") + ")";
        var chip = el("span", "chip " + (g.basic_adapter ? "warn" : ""), label);
        gpuRow.appendChild(chip);
      }
      box.appendChild(gpuRow);
    }

    // Backend probes + ICD count + w5addr
    box.appendChild(el("div", "env-section-label", tr("env_backends")));
    var probeRow = el("div", "env-pill-row");
    var probeNames = ["cuda", "opencl", "cpu"];
    for (var j = 0; j < probeNames.length; j++) {
      var bn = probeNames[j];
      var ps = envRep.probes && envRep.probes[bn];
      var cls = "chip";
      var stText = tr("env_probe_unavailable");
      if (ps && ps.available) {
        cls = "chip ok";
        stText = tr("env_probe_ok");
      } else if (ps && ps.crashed) {
        cls = "chip danger";
        stText = tr("env_probe_crashed");
      }
      probeRow.appendChild(el("span", cls, bn.toUpperCase() + ": " + stText));
    }
    var w5Ok = envRep.w5addr && envRep.w5addr.ok;
    probeRow.appendChild(el("span", "chip " + (w5Ok ? "ok" : "warn"),
      tr("env_w5addr") + ": " + (w5Ok ? tr("doc_status_ok") : tr("doc_status_warn"))));
    probeRow.appendChild(el("span", "chip tabular",
      tr("env_icd_count") + ": " + formatNumber(envRep.icd_count || 0)));
    box.appendChild(probeRow);

    // Copyable recommendations (never runs sudo/installs from browser)
    if (envRep.missing_deps && envRep.missing_deps.length) {
      box.appendChild(el("div", "env-section-label", tr("env_missing_deps")));
      for (var k = 0; k < envRep.missing_deps.length; k++) {
        var d = envRep.missing_deps[k];
        var card = el("div", "env-dep-card");
        var head = el("div", "env-dep-head");
        var depKey = "env_dep_" + (d.code || "");
        head.appendChild(el("span", "row-title", dict[depKey] ? tr(depKey) : (d.code || "dependency")));
        var dCls = d.severity === "error" ? "danger" : (d.severity === "info" ? "" : "warn");
        var sk = "doc_status_" + (d.severity === "error" ? "fail" : (d.severity === "info" ? "info" : "warn"));
        head.appendChild(el("span", "chip " + dCls, dict[sk] ? tr(sk) : String(d.severity || "warn")));
        card.appendChild(head);
        if (d.summary) card.appendChild(el("div", "row-sub", d.summary));

        var cmdText = d.command || "";
        if (cmdText) {
          var cmdRow = el("div", "env-cmd-row");
          var codeEl = el("code", "env-cmd-code", cmdText);
          var cBtn = el("button", "btn sm", tr("env_copy_cmd"));
          cBtn.type = "button";
          (function (txt) {
            cBtn.addEventListener("click", function () {
              copyText(txt);
            });
          })(cmdText);
          cmdRow.appendChild(codeEl);
          cmdRow.appendChild(cBtn);
          card.appendChild(cmdRow);
        } else if (d.packages) {
          var pkgHints = [];
          if (d.packages.apt) pkgHints.push("apt: " + d.packages.apt);
          if (d.packages.dnf) pkgHints.push("dnf: " + d.packages.dnf);
          if (d.packages.pacman) pkgHints.push("pacman: " + d.packages.pacman);
          if (d.packages.zypper) pkgHints.push("zypper: " + d.packages.zypper);
          if (pkgHints.length) card.appendChild(el("div", "row-sub mono", pkgHints.join(" · ")));
        }
        if (d.url && /^https:\/\//i.test(d.url)) {
          var linkRow = el("div", "env-cmd-row");
          var a = document.createElement("a");
          a.href = d.url;
          a.target = "_blank";
          a.rel = "noopener noreferrer";
          a.className = "env-dep-link";
          a.textContent = d.url;
          linkRow.appendChild(a);
          card.appendChild(linkRow);
        }
        box.appendChild(card);
      }
      box.appendChild(el("div", "env-note", tr("env_no_sudo_note")));
    }

    box.classList.remove("hidden");
  }

  function renderDoctorChecks(rep) {
    var box = $("doctorChecksBox");
    var copyBtn = $("btnCopyDiag");
    clearEl(box);
    if (!rep || !rep.checks || !rep.checks.length) {
      box.classList.add("hidden");
      renderEnvProbe(null);
      if (copyBtn) copyBtn.classList.add("hidden");
      return;
    }
    var gl = el("div", "grouped-list nested plain");
    for (var i = 0; i < rep.checks.length; i++) {
      var c = rep.checks[i];
      var row = el("div", "grouped-item");
      var left = el("div", "row-left");
      var txt = el("div", "row-text");
      var nameKey = "doc_check_" + c.name;
      txt.appendChild(el("div", "row-title", dict[nameKey] ? tr(nameKey) : c.name));
      txt.appendChild(el("div", "row-sub tabular", formatDoctorDetail(c.detail)));
      left.appendChild(txt);
      row.appendChild(left);
      var chipCls = c.status === "ok" ? "ok" : (c.status === "fail" ? "danger" : "warn");
      var statusKey = "doc_status_" + c.status;
      var right = el("div", "row-right");
      right.appendChild(el("span", "chip " + chipCls, dict[statusKey] ? tr(statusKey) : c.status.toUpperCase()));
      row.appendChild(right);
      gl.appendChild(row);
    }
    box.appendChild(gl);
    box.classList.remove("hidden");
    renderEnvProbe(rep.env_report || null);
    if (copyBtn) copyBtn.classList.remove("hidden");
  }

  async function runDoctorCheck() {
    var btn = $("btnRunDoctor");
    btn.disabled = true;
    try {
      var rep = await api("GET", "/api/v1/diagnostics/doctor");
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
    var outBox = $("diagOutput");
    var det = $("diagLogDetails");
    var banner = $("selftestResultBanner");
    btn.disabled = true;
    banner.className = "banner warn";
    banner.textContent = tr("diag_selftest_running");
    outBox.textContent = tr("diag_selftest_running");
    det.classList.remove("hidden");
    try {
      var res = await api("POST", "/api/v1/diagnostics/selftest");
      outBox.textContent = res.output || "";
      if (res.ok) {
        banner.className = "banner ok";
        banner.textContent = tr("diag_selftest_ok");
        showOk(tr("diag_selftest_ok"));
      } else {
        banner.className = "banner error";
        banner.textContent = res.error || "self-test failed";
        det.open = true;
        showError(res.error || "self-test failed");
      }
    } catch (e) {
      banner.className = "banner error";
      banner.textContent = e.message;
      showError(e.message);
    } finally {
      btn.disabled = false;
    }
  }

  async function runBenchCheck() {
    var btn = $("btnRunBench");
    var outBox = $("benchOutput");
    var det = $("benchLogDetails");
    var statusEl = $("benchStatusText");
    btn.disabled = true;
    statusEl.className = "secondary";
    statusEl.textContent = tr("diag_bench_running");
    outBox.textContent = tr("diag_bench_running");
    det.classList.remove("hidden");
    try {
      var payload = {
        mode: $("bMode").value,
        form: $("fForm").value || "uq",
        net: "mainnet",
        seconds: parseInt($("bSec").value, 10) || 30,
        power: parseInt($("bPower").value, 10) || 65,
        threads: parseInt($("fThreads").value, 10) || 0,
        device: parseInt($("fDevice").value, 10) || 0,
        backend: $("fBackend") ? $("fBackend").value : "auto"
      };
      var res = await api("POST", "/api/v1/diagnostics/bench", payload);
      outBox.textContent = res.output || "";
      if (res.has_rate && res.rate > 0) {
        var msg = tr("diag_bench_done", { rate: formatNumber(res.rate) });
        statusEl.className = "ok-txt tabular";
        statusEl.textContent = msg;
        showOk(msg);
        await loadSettings();
        scheduleEstimate();
      } else {
        statusEl.className = "muted";
        statusEl.textContent = tr("diag_bench_hint");
      }
    } catch (e) {
      statusEl.className = "muted";
      statusEl.textContent = tr("diag_bench_hint");
      showError(e.message);
    } finally {
      var busy = !!(currentView && currentView.active);
      btn.disabled = busy;
    }
  }

  /* ==================== SETTINGS (V2 2-Col + iOS Instant-Apply) & PROFILES ==================== */
  function updateNotifPermLabel() {
    var hint = $("notifPermHint");
    if (!hint) return;
    var perm = (typeof Notification === "undefined") ? "unsupported" : Notification.permission;
    hint.textContent = tr("notif_perm_" + perm);
  }

  function renderProfilesTable() {
    var box = $("profilesList");
    clearEl(box);
    var profs = (currentSettings && currentSettings.bench_profiles) ? currentSettings.bench_profiles : [];
    if (!profs.length) {
      box.appendChild(makeEmptyState("ic-gauge", "empty_profiles_title", "empty_profiles_sub"));
      return;
    }
    var listEl = el("div", "grouped-list");
    for (var i = 0; i < profs.length; i++) {
      var p = profs[i];
      var row = el("div", "grouped-item");
      var left = el("div", "row-left");
      left.appendChild(el("div", "row-icon-badge tabular", String(p.power) + "%"));
      var txt = el("div", "row-text");
      var title = el("div", "row-title");
      title.appendChild(el("span", "", p.gpu));
      title.appendChild(el("span", "chip", p.mode + " · " + formatFormLabel(p.form)));
      txt.appendChild(title);
      txt.appendChild(el("div", "row-sub tabular", formatHumanDate(p.measured_at)));
      left.appendChild(txt);
      row.appendChild(left);

      var right = el("div", "row-right");
      var rateSpan = el("span", "target-active-right tabular", formatCompactRate(p.rate));
      rateSpan.title = formatNumber(p.rate) + " " + tr("unit_per_sec");
      right.appendChild(rateSpan);
      row.appendChild(right);
      listEl.appendChild(row);
    }
    box.appendChild(listEl);
  }

  function flashSettingsSaved() {
    var chip = $("settingsSaveStatus");
    if (!chip) return;
    chip.classList.remove("hidden");
    if (settingsSavedHideTimer) clearTimeout(settingsSavedHideTimer);
    settingsSavedHideTimer = setTimeout(function () {
      chip.classList.add("hidden");
    }, 2400);
  }

  function scheduleSettingsSave() {
    if (!currentSettings) return;
    if (settingsSaveTimer) clearTimeout(settingsSaveTimer);
    settingsSaveTimer = setTimeout(function () { saveSettings(true); }, 300);
  }

  async function loadSettings() {
    try {
      var s = await api("GET", "/api/v1/settings");
      currentSettings = s;
      $("sLang").value = s.lang || "en";
      $("sTheme").value = "dark";
      $("sMode").value = s.default_mode || "tg-wallet";
      $("sForm").value = s.default_form || "uq";
      syncSegControls("sMode");
      syncSegControls("sForm");
      syncSegControls("sLang");
      $("sPower").value = String(s.default_power || 65);
      $("sThreads").value = String(s.default_threads || 0);
      $("sDevice").value = String(s.default_device || 0);
      $("sNotifications").checked = !!s.notifications_enabled;
      $("railNotif").checked = !!s.notifications_enabled;
      $("sSound").checked = !!s.sound_enabled;
      $("sTray").checked = !!s.tray_enabled;

      $("fMode").value = s.default_mode || "tg-wallet";
      $("fForm").value = s.default_form || "uq";
      $("fPower").value = String(s.default_power || 65);
      updatePowerLabel();
      $("fThreads").value = String(s.default_threads || 0);
      desiredDevice = s.default_device || 0;
      selectedDeviceKeys = Array.isArray(s.default_devices) ? s.default_devices.slice() : [];
      $("fDevice").value = String(desiredDevice);
      if ($("fBackend")) {
        $("fBackend").value = s.default_backend || "auto";
        syncSegControls("fBackend");
      }
      if ($("sBackend")) {
        $("sBackend").value = s.default_backend || "auto";
        syncSegControls("sBackend");
      }

      // Keep Benchmark controls synced with defaults
      if ($("bMode")) {
        $("bMode").value = s.default_mode || "tg-wallet";
        syncSegControls("bMode");
      }
      if ($("bPower")) $("bPower").value = String(s.default_power || 65);
      syncSegControls("bSec");

      syncSegControls("fMode");
      syncSegControls("fForm");
      syncZeroChip("fThreads");
      syncZeroChip("fTries");
      syncZeroChip("fStopAfter");
      syncZeroChip("sThreads");
      updateAdvancedSummary();
      updateBenchGpuLabel();
      refreshAllTargetPreviews();
      renderAllDevicePickers();
      updateRailSummary();
      applyTheme();
      await loadLang(s.lang || "en");
      renderProfilesTable();
    } catch (e) {
      await loadLang("en");
    }
  }

  async function saveSettings(silent, customToast) {
    var powerVal = parseInt($("sPower").value, 10);
    var payload = {
      v: 1,
      lang: $("sLang").value,
      theme: "dark",
      default_mode: $("sMode").value,
      default_form: $("sForm").value,
      default_net: "mainnet",
      default_power: isNaN(powerVal) ? 65 : powerVal,
      default_threads: parseInt($("sThreads").value, 10) || 0,
      default_device: parseInt($("sDevice").value, 10) || 0,
      default_devices: selectedDeviceKeys.slice(),
      default_cpu_threads: (currentSettings && currentSettings.default_cpu_threads) || 0,
      default_backend: $("sBackend") ? $("sBackend").value : ((currentSettings && currentSettings.default_backend) || "auto"),
      default_verify: true,
      notifications_enabled: !!$("sNotifications").checked,
      sound_enabled: !!$("sSound").checked,
      tray_enabled: !!$("sTray").checked
    };
    try {
      var saved = await api("PUT", "/api/v1/settings", payload);
      currentSettings = saved;
      $("railNotif").checked = !!saved.notifications_enabled;
      syncSegControls("sMode");
      syncSegControls("sForm");
      syncSegControls("sLang");
      applyTheme();
      flashSettingsSaved();
      if (saved.lang && saved.lang !== currentLang) {
        await loadLang(saved.lang);
      }
      if (customToast) showOk(customToast);
      else if (!silent) showOk(tr("settings_saved"));
    } catch (e) {
      showError(e.message);
    }
  }

  /* ==================== SSE + POLLING FALLBACK ==================== */
  function startStream() {
    if (typeof EventSource !== "undefined") {
      var es = new EventSource("/api/v1/events");
      es.addEventListener("status", function (ev) {
        try { renderView(JSON.parse(ev.data)); } catch (e) {}
      });
      es.onerror = function () {
        es.close();
        setTimeout(startPolling, 1000);
      };
    } else {
      startPolling();
    }
  }

  function startPolling() {
    setInterval(async function () {
      try { renderView(await api("GET", "/api/v1/status")); } catch (e) {}
    }, 1500);
  }

  /* ==================== INIT ==================== */
  document.addEventListener("DOMContentLoaded", function () {
    $("railHostInfo").textContent = window.location.host || "127.0.0.1";
    syncSegLabels();
    targetsState = [defaultTarget(0)];
    syncZeroChip("fThreads");
    syncZeroChip("fTries");
    syncZeroChip("fStopAfter");
    syncZeroChip("sThreads");

    var tabBtns = document.querySelectorAll(".tab");
    for (var i = 0; i < tabBtns.length; i++) {
      (function (btn) {
        btn.addEventListener("click", function () {
          switchTab(btn.getAttribute("data-tab"));
        });
      })(tabBtns[i]);
    }

    // Wire both GPU pickers (Search & Settings)
    var pickers = document.querySelectorAll("[data-device-picker]");
    for (var d = 0; d < pickers.length; d++) {
      (function (wrap) {
        var btn = wrap.querySelector(".device-trigger");
        var menu = wrap.querySelector(".device-menu");
        btn.addEventListener("click", function (ev) {
          ev.stopPropagation();
          var wasOpen = !menu.classList.contains("hidden");
          closeAllDeviceMenus();
          if (!wasOpen) {
            var rect = btn.getBoundingClientRect();
            menu.classList.toggle("drop-up", rect.bottom + 220 > window.innerHeight);
            menu.classList.remove("hidden");
            btn.setAttribute("aria-expanded", "true");
          }
        });
      })(pickers[d]);
    }

    // Delegated (i) info trigger + close device menus on outside click
    document.addEventListener("click", function (ev) {
      var target = ev.target;
      var inPicker = false;
      while (target && target !== document) {
        if (target.getAttribute && target.getAttribute("data-device-picker")) inPicker = true;
        if (target.getAttribute && target.getAttribute("data-info")) {
          ev.preventDefault();
          ev.stopPropagation();
          closeAllDeviceMenus();
          openInfoModal(target.getAttribute("data-info"));
          return;
        }
        target = target.parentNode;
      }
      if (!inPicker) closeAllDeviceMenus();
    });

    $("btnCloseInfo").addEventListener("click", closeInfoModal);
    $("infoModal").addEventListener("click", function (ev) {
      if (ev.target === $("infoModal")) closeInfoModal();
    });

    // Wire segmented controls
    var segGroups = document.querySelectorAll("[data-seg-for]");
    for (var s = 0; s < segGroups.length; s++) {
      (function (grp) {
        var targetId = grp.getAttribute("data-seg-for");
        var opts = grp.querySelectorAll(".seg-opt");
        for (var k = 0; k < opts.length; k++) {
          (function (opt) {
            opt.addEventListener("click", function () {
              var sel = $(targetId);
              if (!sel || sel.disabled) return;
              sel.value = opt.getAttribute("data-val");
              sel.dispatchEvent(new Event("change"));
              syncSegControls(targetId);
            });
          })(opts[k]);
        }
      })(segGroups[s]);
    }

    // Wire custom steppers + zero chips
    var steppers = document.querySelectorAll("[data-stepper-for]");
    for (var p = 0; p < steppers.length; p++) {
      (function (st) {
        var id = st.getAttribute("data-stepper-for");
        var inp = $(id);
        var min = parseInt(st.getAttribute("data-min"), 10) || 0;
        var max = parseInt(st.getAttribute("data-max"), 10) || 100;
        var step = parseInt(st.getAttribute("data-step"), 10) || 1;
        function applyVal(v) {
          var clamped = Math.max(min, Math.min(max, v));
          inp.value = String(clamped);
          syncZeroChip(id);
          inp.dispatchEvent(new Event("input"));
        }
        st.querySelector("[data-dec]").addEventListener("click", function () {
          applyVal((parseInt(inp.value, 10) || 0) - step);
        });
        st.querySelector("[data-inc]").addEventListener("click", function () {
          applyVal((parseInt(inp.value, 10) || 0) + step);
        });
        inp.addEventListener("input", function () { syncZeroChip(id); });
      })(steppers[p]);
    }

    $("sLang").addEventListener("change", function () {
      syncSegControls("sLang");
      if (currentSettings) saveSettings(true);
      else loadLang($("sLang").value);
    });
    $("sMode").addEventListener("change", function () { syncSegControls("sMode"); if (currentSettings) saveSettings(true); });
    $("sForm").addEventListener("change", function () { syncSegControls("sForm"); if (currentSettings) saveSettings(true); });
    $("sPower").addEventListener("input", scheduleSettingsSave);
    $("sThreads").addEventListener("input", scheduleSettingsSave);
    $("sSound").addEventListener("change", function () { if (currentSettings) saveSettings(true); });
    $("sTray").addEventListener("change", function () {
      if (currentSettings) saveSettings(true, tr("settings_tray_saved"));
    });

    $("fMode").addEventListener("change", function () { syncSegControls("fMode"); updateRailSummary(); scheduleEstimate(); });
    $("fForm").addEventListener("change", function () {
      syncSegControls("fForm");
      refreshAllTargetPreviews();
      updateRailSummary();
      scheduleEstimate();
    });
    if ($("fBackend")) {
      $("fBackend").addEventListener("change", function () {
        ensureBackendCompatibleWithSelectedDevices();
        syncSegControls("fBackend");
        updateRailSummary();
        scheduleEstimate();
      });
    }
    if ($("sBackend")) {
      $("sBackend").addEventListener("change", function () {
        syncSegControls("sBackend");
        if ($("fBackend")) {
          $("fBackend").value = $("sBackend").value;
          ensureBackendCompatibleWithSelectedDevices(false);
          syncSegControls("fBackend");
        }
        if (currentSettings) saveSettings(true);
      });
    }
    $("fPower").addEventListener("input", function () { updatePowerLabel(); scheduleEstimate(); });
    $("fThreads").addEventListener("input", function () { updateAdvancedSummary(); scheduleEstimate(); });
    $("fTries").addEventListener("input", function () { updateAdvancedSummary(); scheduleEstimate(); });
    $("fStopAfter").addEventListener("input", function () { updateAdvancedSummary(); scheduleEstimate(); });

    async function handleNotifToggle(enabled) {
      $("sNotifications").checked = enabled;
      $("railNotif").checked = enabled;
      if (enabled && typeof Notification !== "undefined" && Notification.permission === "default") {
        try { await Notification.requestPermission(); } catch (e) {}
        updateNotifPermLabel();
      }
      if (currentSettings) saveSettings(true);
    }
    $("railNotif").addEventListener("change", function () { handleNotifToggle(!!$("railNotif").checked); });
    $("sNotifications").addEventListener("change", function () { handleNotifToggle(!!$("sNotifications").checked); });

    $("btnAddTarget").addEventListener("click", function () {
      targetsState.push(defaultTarget(targetsState.length));
      renderTargets();
      scheduleEstimate();
    });

    async function doStart() {
      suppressFirstResumeHit = false;
      try {
        var v = await api("POST", "/api/v1/search/start", buildSpec());
        renderView(v);
        switchTab("dashboard");
        setTimeout(refreshLogs, 800);
      } catch (e) {
        showError(e.message);
      }
    }

    async function doStop() {
      try {
        var v = await api("POST", "/api/v1/search/stop");
        renderView(v);
        setTimeout(refreshLogs, 800);
      } catch (e) {
        showError(e.message);
      }
    }

    $("btnPowerToggle").addEventListener("click", function () {
      if (currentView && currentView.active) {
        doStop();
      } else {
        doStart();
      }
    });

    $("btnCopyLogs").addEventListener("click", function () {
      copyText($("logBox").textContent, $("btnCopyLogs"));
    });
    $("btnRefreshLogs").addEventListener("click", refreshLogs);
    $("btnRefreshJobs").addEventListener("click", loadJobs);
    $("btnMergeJobs").addEventListener("click", mergeSelectedJobs);
    $("btnCancelMerge").addEventListener("click", exitMergeMode);
    $("btnCloseCkpt").addEventListener("click", closeCkptModal);
    $("btnCkptToSearch").addEventListener("click", function () {
      var j = activeCkptJob;
      closeCkptModal();
      if (j) loadJobIntoSearch(j);
    });
    $("btnConfirmResume").addEventListener("click", function () { confirmResume(); });
    $("ckptModal").addEventListener("click", function (ev) {
      if (ev.target === $("ckptModal")) closeCkptModal();
    });
    $("btnCloseDelete").addEventListener("click", closeDeleteModal);
    $("btnConfirmDelete").addEventListener("click", confirmDeleteJob);
    $("confirmDeleteModal").addEventListener("click", function (ev) {
      if (ev.target === $("confirmDeleteModal")) closeDeleteModal();
    });
    $("btnRefreshDevices").addEventListener("click", function () { loadDevices(true); });
    $("btnRunBench").addEventListener("click", runBenchCheck);
    $("btnRunSelftest").addEventListener("click", runSelftestCheck);
    $("btnRunDoctor").addEventListener("click", runDoctorCheck);
    $("btnCopyDiag").addEventListener("click", function () {
      if (lastDoctorReport) copyText(JSON.stringify(lastDoctorReport, null, 2), $("btnCopyDiag"));
    });

    $("btnCloseReveal").addEventListener("click", closeRevealModal);
    $("revealModal").addEventListener("click", function (ev) {
      if (ev.target === $("revealModal")) closeRevealModal();
    });
    $("btnCopyPhrase").addEventListener("click", function () {
      copyText(currentRevealPhrase, $("btnCopyPhrase"));
    });
    $("btnCloseQR").addEventListener("click", closeQRModal);
    $("qrModal").addEventListener("click", function (ev) {
      if (ev.target === $("qrModal")) closeQRModal();
    });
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
      copyText($("qrTextValue").textContent, $("btnCopyQRText"));
    });
    $("btnCloseActivate").addEventListener("click", closeActivateModal);
    $("activateModal").addEventListener("click", function (ev) {
      if (ev.target === $("activateModal")) closeActivateModal();
    });
    $("btnCopyActivateAddr").addEventListener("click", function () {
      copyText($("activateAddrUQ").textContent, $("btnCopyActivateAddr"));
    });
    $("btnActivateQR").addEventListener("click", function () {
      var wrap = $("activateQRWrap");
      var willShow = wrap.classList.contains("hidden");
      wrap.classList.toggle("hidden", !willShow);
      if (willShow && activeActivateCtx && activeActivateCtx.uq) {
        renderQRInto($("activateQRStage"), "ton://transfer/" + activeActivateCtx.uq + "?amount=100000000", 148);
      }
    });
    $("btnActivateFundedCheck").addEventListener("click", function () {
      setActivateFunded(!$("chkActivateFunded").checked);
    });
    $("btnActivateCheck").addEventListener("click", function () { runActivate("check"); });
    $("btnActivateSend").addEventListener("click", function () { runActivate("send"); });
    document.addEventListener("keydown", function (ev) {
      if (ev.key === "Escape") {
        closeAllDeviceMenus();
        if (!$("revealModal").classList.contains("hidden")) closeRevealModal();
        if (!$("infoModal").classList.contains("hidden")) closeInfoModal();
        if (!$("ckptModal").classList.contains("hidden")) closeCkptModal();
        if (!$("confirmDeleteModal").classList.contains("hidden")) closeDeleteModal();
        if (!$("qrModal").classList.contains("hidden")) closeQRModal();
        if (!$("activateModal").classList.contains("hidden")) closeActivateModal();
      }
    });
    document.addEventListener("visibilitychange", function () {
      if (!document.hidden) document.title = baseTitle;
    });
    window.addEventListener("focus", function () {
      document.title = baseTitle;
    });

    loadSettings().then(function () {
      renderTargets();
      return loadDevices(false);
    }).then(function () {
      scheduleEstimate();
      api("GET", "/api/v1/status").then(renderView).catch(function () {});
      startStream();
    });
  });
})();
