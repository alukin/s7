import whyS7 from './why-s7-is-not-another-simulink.md?raw';
import aiDevelopment from './ai-assisted-development.md?raw';
import overview from './execution/distributed.md?raw';
import localExecution from './execution/local-execution.md?raw';
import distributedExecution from './execution/distributed-execution.md?raw';
import {foundation} from './foundation';
import {causality} from "./causality";
import {topics} from './topics';
import {labs,subjects,labPath} from './catalog';
import {articles} from './articles';
import {docs,download,release,href} from './config';

export interface Page {
  slug:string; title:string; description:string; kind:'hub'|'article'|'lab'|'software';
  body:string; parent?:string; links?:string[]; image?:string; alt?:string;
  lab?:typeof labs[number];
}
const research='s7l2/docs/NUMERICAL_RESULTS_INDEX.md';
const essay=(id:string)=>'articles/'+id;
const gallery=[
  ['Lorenz attractor','07-lorenz-overview','lorenz/lorenz_attractor','Run 40 seconds at 4 kHz. Compare the nearby initial conditions in Scope, then open the base trajectory to inspect the two lobes in 3D.'],
  ['Buck converter','02-buck-diagram','buck/buck_pid_load_step','Trace the voltage feedback path through the PID controller. Inspect voltage_scope around the load step and measure the time it takes to recover.'],
  ['AM detection','05-am-live-spectrum','signal_measurement/am_coherent_detection','Open message_live and run for 2 seconds at 10 kHz. Locate the carrier and both sidebands before comparing the original and recovered waveforms.'],
  ['RLC frequency response','11-rlc-bode','frequency_response/rlc','Run 2 seconds at 1,024 Hz and inspect the captured impulse in Frequency response. Compare the peak with the analytical second-order reference.'],
  ['Chirp spectrogram','09-chirp-stft','time_frequency/chirp','Run 8 seconds at 1,024 Hz. Follow the spectral ridge through time. A full-record spectrum shows which frequencies occurred but loses their order.'],
  ['Fourier synthesis','13-fourier-synthesis','SP01','Open SP01 under File → Open Labs. Run 2 seconds at 128 Hz. Compare the one-, three- and five-term sums with the 2 Hz square wave.']
];
export const examples=gallery.map(([title,image,file,body])=>({title,image,body,
 url:file==='SP01'?href(labPath(file)):docs+'s7l2/examples/'+file+'.s7diagram'}));
