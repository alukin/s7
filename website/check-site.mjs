import {readFileSync,existsSync,readdirSync} from 'node:fs';
import {parse} from 'parse5';
import assert from 'node:assert/strict';

const site='https://alukin.github.io/s7/';
const urls=[...readFileSync('dist/sitemap.xml','utf8').matchAll(/<loc>(.*?)<\/loc>/g)].map(m=>m[1]);
const titles=new Set(),descriptions=new Set(),images=new Set(),graph=new Map(),ids=new Map();
const local=url=>'dist/'+decodeURIComponent(url.slice(site.length));
const fragments=[];
let labCount=0;
for(const url of urls){
  assert(url.startsWith(site)&&url.endsWith('/'),url);
  const elements=[];
  function walk(n){
    if(n.tagName)elements.push({tag:n.tagName,...Object.fromEntries(n.attrs.map(a=>[a.name,a.value])),text:n.childNodes[0]?.value});
    n.childNodes?.forEach(walk);
  }
  walk(parse(readFileSync(local(url)+'index.html','utf8')));
  const one=filter=>{
    const matches=elements.filter(filter);
    assert.equal(matches.length,1,url+' '+filter);
    return matches[0];
  };
  one(e=>e.tag==='h1');
  one(e=>e.tag==='nav'&&e.id==='nav');
  assert(elements.some(e=>e.href==='/s7/scientific-foundation/'),url);
  if(elements.some(e=>'data-paper' in e)){
    assert(elements.some(e=>e.tag==='math'),url+' missing MathML');
    assert(!elements.some(e=>e.class?.includes('katex-error')),url+' invalid equation');
  }
  const title=one(e=>e.tag==='title').text;
  const desc=one(e=>e.name==='description').content;
  const image=one(e=>e.property==='og:image').content;
  assert(title&&desc&&image.startsWith(site)&&existsSync(local(image)),url);
  assert.equal(one(e=>e.rel==='canonical').href,url);
  assert.equal(one(e=>e.property==='og:url').content,url);
  titles.add(title); descriptions.add(desc); images.add(image);
  const data=JSON.parse(one(e=>e.type==='application/ld+json').text);
  assert.equal(data[0].url,url);
  if(url!==site)assert.equal(data[1].itemListElement.at(-1).item,url);
  ids.set(url,new Set(elements.map(e=>e.id).filter(Boolean)));
  const links=new Set();
  for(const e of elements){
    if(e.tag==='img')assert(e.alt||e.src.endsWith('s7.svg'),url);
    if(!e.href&&!e.src)continue;
    const target=new URL(e.href||e.src,url);
    if(target.hostname==='github.com'&&/^\/alukin\/s7\/(blob|tree)\/main\//.test(target.pathname)){
      assert(existsSync('../'+decodeURIComponent(target.pathname.split('/main/')[1])),url+' '+target);
    }
    if(target.origin!==new URL(site).origin)continue;
    const path=target.origin+target.pathname;
    assert(path.startsWith(site),url+' '+path);
    if(path.endsWith('/')){
      assert(urls.includes(path),url+' '+path);
      if(e.tag==='a')links.add(path);
      if(target.hash)fragments.push([path,decodeURIComponent(target.hash.slice(1))]);
    }else assert(existsSync(local(path)),path);
  }
  if(elements.some(e=>e["data-lab"])){
    const id=one(e=>e["data-lab"])["data-lab"];
    assert(title.includes(id),url);
    labCount++;
    assert(elements.some(e=>e.href?.endsWith('.s7diagram')),url);
    assert(elements.some(e=>e.href?.startsWith('https://ocw.mit.edu/')),url);
  }
  graph.set(url,links);
}
for(const [path,id] of fragments) assert(ids.get(path).has(id),path+'#'+id);
const reachable=new Set([site]);
for(const url of reachable)for(const link of graph.get(url))reachable.add(link);
assert.equal(labCount,84);
for(const collection of [reachable,titles,descriptions,images])assert.equal(collection.size,urls.length);
assert.equal(readdirSync('dist',{recursive:true}).filter(name=>name.endsWith('.html')).length,urls.length);
console.log('Verified '+urls.length+' linked pages, metadata and social cards, including '+labCount+' labs.');

// Boundary cases from the RC relaxation study, including inclusive ties.
import {advance,trace} from './src/oscillator.mjs';
for(const [x,q,direct,delayed] of [
  [0.5,1,9/16,9/16],[0.5,0,7/16,7/16],
  [0.75,1,21/32,25/32],[0.25,0,11/32,7/32]
]){
  assert.equal(advance({x,q},8,false).x,direct);
  assert.equal(advance({x,q},8,true).x,delayed);
}
for(const rate of [8,32,128,512]){
  for(const delayed of [false,true]){
    const run=trace({x:0.5,q:1},rate,delayed,4*rate);
    assert.equal(run.length,4*rate+1);
    assert(run.every(s=>s.x>=0&&s.x<=1));
    assert(run.some(s=>s.x>=0.75)&&run.some(s=>s.x<=0.25));
  }
}
