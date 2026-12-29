export const base = '/s7/';
export const origin = 'https://alukin.github.io';
export const root = 'https://github.com/alukin/s7';
export const docs = root + '/blob/main/';
export const release = '0.3.1';
export const download = root + '/releases/tag/v' + release;
export const homeTitle = 'S7 — Signals, systems and causal computation';
export const homeDescription = 'S7 explores causal computation as a foundation for physical modeling. Build block diagrams, simulate signals and systems, and compare predictions with measurements.';
export const href = (slug:string) => base + (slug ? slug+'/' : '');
