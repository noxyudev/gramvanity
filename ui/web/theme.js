/* External CSP-safe theme and animation initializer (pre-paint). */
(function () {
  "use strict";
  var root = document.documentElement;
  var themePref = "auto";
  try {
    var savedTheme = window.localStorage.getItem("gv_theme");
    if (savedTheme === "auto" || savedTheme === "dark" || savedTheme === "light") {
      themePref = savedTheme;
    }
  } catch (e) {}
  var effectiveTheme = themePref;
  if (effectiveTheme === "auto") {
    try {
      effectiveTheme = (window.matchMedia && window.matchMedia("(prefers-color-scheme: light)").matches)
        ? "light"
        : "dark";
    } catch (e) {
      effectiveTheme = "dark";
    }
  }
  root.setAttribute("data-theme", effectiveTheme);
  var anim = "full";
  var hasSavedAnim = false;
  try {
    var saved = window.localStorage.getItem("gv_anim");
    if (saved === "full" || saved === "fast" || saved === "off") {
      anim = saved;
      hasSavedAnim = true;
    }
  } catch (e) {}
  if (!hasSavedAnim) {
    try {
      if (window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches) {
        anim = "off";
      }
    } catch (e) {}
  }
  root.setAttribute("data-anim", anim);
  var allowedLangs = {
    "en": "ltr",
    "ru": "ltr",
    "uk": "ltr",
    "zh-CN": "ltr",
    "es": "ltr",
    "tr": "ltr",
    "pt-BR": "ltr",
    "fa": "rtl",
    "ar": "rtl"
  };
  var lang = "en";
  try {
    var savedLang = window.localStorage.getItem("gv_lang");
    if (savedLang && Object.prototype.hasOwnProperty.call(allowedLangs, savedLang)) {
      lang = savedLang;
    }
  } catch (e) {}
  root.lang = lang;
  root.dir = "ltr";
  root.setAttribute("data-text-dir", allowedLangs[lang]);
})();
