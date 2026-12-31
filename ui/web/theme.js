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
})();
