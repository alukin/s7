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
document
  .querySelectorAll<HTMLButtonElement>("[data-panel]")
  .forEach((button) => {
    const panel = document.getElementById(
      button.dataset.panel!,
    ) as HTMLDialogElement;
    button.onclick = () => panel.showModal();
    panel.onclick = (e) => {
      if (e.target === panel) panel.close();
    };
  });

// Midpoint integration for the browser illustration only.
const canvas = document.querySelector("canvas")!;
const ctx = canvas.getContext("2d")!;
const path = document.createElement("canvas");
path.width = canvas.width;
path.height = canvas.height;
const pen = path.getContext("2d")!;
const points: number[][] = [];
let x = 1,
  y = 1,
  z = 1;
const h = 0.005;
for (let i = 0; i < 24000; i++) {
  const a = x + h * 5 * (y - x),
    b = y + (h / 2) * (x * (28 - z) - y),
    c = z + (h / 2) * (x * y - (8 * z) / 3);
  x += h * 10 * (b - a);
  y += h * (a * (28 - c) - b);
  z += h * (a * b - (8 * c) / 3);
  if (i < 2000) continue;
  const u = 550 + 26 * x,
    v = 885 - 18 * z;
  points.push([u, v]);
  if (i === 2000) pen.beginPath();
  pen.lineTo(u, v);
  if (i % 200 === 199) {
    pen.strokeStyle = "rgba(13,72,239,0.59)";
    pen.lineWidth = 1.65;
    pen.stroke();
    pen.beginPath();
    pen.moveTo(u, v);
  }
}
const pause = document.querySelector<HTMLButtonElement>("#pause")!;
let moving = !matchMedia("(prefers-reduced-motion: reduce)").matches;
let index = 1200,
  last = 0,
  frame = 0;
function draw(now: number) {
  if (last) index = (index + Math.min(50, now - last) * 0.078) % points.length;
  last = now;
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  ctx.drawImage(path, 0, 0);
  const [u, v] = points[Math.floor(index)];
  ctx.beginPath();
  ctx.arc(u, v, 10, 0, 2 * Math.PI);
  ctx.fillStyle = "#ff6626";
  ctx.fill();
  ctx.lineWidth = 4;
  ctx.strokeStyle = "white";
  ctx.stroke();
  if (moving) frame = requestAnimationFrame(draw);
}
function refresh() {
  cancelAnimationFrame(frame);
  pause.textContent = moving ? "Ⅱ" : "▶";
  pause.setAttribute(
    "aria-label",
    moving ? "Pause animation" : "Play animation",
  );
  last = 0;
  draw(performance.now());
}
pause.onclick = () => {
  moving = !moving;
  refresh();
};
refresh();
new IntersectionObserver(([entry]) => {
  if (entry.isIntersecting) refresh();
  else cancelAnimationFrame(frame);
}).observe(canvas);
