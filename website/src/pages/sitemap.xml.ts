import {pages} from '../pages-data';
import {origin,href} from '../config';
export function GET(){
  const urls=['',...pages.map(p=>p.slug)].map(slug=>'<url><loc>'+origin+href(slug)+'</loc></url>');
  return new Response('<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n'+urls.join('\n')+'\n</urlset>',{headers:{'Content-Type':'application/xml'}});
}
