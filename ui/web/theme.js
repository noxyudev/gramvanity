/* External CSP-safe theme and animation initializer (pre-paint). */
(function () {
  "use strict";
  var root = document.documentElement;
  root.setAttribute("data-theme", "dark");
  var anim = "full";
  try {
    var saved = window.localStorage.getItem("gv_anim");
    if (saved === "full" || saved === "fast" || saved === "off") {
      anim = saved;
    }
  } catch (e) {}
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
