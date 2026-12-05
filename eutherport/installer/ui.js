const el = id => document.getElementById(id);
let lang = localStorage.getItem('atlantis-language') || 'sv';
let message = ['', ''], busy = false, audioContext, analyser;
const text = (sv,en) => lang === 'sv' ? sv : en;
const steps = [
    ['Läs skivan','Read disc'], ['Översätt spelkoden','Translate game code'],
    ['Kompilera','Compile'], ['Länka körfilen','Link executable'],
    ['Överför till PS4','Transfer to PS4'], ['Montera spelpaketet','Assemble game package']
];
let step = -1, started = 0;
function showElapsed() {
    const seconds = Math.floor((performance.now() - started) / 1000);
    el('elapsed').textContent = Math.floor(seconds/60) + ' min ' + String(seconds%60).padStart(2,'0') + ' s';
}
function showStep() {
    el('step-info').hidden = step < 0;
    el('step').textContent = step < 0 ? '' : text('Steg ','Step ') + (step+1) + ' / ' + steps.length + ' · ' + text(...steps[step]);
    el('next').textContent = busy && step >= 0 && step+1 < steps.length ? text('Nästa steg · ','Up next · ') + text(...steps[step+1]) : '';
}
function liftProgress([kind,done,total,module]) {
    const counts = done.toLocaleString(lang) + ' / ' + total.toLocaleString(lang);
    const subject = module ? ' · ' + module : '';
    switch (kind) {
        case 'module': report('Förbereder modul '+(done+1)+' av '+total+subject,'Preparing module '+(done+1)+' of '+total+subject,done/total); break;
        case 'scan': report('Följer spelkoden · '+done.toLocaleString(lang)+' instruktioner hittade'+subject,'Tracing game code · '+done.toLocaleString(lang)+' instructions found'+subject); break;
        case 'references': report('Söker funktionsreferenser i modul '+(done+1)+' av '+total+subject,'Scanning references in module '+(done+1)+' of '+total+subject,done/total); break;
        case 'functions': report('Översatta funktioner · '+counts+subject,'Functions translated · '+counts+subject,done/total); break;
        case 'write': report('Skrivna koddelar · '+counts,'Code chunks written · '+counts,done/total); break;
    }
}
function labels() {
    showStep();
    document.documentElement.lang = lang;
    for (const n of document.querySelectorAll('[data-sv]')) n.textContent = n.dataset[lang];
    for (const key of ['sv','en']) el(key).setAttribute('aria-pressed',String(key===lang));
    el('status').textContent = text(...message);
    el('sound').textContent = el('song').paused ? text('▷ Spela musik','▷ Play music') : text('Ⅱ Pausa musik','Ⅱ Pause music');
}
function report(sv,en,fraction) {
    message=[sv,en]; labels();
    el('progress').hidden=fraction===undefined;
    if (fraction===null) el('progress').removeAttribute('value');
    else if (fraction!==undefined) el('progress').value=fraction;
}
for (const key of ['sv','en']) el(key).onclick=()=>{lang=key;localStorage.setItem('atlantis-language',key);labels();};
async function play() {
    if (!audioContext) {
        audioContext=new AudioContext(); analyser=audioContext.createAnalyser();
        analyser.fftSize=128;
        audioContext.createMediaElementSource(el('song')).connect(analyser).connect(audioContext.destination);
    }
    await Promise.all([audioContext.resume(),el('song').play()]);
}
el('sound').onclick=()=>{if(el('song').paused) play().catch(labels); else el('song').pause();};
el('song').onplay=el('song').onpause=labels;
el('song').volume=.5;
function unlock(e) {
    if (e.target.closest?.('#sound')) return;
    if (el('song').paused) play().catch(labels);
}
for (const evt of ['pointerdown','keydown']) document.addEventListener(evt,unlock,{once:true});
play().catch(labels);
const eq=el('fft').getContext('2d'), sea=el('water').getContext('2d'), bins=new Uint8Array(64);
const still=matchMedia('(prefers-reduced-motion: reduce)').matches;
function frame(now) {
    const w=sea.canvas.clientWidth,h=sea.canvas.clientHeight;
    if(w!==sea.canvas.width || h!==sea.canvas.height){sea.canvas.width=w;sea.canvas.height=h;}
    sea.clearRect(0,0,w,h);
    for(let i=0;i<36;i++){
        const t=still?0:now*.000025, x=w*((i*.618034+.018*Math.sin(i+t*5))%1), y=h*(1-((i*.317+t*(.4+i%4/5))%1));
        sea.fillStyle='rgba(184,238,216,'+(.12+i%5*.055)+')';
        sea.beginPath();sea.arc(x,y,1+i%3*.55,0,Math.PI*2);sea.fill();
    }
    eq.clearRect(0,0,136,32);
    if(analyser && !el('song').paused){analyser.getByteFrequencyData(bins);eq.fillStyle='#92d7c6';for(let i=0;i<24;i++){let b=bins[i*2]/8;eq.fillRect(i*5,32-b,3,b);}}
    requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
function newJob() {
    const worker=new Worker('/build/worker.js');
    return {worker,run(payload,onProgress){return new Promise((resolve,reject)=>{
        worker.onmessage=e=>{
            if (e.data.type === 'progress') { onProgress?.(e.data.detail); return; }
            if (e.data.ok) resolve(e.data); else reject(Error(e.data.error));
        };
        worker.onerror=e=>reject(Error(e.message));
        worker.postMessage({...payload,baseUrl:location.origin});
    });}};
}
async function request(path,opts) {
    const r=await fetch(path,opts);if(!r.ok)throw Error('HTTP '+r.status+' '+path.split('?')[0]);return r;
}
function uploadFile(path, body, onProgress) {
    return new Promise((resolve,reject) => {
        const xhr = new XMLHttpRequest();
        xhr.open('POST', path);
        xhr.upload.onprogress = e => onProgress(e.loaded);
        xhr.onload = () => xhr.status >= 200 && xhr.status < 300 ? resolve() : reject(Error('HTTP '+xhr.status));
        xhr.onerror = xhr.onabort = () => reject(Error(text('Anslutningen till PS4 avbröts','Connection to PS4 interrupted')));
        xhr.send(body);
    });
}
async function openCache(){
    return new Promise(resolve=>{try{
        const r=indexedDB.open('atlantis-wasm',1);r.onupgradeneeded=()=>r.result.createObjectStore('objects');
        r.onsuccess=()=>resolve(r.result);r.onerror=()=>resolve(null);
    }catch{resolve(null);}});
}
function cached(db,key,value){
    if (!db) return;
    return new Promise(resolve=>{try{
        const store=db.transaction('objects',value?'readwrite':'readonly').objectStore('objects');
        const r=value?store.put(value,key):store.get(key);
        r.onsuccess=()=>resolve(r.result);r.onerror=()=>resolve();
    }catch{resolve();}});
}
const moduleNames=['lithtech.exe','myproj/client.dll','myproj/cshell.dll','myproj/object.lto','d3d.ren','server.dll','ltmsg.dll','myproj/CRes.dll','myproj/SRes.dll','myproj/clientfx.fxd'];
async function install(selection) {
    if (busy) return;
    busy=true; step=0; started=performance.now(); showElapsed();
    const clock=setInterval(showElapsed,1000);
    for(const id of ['pick','folder','zip'])el(id).disabled=true;
    const workers=[];
    const job=()=>{const j=newJob();workers.push(j.worker);return j;};
    let phase='media';
    try {
        report('Läser skivan …','Reading disc …',null);
        let files=Array.from(selection);
        if(files.length===1 && /\.zip$/i.test(files[0].name))files=await discFromZip(files[0]);
        const bin=files.find(f=>/\.bin$/i.test(f.name)), cue=files.find(f=>/\.cue$/i.test(f.name));
        const media=await (await request('/build/media.json')).json();
        if(!cue || bin?.size!==media['media/Atlantis.bin'].size)throw Error('BIN + CUE');
        let cueBytes=new Uint8Array(await cue.arrayBuffer());
        if (sha256Hex(cueBytes)!==media['media/Atlantis.cue'].sha) {
            const lines=new TextDecoder().decode(cueBytes).trim().split(/\r?\n/).map(s=>s.trim().replace(/\s+/g,' '));
            if(!/^FILE ".+" BINARY$/i.test(lines[0]))throw Error('CUE');
            lines[0]='FILE "Atlantis.bin" BINARY';
            cueBytes=new TextEncoder().encode(lines.map((l,i)=>i===0?l:(/^TRACK/i.test(l)?'  ':'    ')+l.toUpperCase()).join('\r\n')+'\r\n');
            if(sha256Hex(cueBytes)!==media['media/Atlantis.cue'].sha)throw Error('CUE');
        }
        const modules={};
        for(const n of moduleNames){const p='game/'+n,bytes=await discFile(bin,media[p]);if(sha256Hex(bytes)!==media[p].sha)throw Error(n);modules[p]=bytes;}
        phase='build';
        step=1;
        report('Laddar översättaren från PS4 …','Loading the translator from PS4 …');
        const translator=job();
        const {out}=await translator.run({type:'translate',modules},liftProgress);
        translator.worker.terminate();
        const rows=(await (await request('/build/objects.tsv')).text()).trim().split('\n').map(l=>l.trim().split(/\s+/));
        step=2; report('Kontrollerar sparade objekt …','Checking cached objects …',0);
        const db=await openCache(), objects={};let at=0,done=0,reused=0;
        async function compile(){
            const compiler=job();
            try{
                while(at<rows.length){
                    const [obj,size,sha]=rows[at++],unit=obj.replace(/\.o$/,'.c');
                    let bytes=await cached(db,sha);
                    if(!bytes || bytes.length!==+size || sha256Hex(bytes)!==sha){
                        const r=await compiler.run({type:'compile',unit,objName:obj,extraFiles:{'gen/funcs.h':out['funcs.h'],['gen/'+unit]:out[unit]}});
                        if(r.sha!==sha || r.bytes.length!==+size)throw Error(obj);
                        bytes=r.bytes;await cached(db,sha,bytes);
                    } else {
                        reused++;
                    }
                    objects[obj]=bytes;delete out[unit];done++;
                    const total = done+' / '+rows.length;
                    report('Klara objekt · '+total+' · '+reused+' från cache',
                           'Objects ready · '+total+' · '+reused+' cached',done/rows.length);
                }
            }finally{compiler.worker.terminate();}
        }
        await Promise.all(Array.from({length:Math.min(3,navigator.hardwareConcurrency||1)},compile));
        db?.close();
        step=3;
        report('Länkar körfilen för PS4 …','Linking the PS4 executable …',null);
        const linker=job(),linked=await linker.run({type:'link',objects});linker.worker.terminate();
        const [size,sha]=(await (await request('/build/executable.tsv')).text()).trim().split(/\s+/);
        if(linked.sha!==sha || linked.eboot.length!==+size)throw Error('eboot.bin');
        phase='upload'; step=4;
        const paths=['media/Atlantis.bin','media/Atlantis.cue',...Object.keys(media).filter(p=>!p.startsWith('media/'))];
        let count=0;
        for(const p of paths){
            report('Överför '+(count+1)+' / '+paths.length+' · '+p,'Transferring '+(count+1)+' / '+paths.length+' · '+p,count/paths.length);
            const query='?path='+encodeURIComponent(p);
            if(!(await (await request('/has'+query)).json()).has){
                const body=p===paths[0]?bin:p===paths[1]?cueBytes:p.startsWith('images/')?out[p.slice(7)]:await discFile(bin,media[p]);
                if(!body)throw Error(p);
                if (media[p].size >= 2*1024*1024) {
                    const mib = bytes => (bytes/1048576).toFixed(1);
                    const progress = sent => {
                        const detail = ' · '+p+' · '+mib(sent)+' / '+mib(media[p].size)+' MiB';
                        report('Skickar fil '+(count+1)+' av '+paths.length+detail,
                               'Sending file '+(count+1)+' of '+paths.length+detail,sent/media[p].size);
                    };
                    await uploadFile('/upload/file'+query,body,progress);
                } else {
                    await request('/upload/file'+query,{method:'POST',body});
                }
            }
            count++;
        }
        step=5;
        report('Monterar och verifierar spelpaketet …','Assembling and verifying the game package …',null);
        await request('/upload/eboot.bin',{method:'POST',body:linked.eboot});
        report('Klart. Installera Atlantis-JVP-0.12.pkg via Package Installer på din PS4.','Ready. Install Atlantis-JVP-0.12.pkg using Package Installer on your PS4.',1);
    }catch(e){
        const err=String(e.message).slice(0,260);
        if(phase==='media')report('Kontrollera att BIN och CUE kommer från den svenska 14-spårsskivan. '+err,'Check that BIN and CUE are from the Swedish 14-track disc. '+err);
        else report('Installationen avbröts. Välj skivan igen för att försöka på nytt. '+err,'Installation interrupted. Select the disc again to retry. '+err);
    }finally{
        clearInterval(clock);showElapsed();workers.forEach(w=>w.terminate());busy=false;showStep();
        for(const id of ['pick','folder','zip'])el(id).disabled=false;
    }
}
for(const [button,input] of [['pick','files'],['folder','dirs'],['zip','archive']]){
    el(button).onclick=()=>el(input).click();
    el(input).onchange=e=>{if(e.target.files.length)install(Array.from(e.target.files));e.target.value='';};
}
document.body.ondragover=e=>e.preventDefault();
document.body.ondrop=e=>{e.preventDefault();install(e.dataTransfer.files);};
labels();
