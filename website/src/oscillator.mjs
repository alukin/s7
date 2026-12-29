// Illustrative Euler recurrence. The compiled S7 runtime is tested independently.
export function advance({x,q}, rate, delayed) {
  const command = x >= 0.75 ? 0 : x <= 0.25 ? 1 : q;
  const applied = delayed ? q : command;
  return {x:x+(applied-x)/rate, q:command};
}

export function trace(start,rate,delayed,count){
  const states=[start];
  for(let n=0;n<count;n++) states.push(advance(states[n],rate,delayed));
  return states;
}
