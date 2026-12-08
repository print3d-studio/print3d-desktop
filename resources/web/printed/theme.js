// Dark or light: set before anything is drawn. The app says which one (window.P3D_THEME) ahead of every page;
// when the owner changes it in Settings, the app calls P3DSetTheme in the pages that are open.
(function () {
  function set(t) { document.documentElement.setAttribute("data-theme", t === "light" ? "light" : "dark"); }
  window.P3DSetTheme = function (t) { window.P3D_THEME = t; set(t); try { window.dispatchEvent(new Event("p3dtheme")); } catch (e) {} };
  set(window.P3D_THEME || (/[?&]theme=light/.test(location.search) ? "light" : "dark"));
})();
