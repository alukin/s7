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

export const subjects = [
  ['FN','study/foundations','Signals and systems fundamentals','Trace a sample through a feedback loop, then compare the energy and decay predicted by different integration rules.'],
  ['SP','study/dsp','Digital signal processing labs','Build signals from harmonics, expose aliases, measure filter responses and compare spectral estimators.'],
  ['CT','control-systems','Control system simulation','Move from an RC circuit to feedback design. Test saturation, stability margins, state estimation and robust control.'],
  ['IN','study/inference','Signal detection and estimation','Find a delayed echo, recover a pulse in noise and test how well a Kalman filter estimates hidden state.'],
  ['SDR','study/sdr','Software-defined radio labs','Follow complex samples through detection, synchronization and OFDM. Start with the supplied recordings and simulations.'],
  ['AU','study/audio','Audio DSP and guitar effects','Inspect stereo samples and delay, then combine clipping, filtering and echoes in a guitar pedalboard.']
] as const;

// Keep stable public paths even when authors revise the guide titles.
const slugs:Record<string,string>={
  SP03:'sampling-and-aliasing', CT05:'pid-controller-windup',
  ...Object.fromEntries(['iq-rotation','carrier-sampling','windowed-psd','receiver-imbalance','complex-downconversion','channel-decimation','automatic-gain-control','am-detection','iq-frequency','ook-ask','binary-fsk','bpsk-pam','qpsk-and-qam-constellations','pulse-shaping','error-rates','carrier-acquisition','symbol-timing','frame-synchronization','channel-equalization','ofdm-cyclic-prefix','ofdm-pilots','cable-link','mode-s','receiver-clocks'].map((s,i)=>['SDR'+String(i+1).padStart(2,'0'),s])),
  ...Object.fromEntries(['wav-playback','audio-monitoring','tone-equalizer','feedback-delay','reverberation','guitar-overdrive','audio-dynamics','chorus-and-flanger','tremolo-and-vibrato','pitch-and-time','fft-convolution','guitar-pedalboard'].map((s,i)=>['AU'+String(i+1).padStart(2,'0'),s]))
};
export function labPath(id:string){
  const item = catalog.flat().find(l=>l.id===id);
  if(!item) throw Error('Unknown lab '+id);
  return 'study/'+(slugs[id] || item.path.split('/')[1].slice(5));
}
export const labs = catalog.flat().map(item=>{
  const folder=item.path.slice(0,item.path.lastIndexOf('/')+1);
  const diagrams=readdirSync(resolve(base,folder)).filter(f=>f.endsWith('.s7diagram')).sort();
  if(!diagrams.length)throw Error('No diagram for '+item.id);
  const subject=subjects.find(([prefix])=>item.id.startsWith(prefix))!;
  const source=item.path.endsWith('.md')?read(item.path):'';
  const title=source?source.split('\n')[0].replace(/^#\s+\w+\s+[—·–-]\s+/,''):diagramsTitle(item.id);
  return {...item,slug:labPath(item.id),title,subject,folder,diagrams,source};
});
function diagramsTitle(id:string){
  return id==='AU01'?'Stereo WAV playback and sample order':'Audio monitoring and one-sample delay';
}
