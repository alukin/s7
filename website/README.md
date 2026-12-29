# S7 project site

Use Node.js 24. From this directory run `npm ci` and `npm run dev`.
Visit the printed localhost URL under `/s7/`. For a production check, run
`npm run build` and `npm run preview`. Check mobile navigation, gallery
dialogs, release links and play/pause with reduced motion enabled.

Set Settings → Pages → Source to GitHub Actions once. The S7 website
workflow publishes the static build to https://alukin.github.io/s7/
on changes to this directory, screenshots or the workflow on main.
For manual deployment select Actions → S7 website → Run workflow on main.

Update the release constant and platform descriptions in src/pages/index.astro
when shipping a new version. Images come from the repository screenshot tour.
The browser animation is an independent midpoint approximation for illustration.
