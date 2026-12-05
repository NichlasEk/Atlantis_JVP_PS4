// Mode 1 raw sectors carry 2048 payload bytes at offset 16 of each 2352-byte sector.
async function discFile(bin, rec) {
    const raw = new Uint8Array(rec.stored);
    const first = rec.sector + Math.floor(rec.offset / 2048);
    const skip = rec.offset % 2048;
    const count = Math.ceil((rec.stored + skip) / 2048);
    const sectors = new Uint8Array(await bin.slice(first*2352, (first+count)*2352).arrayBuffer());
    let pos = 0;
    for (let i=0; pos<raw.length; i++) {
        const start = i === 0 ? skip : 0;
        const n = Math.min(2048-start,raw.length-pos);
        raw.set(sectors.subarray(i*2352+16+start,i*2352+16+start+n),pos);
        pos += n;
    }
    if (!rec.compressed) return raw;
    const result = new Uint8Array(rec.size);
    let at = 0, out = 0;
    while (at < raw.length) {
        const n = raw[at] | raw[at+1]<<8;
        at += 2;
        if (!n || at+n > raw.length) throw Error('CAB');
        const block = raw.subarray(at,at+n);
        const inflate = parts => new Response(new Blob(parts).stream().pipeThrough(new DecompressionStream('deflate-raw'))).arrayBuffer();
        let data;
        try { data = await inflate([block]); }
        catch { data = await inflate([block, new Uint8Array(1)]); }
        result.set(new Uint8Array(data),out);
        out += data.byteLength;
        at += n;
    }
    if (out !== rec.size) throw Error('CAB');
    return result;
}

// Read only the ZIP directory and selected BIN/CUE members (classic, unencrypted ZIP).
async function discFromZip(zip) {
    const tail = new Uint8Array(await zip.slice(-65557).arrayBuffer());
    const v = new DataView(tail.buffer);
    let end = tail.length-22;
    while (end>=0 && v.getUint32(end,true)!==0x06054b50) end--;
    if (end<0) throw Error('ZIP');
    const off = v.getUint32(end+16,true), len = v.getUint32(end+12,true);
    const dir = new DataView(await zip.slice(off,off+len).arrayBuffer());
    const found = [];
    for (let p=0; p<dir.byteLength;) {
        if (dir.getUint32(p,true)!==0x02014b50) throw Error('ZIP');
        const namesize=dir.getUint16(p+28,true);
        const name = new TextDecoder().decode(new Uint8Array(dir.buffer,p+46,namesize));
        if (/\.(bin|cue)$/i.test(name) && !name.includes('__MACOSX')) {
            const local=dir.getUint32(p+42,true), stored=dir.getUint32(p+20,true), method=dir.getUint16(p+10,true);
            if ((dir.getUint16(p+8,true)&1) || ![0,8].includes(method)) throw Error('ZIP');
            const h=new DataView(await zip.slice(local,local+30).arrayBuffer());
            const start=local+30+h.getUint16(26,true)+h.getUint16(28,true);
            let blob=zip.slice(start,start+stored);
            if (method===8) blob=await new Response(blob.stream().pipeThrough(new DecompressionStream('deflate-raw'))).blob();
            found.push(new File([blob],name.split('/').pop()));
        }
        p+=46+namesize+dir.getUint16(p+30,true)+dir.getUint16(p+32,true);
    }
    return found;
}
