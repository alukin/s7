export const base = '/s7/';
export const origin = 'https://alukin.github.io';
export const root = 'https://github.com/alukin/s7';
export const docs = root + '/blob/main/';
export const release = '0.3.1';
export const download = root + '/releases/tag/v' + release;
export const homeTitle = 'S7 — Open-source simulator for signals and systems';
export const homeDescription = 'Build executable block diagrams, simulate feedback and analyze real signals with S7, an open-source engineering workbench for Windows and Linux.';
export const href = (slug:string) => base + (slug ? slug+'/' : '');
