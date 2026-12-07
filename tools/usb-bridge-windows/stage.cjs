const fs=require('node:fs');const path=require('node:path');
const root=path.resolve(__dirname,'../..');const out=path.join(__dirname,'vendor');
for(const relative of ['tools/usb-bridge','openclaw-kubik/src','firmware/main/portal_tess.js','firmware/main/portal.css']){
 const src=path.join(root,relative),dest=path.join(out,relative);fs.mkdirSync(path.dirname(dest),{recursive:true});fs.cpSync(src,dest,{recursive:true,filter:p=>!p.includes('node_modules')&&!p.endsWith('.test.mjs')});
}
