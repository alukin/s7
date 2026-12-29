import sharp from 'sharp';
import {pages} from '../../pages-data';
import {homeTitle} from '../../config';

export function getStaticPaths(){
  return [{slug:'home',title:homeTitle,kind:'project'},...pages].map(({slug,title,kind})=>({
    params:{name:slug.replaceAll('/','-')},props:{title,kind}
  }));
}
function escape(s:string){
  return s.replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;');
}
export async function GET({props:{title,kind}}){
  const lines=[''];
  for(const word of title.split(' ')){
    if((lines.at(-1)+' '+word).length>27)lines.push('');
    lines[lines.length-1]=(lines.at(-1)+' '+word).trim();
  }
  const label=kind==='lab'?'Laboratory':kind==='article'?'Engineering article':'Signals and systems';
  const svg=`<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="630">
    <defs><pattern id="grid" width="42" height="42" patternUnits="userSpaceOnUse">
      <path d="M42 0H0V42" fill="none" stroke="#d7e2ff"/></pattern></defs>
    <rect width="1200" height="630" fill="#f5f8ff"/>
    <rect width="1200" height="630" fill="url(#grid)"/>
    <g font-family="DejaVu Sans, sans-serif" fill="#124be4">
    <text x="68" y="105" font-size="54" font-weight="bold">S7</text>
    <text x="185" y="101" font-size="31">${label}</text>
    <path d="M866 89h64l26-49 41 101 31-63h101" fill="none" stroke="#124be4" stroke-width="9" stroke-linejoin="round"/>
    ${lines.map((s,i)=>`<text x="68" y="${335+(i-(lines.length-1)/2)*77}" fill="#101e36" font-size="61" font-weight="bold">${escape(s)}</text>`).join('')}
    <text x="68" y="562" font-size="31">Draw it. Run it. Measure it.</text>
    </g></svg>`;
  return new Response(await sharp(Buffer.from(svg)).png({compressionLevel:6}).toBuffer(),{headers:{'Content-Type':'image/png'}});
}
