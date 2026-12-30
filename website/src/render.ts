import { unified } from 'unified';
import parse from 'remark-parse';
import math from 'remark-math';
import katex from 'rehype-katex';
import gfm from 'remark-gfm';
import html from 'remark-rehype';
import stringify from 'rehype-stringify';
import {visit} from 'unist-util-visit';
import Slugger from 'github-slugger';
import {posix,resolve} from 'node:path';
import {existsSync} from 'node:fs';
import {docs,href,root} from './config';
import {labs} from './catalog';

const guides=new Map(labs.filter(l=>l.source).map(l=>[l.path,l.slug]));
const folder='s7l2/education/';
const plain=(n:any):string=>n.value??n.children?.map(plain).join('')??'';
export function render(source:string,guide='', contents?:[string,string][]) {
  const slugger=new Slugger();
  const parser=unified().use(parse).use(gfm);
  if(contents)parser.use(math);
  const tree=parser.parse(source);
  if(guide && tree.children[0]?.type==='heading')tree.children.shift();
  visit(tree,'heading',node=>{
    const label=plain(node);
    const id=slugger.slug(label);
    node.data={hProperties:{id}};
    if(node.depth===2)contents?.push([id,label]);
  });
  visit(tree,node=>{
    if(node.type!=='link' && node.type!=='image')return;
    if(/^(https?:|mailto:|#|\/s7\/)/.test(node.url))return;
    if(!guide)throw Error('Unexpected relative link '+node.url);
    const [file,anchor]=node.url.split('#');
    const target=posix.normalize(posix.join(folder,posix.dirname(guide),decodeURIComponent(file)));
    if(target.startsWith('../')||!existsSync(resolve('..',target)))throw Error(guide+' missing '+target);
    const local=target.startsWith(folder)&&guides.get(target.slice(folder.length));
    const url=local?href(local):node.type==='image'?root+'/raw/main/'+target:docs+target;
    node.url=url+(anchor?'#'+anchor:'');
  });
  const renderer=unified().use(html);
  if(contents)renderer.use(katex);
  renderer.use(stringify);
  return renderer.stringify(renderer.runSync(tree));
}