const hubs:Page[]=[
 {slug:'contact',kind:'hub',title:'Contact & community',
 description:'Have a question about S7, a result you want to challenge or an idea for a joint experiment? Get in touch with the authors or join the discussion on GitHub.',
 body:`## Research and teaching

I wrote the first version of S7 in 1993. I still enjoy hearing what happens when someone takes a diagram from a textbook, runs it and gets an unexpected result.

If you are using S7 in a course, building a radio receiver or comparing a simulation with a measurement, [send me an email](mailto:alukin@gmail.com). I welcome proposals for joint research, student projects and lab exercises.

## Questions and contributions

- [Ask a question in GitHub Discussions](https://github.com/alukin/s7/discussions) or share a diagram, a measurement or a different interpretation of a result.
- [Report a bug or request a feature](https://github.com/alukin/s7/issues). For a bug, include your S7 version, operating system, the smallest diagram that reproduces it and what you expected to see.
- [Explore the S7 repository](https://github.com/alukin/s7) to build the software, improve the documentation or contribute code.

GitHub posts are public. Please remove credentials and private data from diagrams, logs and screenshots before sharing them.`},
 {slug:'articles/why-s7-is-not-another-simulink',kind:'article',parent:'articles',
 title:'Why S7 is not another Simulink',
 description:'Oleksiy Lukin traces S7 from a PWM regulator to a research question. How much mathematics can we build from simple causal Elements?',
 body:whyS7,links:['distributed/local-execution','scientific-foundation/from-natural-numbers-to-dynamical-systems','distributed/distributed-execution']},
 {slug:'articles/ai-assisted-development',kind:'article',parent:'articles',
 title:'How I develop S7 with AI',
 description:'Oleksiy Lukin on writing the core by hand, asking one AI to review another’s code and checking both against mathematics.',
 body:aiDevelopment},
 {slug:'study',kind:'hub',title:'Study signals and systems with 84 S7 labs',
 description:'Choose a practical lab in signal processing, control, radio or audio. Use a free MIT OpenCourseWare reading and test your prediction in S7 Studio.',
 body:`## Where to start

New to block diagrams? Begin with [one sample of memory](/s7/study/unit-delay/). It takes about 30 minutes and needs no hardware. For a first spectrum experiment, try [Fourier synthesis](/s7/study/fourier-synthesis/).

Open **File → Open Labs…** in Studio and choose the lab ID. In Studio Help, follow the diagram link to make a writable copy with the supporting files. Predict one output before running the model, then vary one setting and explain the change.

The 48 electrical engineering labs cover foundations, DSP, control and inference. The 24 radio labs and 12 audio labs extend that work to complete signal chains. S7 contributors wrote these exercises independently. MIT does not sponsor or endorse S7.`,
 links:subjects.map(s=>s[1])},
 {slug:'simulation',kind:'hub',title:'Block diagram simulation with S7',
 description:'Build a causal feedback model, run it in Studio and check the first samples against a difference equation. Then compare integration rules and sample rates.',
 body:`## Build a running sum with feedback

Start a diagram with a constant 1 V source and a summing block. Return the output through a one-sample delay initialized to zero and a gain of 0.5. Connect a Scope to the output and to the delayed value. [FN01](/s7/study/unit-delay/) provides the complete diagram.

Run for two seconds at 10 Hz. The first sum is 1 V because the delay still holds zero. One step later the stored value contributes half a volt. The sequence approaches 2 V. If your first point is zero, check whether you also delayed the input.

## Choose the next experiment

Change the initial state to separate natural and forced response. To study numerical integration, keep the physical time constant fixed and vary the sample interval. For a distributed graph, identify which state makes each feedback loop causal before choosing node boundaries.`,
 links:[labPath('FN01'),labPath('FN02'),essay('causal-feedback'),essay('sample-rate-and-time'),'distributed']},
 {slug:'distributed',kind:'hub',title:'Cause and effect in S7',
 description:'Follow the current around a feedback loop to see how S7 finds a starting point, orders calculations and shares work across computers.',
 body:overview,links:[essay('causal-feedback'),'simulation',labPath('SDR24')]},
 {slug:'distributed/local-execution',parent:'distributed',kind:'article',
 title:'How S7 executes a diagram on one computer',
 description:'Calculate two steps of a series RLC circuit, see why execution order preserves the result and explore a PWM voltage regulator.',
 body:localExecution},
 {slug:'distributed/distributed-execution',parent:'distributed',kind:'article',
 title:'How S7 executes a diagram across computers',
 description:'Trace two messages through a feedback loop and explore how the C++ reference runtime and an experimental Python node can work together.',
 body:distributedExecution},
 {slug:'examples',kind:'hub',title:'Engineering simulation examples in S7 Studio',
 description:'Run six S7 examples covering nonlinear dynamics, feedback, AM radio, RLC circuits, spectrograms and Fourier synthesis. Inspect the traces in Studio.',
 body:`Open **File → Example Diagrams…** in Studio for the first five models. Double-click an observer to inspect its output. The final example is a teaching lab. These [Studio captures](${docs}screenshots/README.md) come from several S7 versions, so some controls may have moved.`,
 links:['simulation','study','articles']},
 {slug:'articles',kind:'hub',title:'Engineering articles',
 description:'Explore the ideas behind S7, from analog computers and causal feedback to the way we build and test the software.',
 body:'Start with the story of a PWM regulator, or follow the feedback loop in an interactive experiment.',
 links:['articles/why-s7-is-not-another-simulink','causal-computation','causal-computation/engineering','articles/avk-6','articles/ai-assisted-development']},
 {slug:'numerical-accuracy',kind:'hub',title:'Numerical accuracy and solver verification',
 description:'Examine S7 integration error, precision and convergence against analytical references, including cases where two implementations agree on a wrong result.',
 body:`## Agreement is only the first check

A discrete recurrence tests whether the implementation executed its update correctly. An analytical solution tests whether that update approximates the intended system. In the [earlier nonlinear study](${docs}s7_numeric_correctness/REPORT.md), eight matched pendulum runs agreed bit for bit with an independent trapezoid implementation yet predicted the wrong sampled regime.

## Results from the 0.3.1 development cycle

| Test | Observation | What to check |
|---|---|---|
| RC pulse, 1,024 Hz, F128 | Maximum voltage error of 4.647e−16 V for Gauss and 2.790e−15 V for classical RK4 | Both pulse edges lie on samples |
| RC edge between samples, 128 Hz | Snapping introduced 3.899 mV of error | Compare the requested and applied edge times |
| Harmonic oscillator, F64 | Smallest observed Gauss error at 2,048 Hz on this grid | Higher rates can accumulate more rounding error |
| Sampled relay oscillator | All 80 runs matched the sampled reference at each publication | Sampled switching and continuous switching are different references |

These measurements describe specific fixtures. The [numerical results index](${docs}${research}) identifies source revisions, build profiles and reproduction commands. Consult the [limitations register](${docs}s7_numeric_correctness/KNOWN_NUMERICAL_LIMITATIONS.md) alongside the [latest precision checks](${docs}s7l2/docs/NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun).`,
 links:articles.slice(0,3).map(a=>essay(a.id))},
 {slug:'download',kind:'software',title:'Download S7 for Windows and Linux',
 description:'Get S7 Studio and the headless runtime for Linux or Windows. Choose a portable build or a distribution package and run your first feedback model.',
 body:`## Select a package for S7 ${release}

[Open the GitHub release files](${download}) and download the matching package and SHA256SUMS. Compare the checksum using sha256sum on Linux or Get-FileHash with SHA256 on Windows.

| Platform | Package | First launch |
|---|---|---|
| Windows 10 or later, x86-64 | Windows ZIP | Extract the whole archive and open s7studio.exe |
| Linux x86-64 with compatible libraries | Linux tar.gz | Extract and run ./s7studio in the extracted directory |
| Fedora 45 x86-64 | RPM | Install matching s7 and s7-studio packages |
| Ubuntu 26.04 LTS amd64 | DEB | Install matching s7 and s7-studio packages |

The portable Windows build includes PortAudio. The portable Linux build also supports SDR. Check the [installation guide](${docs}s7l2/docs/INSTALL.md) for exact commands, dependencies and troubleshooting. For other environments see the [source build guide](${docs}s7l2/README.md#build).

## Verify your first run

In Studio select **File → Open Labs…** and choose FN01. Run the saved diagram at 10 Hz for two seconds. The first three outputs should be 1 V, 1.5 V and 1.75 V. This exercise needs no radio, microphone or network device.`,
 links:[labPath('FN01'),'examples','study']}
];
const lessons=[
 'Use FN01–FN03 to follow the first sample and the initial state. In FN05–FN08 keep the physical model fixed while testing different integration rules.',
 'Try SP01 before SP03. Then compare leakage and window normalization in SP08 and SP09 before interpreting short-time spectra.',
 'Start with CT01–CT03 to establish the plant response. CT04 and CT05 add control and saturation. Use CT07 to check the stability margins before tuning a compensator.',
 'Begin with repeated measurements in IN01. After estimating delays and power spectra, use IN05 to compare missed detections and false alarms.',
 'Start with SDR01 to verify the sign of frequency in I/Q data. Then try the AM receiver in SDR08. The later labs assume familiarity with Fourier analysis, filtering and probability.',
 'Start offline with the stereo fixtures. Compare the time and frequency views before changing a parameter. In AU12, isolate each stage by bypassing the others.'
];
const subjectsPages:Page[]=subjects.map(([prefix,slug,title,description],i)=>({
 slug,title,description,kind:'hub',parent:'study',body:lessons[i],
 links:labs.filter(l=>l.subject[0]===prefix).map(l=>l.slug)
}));
export const pages:Page[]=[...foundation,...causality,...hubs,...subjectsPages,
 ...articles.map(a=>({slug:essay(a.id),title:a.title,description:a.description,
 kind:'article' as const,parent:'articles',body:a.body,links:[labPath(a.lab),labs.find(l=>l.id===a.lab)!.subject[1]]})),
 ...labs.map(lab=>({
   slug:lab.slug,title:lab.title+' · '+lab.id,kind:'lab' as const,parent:lab.subject[1],
   description:topics[lab.id]
     ? topics[lab.id]+' in S7. '+lab.title+(/[?!]$/.test(lab.title)?' ':'. ')+'Run lab '+lab.id+' and compare your prediction with the measured response.'
     : 'Run '+lab.id+' in S7 Studio. Explore '+lab.title+' with the supplied diagrams, inputs and verification notes.',
   body:lab.source,lab
 }))
];
export const bySlug=new Map(pages.map(p=>[p.slug,p]));
if(bySlug.size!==pages.length)throw Error('Duplicate page slug');
