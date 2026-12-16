
// station.js — DS Download Station dump -> demos.bin, all client-side.
// no dependencies: pass in an lzo1x decompressor (e.g. the `lzo1x` npm package).

export const DEMOS_PART_OFFSET = 0x1a0000;
export const DEMOS_PART_SIZE   = 0x660000;
export const MAX_LABEL = 23;

export function bannerTitle(nds) {
  const dv = new DataView(nds.buffer, nds.byteOffset, nds.byteLength);
  const iconOff = dv.getUint32(0x68, true);
  if (!iconOff || iconOff + 0x340 > nds.length) return "";
  const b = nds.subarray(iconOff, Math.min(iconOff + 0xA40, nds.length));
  let t = "";
  for (let i = 0x240; i < 0x340; i += 2) {
    const c = b[i] | (b[i + 1] << 8);
    if (c === 0) break;
    t += String.fromCharCode(c);
  }
  return t.split(/\r?\n/).map(s => s.trim()).filter(Boolean).join(" / ");
}

export function shortLabel(title, index) {
  const first = (title || "").split(" / ")[0].trim();
  return (first || `demo ${index}`).slice(0, MAX_LABEL);
}


// the lzo1x streams in a station cart can end with a byte or two of trailing
// junk that strict decoders reject — retry with the tail trimmed
function tryDecompress(decompress, src, expected) {
  const attempt = (buf) => {
    try { return decompress(buf, expected); } catch (e) {
      return decompress(buf);        // length-mismatch style errors: accept the short result (zero padded later)
    }
  };
  try { return attempt(src); } catch (e) {
    for (let cut = 1; cut <= 8; cut++) {
      try { return attempt(src.subarray(0, src.length - cut)); } catch (e2) {}
    }
    throw e;
  }
}

// rom: Uint8Array of a Download Station cart dump; decompress(buf, expectedOutSize) -> Uint8Array
export function extractStation(rom, decompress) {
  const dv = new DataView(rom.buffer, rom.byteOffset, rom.byteLength);
  const fatOff = dv.getUint32(0x48, true), fatSize = dv.getUint32(0x4C, true);
  const n = Math.floor(fatSize / 8);
  const out = [];
  let skipped = 0;
  for (let i = 0; i < n; i++) {
    const s = dv.getUint32(fatOff + i * 8, true), e = dv.getUint32(fatOff + i * 8 + 4, true);
    if (!(e > s) || e > rom.length) continue;
    const blob = rom.subarray(s, e);
    if (blob.length < 0x14 || blob[0] !== 0x4c || blob[1] !== 0x5a || blob[2] !== 0x4f || blob[3] !== 0x6e) continue; // "LZOn"
    const bdv = new DataView(blob.buffer, blob.byteOffset, blob.byteLength);
    const decsz = bdv.getUint32(8, false);
    if (decsz < 0x200 || decsz > 0x800000) { skipped++; continue; }
    let raw;
    try { raw = tryDecompress(decompress, blob.subarray(0x10), decsz); } catch (err) { skipped++; continue; }
    let nds = raw;
    if (nds.length < decsz) { const p = new Uint8Array(decsz); p.set(nds); nds = p; }   // zero pad the lzo tail
    else if (nds.length > decsz) nds = nds.slice(0, decsz);
    const title = bannerTitle(nds) || ("demo " + i);
    out.push({ index: i, title, label: shortLabel(title, i), nds });
  }
  return { demos: out, skipped };
}

// items: [{label, nds}] -> KDS1 archive (same format as tools/pack_demos.py)
export function packDemos(items) {
  const hdr = 8 + 32 * items.length;
  let total = (hdr + 15) & ~15;
  const offs = [];
  for (const it of items) { offs.push(total); total += (it.nds.length + 15) & ~15; }
  if (total > DEMOS_PART_SIZE) throw new Error(`too big: ${total} > ${DEMOS_PART_SIZE}`);
  const out = new Uint8Array(total);
  const dv = new DataView(out.buffer);
  out.set([0x4b, 0x44, 0x53, 0x31], 0);            // "KDS1"
  dv.setUint32(4, items.length, true);
  const enc = new TextEncoder();
  items.forEach((it, i) => {
    const e = 8 + i * 32;
    out.set(enc.encode(it.label.slice(0, MAX_LABEL)), e);
    dv.setUint32(e + 24, offs[i], true);
    dv.setUint32(e + 28, it.nds.length, true);
    out.set(it.nds, offs[i]);
  });
  return out;
}
