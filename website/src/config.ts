export const base = '/s7/';
export const origin = 'https://alukin.github.io';
export const root = 'https://github.com/alukin/s7';
export const docs = root + '/blob/main/';
export const release = '0.3.1';
export const download = root + '/releases/tag/v' + release;
export const homeTitle = 'S7 — Signals, systems and causal computation';
export const homeDescription = 'Explore causal computing in S7. Simulate a circuit, build a stereo FM receiver with SoapySDR or prototype audio and video processing with PipeWire and GStreamer.';
export const href = (slug:string) => base + (slug ? slug+'/' : '');
