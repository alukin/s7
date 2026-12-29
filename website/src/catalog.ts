// Read the packaged curriculum at build time. Never fetch course content.
import { readFileSync, readdirSync, existsSync } from "node:fs";
import { resolve } from "node:path";
const base = resolve("../s7l2/education");
const read = (path: string) => readFileSync(resolve(base, path), "utf8");
const lab = (id: string, title: string, path: string) => {
  if (!title || !existsSync(resolve(base, path)))
    throw Error("Missing S7 lab " + id);
  return { id, title: title.trim(), path };
};
const ee = [
  ...read("index.md").matchAll(
    /^\| ([A-Z]{2}\d{2}): ([^|]+).*?\[Student lab\]\((labs\/[^)]+)\)/gm,
  ),
].map(([, id, title, path]) => lab(id, title, path));
const diagrams: Record<string, string> = {
  AU01: "WAV playback",
  AU02: "Live audio monitoring",
};
function collection(track: string, pattern: RegExp) {
  return readdirSync(resolve(base, track))
    .filter((id) => pattern.test(id))
    .sort()
    .map((id) => {
      const folder = track + "/" + id + "/";
      const guide = folder + "README.md";
      if (diagrams[id] && !existsSync(resolve(base, guide)))
        return lab(
          id,
          diagrams[id] + " (diagram)",
          folder + "identity.s7diagram",
        );
      return lab(id, read(guide).split("\n")[0].split(" · ")[1], guide);
    });
}
export const catalog = [
  ee,
  collection("mit-sdr", /^SDR\d\d$/),
  collection("mit-audio", /^AU\d\d$/),
];
const ids = new Set(catalog.flat().map((l) => l.id));
if (
  catalog.some((list, i) => list.length !== [48, 24, 12][i]) ||
  ids.size !== 84
)
  throw Error(
    "Check lab IDs and update the Study section for the new curriculum.",
  );
