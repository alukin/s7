# S7 project site

Use Node.js 24. From this directory run `npm ci` and `npm run dev`.
Visit the printed localhost URL under `/s7/`. For a production check, run
`npm run build` and `npm run preview`. Check mobile navigation, gallery
dialogs, release links and play/pause with reduced motion enabled.

Set Settings → Pages → Source to GitHub Actions once. The S7 website
workflow publishes the static build to https://alukin.github.io/s7/
on changes to this directory, screenshots, teaching materials or the workflow on main.
For manual deployment select Actions → S7 website → Run workflow on main.

Update src/config.ts and the platform lists in src/pages/index.astro and src/pages-data.ts
when shipping a new version. Images come from the repository screenshot tour.
The browser animation is an independent midpoint approximation for illustration.

## Publishing and verification

The route list in src/pages-data.ts drives the HTML, social cards and sitemap.
Use slugs relative to the project home and keep established public URLs stable.
The study catalog reads the electrical engineering index and SDR and audio directories.
AU01 and AU02 use offline instructions in src/audio.ts until their own README files exist.
The Markdown renderer resolves relative paths against each source directory.
Add guides to the catalog before linking them as on-site pages.

The build runs check-site.mjs against dist. It checks the internal link graph,
anchor targets, canonical URLs, metadata, lab links, local repository paths and
share images. It does not probe remote services. The sitemap lives at
https://alukin.github.io/s7/sitemap.xml. GitHub Pages serves this project under
/s7/, so a project-level robots.txt cannot control the host root.

## Scientific foundation

Register papers in src/foundation.ts and keep their Markdown under
src/foundation/. The page template supplies the title and the section
directory. Use level-two headings for the contents, inline dollar delimiters
and separate double-dollar lines for displays. Split long equations with
gathered or aligned. KaTeX generates HTML and MathML at build time.
Use absolute links for external sources and /s7/ paths for local figures.
