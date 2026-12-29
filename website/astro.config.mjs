import { defineConfig } from "astro/config";
export default defineConfig({
  site: "https://alukin.github.io",
  base: "/s7",
  vite: { server: { fs: { allow: [".", "../screenshots"] } } },
});
