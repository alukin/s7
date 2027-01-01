import type {Page} from './pages-data';
import naturalNumbers from './foundation/natural-numbers.md?raw';
import sampling from './foundation/causal-sampling.md?raw';
import continuous from './foundation/continuous-signals.md?raw';
import references from './foundation/references.md?raw';

const section='scientific-foundation';
const papers:Page[]=[
  {
    slug:section+'/from-natural-numbers-to-dynamical-systems',
    title:'From Natural Numbers to Dynamical Systems: The Mathematical Foundations of S7',
    description:'Why can a simulated LC circuit gain energy? Follow two integer counters through causal feedback, numerical integration and a phase-error bound for an oscillator.',
    parent:section, kind:'article', body:naturalNumbers
  },
  {
    slug:section+'/causal-sampling',
    title:'Causal Sampling and Reconstruction: A Time-Domain Approach',
    description:'How fast must we sample a voltage to reproduce it with 0.1% relative RMS error? Derive a sharp RMS error bound and test a DAC and one integrator in S7.',
    parent:section, kind:'article', body:sampling
  },
  {
    slug:section+'/from-natural-numbers-to-continuous-signals',
    title:'From Natural Numbers to Continuous Signals',
    description:'How can a finite list of integers describe a continuous voltage? Construct a pulse from integer comparisons and test it against a 60 dB error budget in S7.',
    parent:section, kind:'article', body:continuous
  },
  {
    slug:section+'/references',
    title:'References and acknowledgements',
    description:'The books, papers and lectures behind S7, with notes on how we used them and thanks to their authors.',
    parent:section, kind:'article', body:references
  }
];
export const foundation:Page[]=[
  {
    slug:section, title:'Scientific foundation', kind:'hub',
    description:'The mathematics behind S7, from the rules for a single step to the accuracy of a complete simulation.',
    body:'How much of a machine’s state must we keep to predict what a probe will read? When does a feedback diagram have a unique next state? These articles develop the arguments and include calculations you can reproduce.',
    links:papers.map(p=>p.slug)
  },
  ...papers
];
