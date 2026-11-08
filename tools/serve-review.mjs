// Loopback-only review server; forwards to local workerd, never production.
import http from 'node:http';
import {readFile} from 'node:fs/promises';
import {resolve,extname,sep} from 'node:path';
const assets=resolve('../home-monitor-dashboard/assets');
const types={'.html':'text/html; charset=utf-8','.js':'application/javascript; charset=utf-8','.css':'text/css','.svg':'image/svg+xml','.png':'image/png','.ico':'image/x-icon','.webmanifest':'application/manifest+json'};
http.createServer(async(req,res)=>{try{
  const path=new URL(req.url,'http://127.0.0.1:8792').pathname;
  if(path.startsWith('/api/v1/')){
    const chunks=[];for await(const chunk of req)chunks.push(chunk);const body=Buffer.concat(chunks),headers={...req.headers};delete headers.host;delete headers.origin;delete headers.connection;delete headers['content-length'];
    const upstream=await fetch('http://127.0.0.1:8791'+req.url,{method:req.method,headers,...(body.length?{body}:{})});res.writeHead(upstream.status,{'Content-Type':upstream.headers.get('Content-Type')||'application/json','Cache-Control':'no-store',...(upstream.headers.has('ETag')?{ETag:upstream.headers.get('ETag')}:{})});res.end(Buffer.from(await upstream.arrayBuffer()));return;
  }
  const file=resolve(assets,'.'+(path==='/'?'/index.html':path));if(!file.startsWith(assets+sep)){res.writeHead(403).end();return;}
  let bytes=await readFile(file);if(path==='/js/dashboard.js')bytes=Buffer.from(bytes.toString().replace('https://smart-home-api-v2.mykola-taran-88.workers.dev/api/v1','http://127.0.0.1:8792/api/v1'));
  res.writeHead(200,{'Content-Type':types[extname(file)]||'application/octet-stream','Cache-Control':'no-store'});res.end(bytes);
}catch{res.writeHead(404).end('Not Found');}}).listen(8792,'127.0.0.1',()=>console.log('Local dashboard review: http://127.0.0.1:8792 (test password: taron-local-review-only)'));
