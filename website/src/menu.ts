const menu = document.querySelector("#menu")!;
const nav = document.querySelector("nav")!;
function expand(open: boolean) {
  nav.classList.toggle("open", open);
  menu.setAttribute("aria-expanded", String(open));
}
menu.addEventListener("click", () => expand(!nav.classList.contains("open")));
nav.addEventListener("click", () => expand(false));
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") expand(false);
});
