// Keep every guide and link usable without JavaScript.
(() => {
  const menu = document.querySelector(".menu");
  const nav = document.querySelector("#nav");
  const compact = matchMedia("(max-width: 860px)");
  function showMenu(open) {
    menu.hidden = !compact.matches;
    menu.setAttribute("aria-expanded", String(open));
    nav.hidden = compact.matches && !open;
  }
  showMenu(false);
  compact.addEventListener("change", () => showMenu(false));
  menu.addEventListener("click", () => showMenu(nav.hidden));
  nav.addEventListener("click", () => showMenu(false));
  document.addEventListener("keydown", event => {
    if (event.key === "Escape" && compact.matches && !nav.hidden) {
      showMenu(false);
      menu.focus();
    }
  });

  // Older instructions use both #android and #s-android, likewise on desktop.
  const platforms = [...document.querySelectorAll(".platforms details")];
  if (platforms.length) {
    function openPlatform() {
      const target = location.hash.slice(1).replace(/^s-/, "");
      const chosen = platforms.find(panel => panel.id === "s-" + target);
      if (!chosen) return;
      chosen.open = true;
      chosen.scrollIntoView({ block: "start" });
    }
    openPlatform();
    window.addEventListener("hashchange", openPlatform);
  }

  const search = document.querySelector("#q");
  if (search) {
    const found = document.querySelector("#found");
    const jump = document.querySelector(".jump");
    const groups = [...document.querySelectorAll(".feats section")].map(section => {
      const heading = section.querySelector("h2").textContent;
      const rows = [...section.querySelectorAll("li")].map(item => ({
        item, text: (heading + " " + item.innerText).toLowerCase()
      }));
      return { section, rows };
    });
    function filterFeatures() {
      const words = search.value.trim().toLowerCase().split(/\s+/).filter(Boolean);
      let count = 0;
      for (const { section, rows } of groups) {
        let matches = 0;
        for (const { item, text } of rows) {
          item.hidden = !words.every(word => text.includes(word));
          if (!item.hidden) matches++;
        }
        section.hidden = !matches;
        count += matches;
      }
      jump.hidden = words.length > 0;
      found.textContent = !words.length ? "" : count ? count + " found" : "No results. Try a shorter term.";
    }
    search.parentElement.hidden = false;
    search.addEventListener("input", filterFeatures);
    filterFeatures();
  }
})();
