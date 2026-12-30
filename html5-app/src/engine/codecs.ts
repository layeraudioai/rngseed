import {
  ByteReader,
  ByteWriter,
  U64_MASK,
  crc32Update,
  lcg32,
  mix64,
  next64,
  seqAdvance,
  step32,
  unmix64,
  word32LE,
  word64LE,
} from './codec-util';
import { lz4CompressBlock, lz4DecompressSafe } from './lz4';

// Reversible byte-plane transform, optionally delta-coded within each plane.
export function byteTransform(
  src: Uint8Array,
  stride: number,
  delta: boolean,
  inverse: boolean
): Uint8Array {
  const out = new Uint8Array(src.length);
  let k = 0;
  for (let lane = 0; lane < stride; lane++) {
    let prev = 0;
    for (let j = lane; j < src.length; j += stride) {
      if (inverse) {
        let v = src[k++];
        if (delta) v = (v + prev) & 255;
        out[j] = v;
        prev = v;
      } else {
        const v = src[j];
        out[k++] = delta ? (v - prev) & 255 : v;
        prev = v;
      }
    }
  }
  return out;
}

// MPEG Layer III frame length parser matching mp3.hpp
export function mp3FrameSize(data: Uint8Array, pos: number): number {
  const n = data.length - pos;
  if (n < 4) return 0;
  const a = data[pos];
  const b = data[pos + 1];
  const c = data[pos + 2];
  const v = (b >>> 3) & 3;
  const rate = (c >>> 2) & 3;
  const br = c >>> 4;
  if (a !== 255 || (b & 224) !== 224 || v === 1 || ((b >>> 1) & 3) !== 1 || rate === 3 || br === 0 || br === 15) {
    return 0;
  }
  const rates = [44100, 48000, 32000];
  const high = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320];
  const low = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160];
  const hz = Math.floor(rates[rate] / (v === 3 ? 1 : v === 2 ? 2 : 4));
  return Math.floor((v === 3 ? 144000 * high[br] : 72000 * low[br]) / hz) + ((c >>> 1) & 1);
}

export function mp3Shuffle(src: Uint8Array): Uint8Array | null {
  const offsets: number[] = [];
  let p = 0;
  const n = src.length;
  while (p + 4 <= n) {
    let f = mp3FrameSize(src, p);
    if (!f || f > n - p || !mp3FrameSize(src, p + f)) {
      p++;
      continue;
    }
    do {
      offsets.push(p);
      p += f;
      f = mp3FrameSize(src, p);
    } while (f && f <= n - p);
  }
  if (offsets.length < 8) return null;
  const out = new ByteWriter(n + offsets.length * 2 + 16);
  out.putVarint(offsets.length);
  let last = 0;
  for (const x of offsets) {
    out.putVarint(x - last);
    last = x;
  }
  for (let lane = 0; lane < 4; lane++) {
    for (const x of offsets) out.putByte(src[x + lane]);
  }
  last = 0;
  for (const x of offsets) {
    out.writeBytes(src, last, x - last);
    last = x + 4;
  }
  out.writeBytes(src, last, n - last);
  return out.toUint8Array();
}

export function mp3Unshuffle(src: Uint8Array, n: number): Uint8Array {
  const r = new ByteReader(src);
  const count = r.getVarintNum();
  if (n < 32 || count < 8 || count > Math.floor(n / 4)) {
    throw new Error('Invalid MP3 frame count');
  }
  const offsets: number[] = [];
  let last = 0;
  for (let j = 0; j < count; j++) {
    const d = r.getVarintNum();
    if (d > n - last || last + d > n - 4 || (j > 0 && d < 4)) {
      throw new Error('Invalid MP3 offset');
    }
    last += d;
    offsets.push(last);
  }
  const out = new Uint8Array(n);
  for (let lane = 0; lane < 4; lane++) {
    for (const x of offsets) {
      const b = r.getByte();
      if (b < 0) throw new Error('Truncated MP3 data');
      out[x + lane] = b;
    }
  }
  last = 0;
  for (const x of offsets) {
    r.readInto(out, last, x - last);
    last = x + 4;
  }
  r.readInto(out, last, n - last);
  if (!r.eof) throw new Error('Extra MP3 data');
  return out;
}

// Conservative PNG text metadata removal matching metadata.hpp
function be32(data: Uint8Array, off: number): number {
  return (
    ((data[off] << 24) |
      (data[off + 1] << 16) |
      (data[off + 2] << 8) |
      data[off + 3]) >>>
    0
  );
}

export function stripPngMetadata(
  input: Uint8Array,
  limit: number
): { data: Uint8Array; removed: number } {
  const total = input.length;
  if (total < 8) return { data: input, removed: 0 };
  const sig = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
  for (let i = 0; i < 8; i++) {
    if (input[i] !== sig[i]) return { data: input, removed: 0 };
  }
  const out = new ByteWriter(total);
  out.writeBytes(input, 0, 8);
  let pos = 8;
  let removed = 0;
  let first = true;
  let idat = false;
  const maxChunk = 4 * 1024 * 1024;
  while (total - pos >= 12) {
    const n = be32(input, pos);
    const type = String.fromCharCode(
      input[pos + 4],
      input[pos + 5],
      input[pos + 6],
      input[pos + 7]
    );
    if (n > maxChunk || n + 12 > total - pos) {
      return { data: input, removed: 0 };
    }
    const check = be32(input, pos + 8 + n);
    const calc =
      (~crc32Update(
        crc32Update(0xffffffff, input, pos + 4, 4),
        input,
        pos + 8,
        n
      )) >>>
      0;
    if (calc !== check) return { data: input, removed: 0 };
    if (first && (type !== 'IHDR' || n !== 13)) return { data: input, removed: 0 };
    if (!first && type === 'IHDR') return { data: input, removed: 0 };
    first = false;
    if (type === 'IDAT') idat = true;
    const bytes = n + 12;
    const drop =
      (type === 'tEXt' || type === 'zTXt' || type === 'iTXt') &&
      bytes <= limit - removed;
    if (drop) {
      removed += bytes;
    } else {
      out.writeBytes(input, pos, bytes);
    }
    pos += bytes;
    if (type === 'IEND') {
      if (n === 0 && idat && pos === total) {
        return { data: out.toUint8Array(), removed };
      }
      return { data: input, removed: 0 };
    }
  }
  return { data: input, removed: 0 };
}

// Procedural block encoder matching rng.cpp (kinds 4, 5, 6, 7)
export function proceduralEncode(
  src: Uint8Array,
  level: number
): { kind: number; data: Uint8Array } | null {
  const n = src.length;
  if (n < 2) return null;

  let allSame = true;
  for (let i = 1; i < n; i++) {
    if (src[i] !== src[0]) {
      allSame = false;
      break;
    }
  }
  if (allSame) {
    return { kind: 4, data: new Uint8Array([src[0]]) };
  }

  let bestKind = 0;
  let bestData: Uint8Array | null = null;
  const consider = (kind: number, data: Uint8Array) => {
    if (data.length > 0 && data.length < n && (!bestData || data.length < bestData.length)) {
      bestKind = kind;
      bestData = data;
    }
  };

  // Arithmetic byte ramp
  const delta = (src[1] - src[0]) & 255;
  let match = true;
  for (let j = 2; j < n; j++) {
    if (src[j] !== ((src[0] + j * delta) & 255)) {
      match = false;
      break;
    }
  }
  if (match) consider(5, new Uint8Array([src[0], delta]));

  // xorshift32
  if (n >= 8) {
    let x = word32LE(src, 0);
    match = true;
    for (let j = 0; j < n; j++) {
      if (j > 0 && j % 4 === 0) x = step32(x);
      if (src[j] !== ((x >>> (8 * (j % 4))) & 255)) {
        match = false;
        break;
      }
    }
    if (match) consider(7, src.slice(0, 4));
  }

  // KMP shortest repeating period
  const cap = Math.min(n - 1, level * 256);
  if (cap >= 1 && n <= 2 * 1024 * 1024) {
    const pi = new Int32Array(n);
    for (let j = 1; j < n; j++) {
      let k = pi[j - 1];
      while (k > 0 && src[j] !== src[k]) k = pi[k - 1];
      if (src[j] === src[k]) k++;
      pi[j] = k;
    }
    const period = n - pi[n - 1];
    if (period <= cap) consider(6, src.slice(0, period));
  }

  return bestData ? { kind: bestKind, data: bestData } : null;
}

// Hybrid encoder/decoder matching hybrid.hpp (kind=8)
function seqWord(data: Uint8Array, pos: number, be: boolean): bigint {
  let v = 0n;
  for (let j = 0; j < 8; j++) {
    v |= BigInt(data[pos + j]) << BigInt(8 * (be ? 7 - j : j));
  }
  return v;
}

function generatedByte(
  mode: number,
  state: { v: bigint },
  j: number
): number {
  const w = mode === 3 || mode === 4 ? 4 : 8;
  if (j > 0 && j % w === 0) {
    if (mode === 3) state.v = BigInt(step32(Number(state.v & 0xffffffffn)));
    else if (mode === 4) state.v = BigInt(lcg32(Number(state.v & 0xffffffffn)));
    else if (mode === 5) state.v = next64(state.v);
    else state.v = (state.v + 0x9e3779b97f4a7c15n) & U64_MASK;
  }
  const out = mode === 6 ? mix64(state.v) : state.v;
  return Number((out >> BigInt(8 * (j % w))) & 0xffn);
}

export function hybridEncode(
  src: Uint8Array,
  level: number,
  advanced = false
): Uint8Array {
  const end = src.length;
  const out = new ByteWriter(Math.min(end, 65536));
  let pos = 0;
  let literal = 0;

  const emitRec = (len: number, mode: number, payload: Uint8Array) => {
    out.putVarint(len);
    out.putVarint(mode);
    out.putVarint(payload.length);
    out.writeBytes(payload);
  };

  const flush = (e: number) => {
    if (e <= literal) return;
    const slice = src.subarray(literal, e);
    const z = lz4CompressBlock(slice, level >= 6);
    if (z && z.length < slice.length) {
      emitRec(slice.length, 7, z);
    } else {
      emitRec(slice.length, 0, slice);
    }
  };

  while (pos + 32 <= end) {
    let bestLen = 0;
    let bestMode = 0;
    let bestPayload: Uint8Array = new Uint8Array(0);

    const offer = (len: number, mode: number, payload: Uint8Array) => {
      if (
        len >= 32 &&
        len > payload.length + 12 &&
        len - payload.length > bestLen - bestPayload.length
      ) {
        bestLen = len;
        bestMode = mode;
        bestPayload = payload;
      }
    };

    // Constant fill
    let k = 1;
    while (pos + k < end && src[pos + k] === src[pos]) k++;
    if (k >= 32) offer(k, 1, new Uint8Array([src[pos]]));

    // Byte ramp
    const d = (src[pos + 1] - src[pos]) & 255;
    k = 2;
    while (pos + k < end && src[pos + k] === ((src[pos] + k * d) & 255)) k++;
    if (k >= 32) offer(k, 2, new Uint8Array([src[pos], d]));

    if (advanced) {
      // 32-bit word counter
      if (pos + 8 <= end) {
        const a = word32LE(src, pos);
        const step = (word32LE(src, pos + 4) - a) >>> 0;
        let len = 0;
        let v = a;
        while (pos + len < end && src[pos + len] === ((v >>> (8 * (len % 4))) & 255)) {
          len++;
          if (len % 4 === 0) v = (v + step) >>> 0;
        }
        if (len >= 32) {
          const p = new Uint8Array(8);
          for (let j = 0; j < 4; j++) {
            p[j] = (a >>> (8 * j)) & 255;
            p[4 + j] = (step >>> (8 * j)) & 255;
          }
          offer(len, 10, p);
        }
      }

      // 64-bit sequences (modes 11..18)
      for (let m = 11; m <= 18; m++) {
        const be = (m - 11) % 2 === 1;
        const type = Math.floor((m - 11) / 2);
        const a = seqWord(src, pos, be);
        const second = seqWord(src, pos + 8, be);
        const third = seqWord(src, pos + 16, be);
        const b =
          type === 0
            ? second
            : type === 1
            ? (second - a) & U64_MASK
            : type === 2
            ? second ^ a
            : 0n;
        const c = type === 1 ? (third - second - b) & U64_MASK : 0n;
        const st = { a, b };
        let len = 0;
        while (
          pos + len < end &&
          src[pos + len] ===
            Number((st.a >> BigInt(8 * (be ? 7 - (len % 8) : len % 8))) & 0xffn)
        ) {
          len++;
          if (len % 8 === 0) seqAdvance(type, st, c);
        }
        if (len >= 32) {
          const pw = new ByteWriter(24);
          pw.putWordLE(a, 8);
          if (type !== 3) pw.putWordLE(b, 8);
          if (type === 1) pw.putWordLE(c, 8);
          offer(len, m, pw.toUint8Array());
        }
      }

      // Embedded periods
      const maxP = Math.min(level * 16, end - pos - 16);
      for (let period = 2; period <= maxP; period++) {
        let eq = true;
        for (let j = 0; j < 16; j++) {
          if (src[pos + j] !== src[pos + period + j]) {
            eq = false;
            break;
          }
        }
        if (!eq) continue;
        let len = period + 16;
        while (pos + len < end && src[pos + len] === src[pos + len - period]) {
          len++;
        }
        if (len >= period * 2) offer(len, 8, src.slice(pos, pos + period));
      }

      // Quadratic byte sequence
      const qa = src[pos];
      const qb = (src[pos + 1] - qa) & 255;
      const qc = (src[pos + 2] - src[pos + 1] - qb) & 255;
      if (qc !== 0) {
        let len = 0;
        let v = qa;
        let diff = qb;
        while (pos + len < end && src[pos + len] === v) {
          len++;
          v = (v + diff) & 255;
          diff = (diff + qc) & 255;
        }
        if (len >= 32) offer(len, 9, new Uint8Array([qa, qb, qc]));
      }
    }

    // PRNG modes 3..6 with sparse corrections
    for (let m = 3; m <= 6; m++) {
      const w = m <= 4 ? 4 : 8;
      let initial = w === 4 ? BigInt(word32LE(src, pos)) : word64LE(src, pos);
      if (m === 6) initial = unmix64(initial);
      const st = { v: initial };
      let idx = 0;
      const fixes: Array<[number, number]> = [];
      let good = 0;
      let goodfix = 0;
      const maxFixes = level * 16;
      while (pos + idx < end) {
        const v = generatedByte(m, st, idx);
        if (v !== src[pos + idx]) {
          if (
            idx < 16 ||
            fixes.length >= maxFixes ||
            fixes.length + 1 > Math.floor((idx + 1) / 32)
          ) {
            break;
          }
          fixes.push([idx, src[pos + idx]]);
        } else {
          good = idx + 1;
          goodfix = fixes.length;
        }
        idx++;
      }
      if (good >= 32) {
        const pw = new ByteWriter(w + 16 + goodfix * 3);
        pw.putWordLE(initial, w);
        pw.putVarint(goodfix);
        let prev = 0;
        for (let j = 0; j < goodfix; j++) {
          pw.putVarint(fixes[j][0] - prev);
          pw.putByte(fixes[j][1]);
          prev = fixes[j][0] + 1;
        }
        offer(good, m, pw.toUint8Array());
      }
    }

    if (bestLen > 0) {
      flush(pos);
      emitRec(bestLen, bestMode, bestPayload);
      pos += bestLen;
      literal = pos;
    } else {
      pos++;
    }
  }

  flush(end);
  return out.toUint8Array();
}

export function hybridDecode(src: Uint8Array, n: number): Uint8Array {
  const r = new ByteReader(src);
  const dst = new Uint8Array(n);
  let pos = 0;
  const z = src.length;

  while (pos < n) {
    const len = r.getVarintNum();
    const mode = r.getVarintNum();
    const size = r.getVarintNum();
    if (!len || len > n - pos || size > z || mode > 18) {
      throw new Error('Invalid hybrid record');
    }
    const p = r.readBytes(size);
    if (mode === 0) {
      if (size !== len) throw new Error('Invalid literal');
      dst.set(p, pos);
    } else if (mode === 8) {
      if (!size || size >= len) throw new Error('Invalid period');
      for (let j = 0; j < len; j++) dst[pos + j] = p[j % size];
    } else if (mode >= 11) {
      const type = Math.floor((mode - 11) / 2);
      const be = (mode - 11) % 2 === 1;
      const need = type === 1 ? 24 : type === 3 ? 8 : 16;
      if (size !== need) throw new Error('Invalid 64-bit sequence');
      const a = word64LE(p, 0);
      const b = size >= 16 ? word64LE(p, 8) : 0n;
      const c = size === 24 ? word64LE(p, 16) : 0n;
      const st = { a, b };
      for (let j = 0; j < len; j++) {
        dst[pos + j] = Number(
          (st.a >> BigInt(8 * (be ? 7 - (j % 8) : j % 8))) & 0xffn
        );
        if (j % 8 === 7) seqAdvance(type, st, c);
      }
    } else if (mode === 10) {
      if (size !== 8) throw new Error('Invalid word sequence');
      let v = word32LE(p, 0);
      const delta = word32LE(p, 4);
      for (let j = 0; j < len; j++) {
        dst[pos + j] = (v >>> (8 * (j % 4))) & 255;
        if (j % 4 === 3) v = (v + delta) >>> 0;
      }
    } else if (mode === 9) {
      if (size !== 3) throw new Error('Invalid quadratic');
      let v = p[0];
      let delta = p[1];
      for (let j = 0; j < len; j++) {
        dst[pos + j] = v;
        v = (v + delta) & 255;
        delta = (delta + p[2]) & 255;
      }
    } else if (mode === 7) {
      if (!size) throw new Error('Invalid hybrid LZ4');
      const decoded = lz4DecompressSafe(p, len);
      dst.set(decoded, pos);
    } else if (mode <= 2) {
      if (size !== mode) throw new Error('Invalid sequence');
      const a = p[0];
      const b = mode === 2 ? p[1] : 0;
      for (let j = 0; j < len; j++) dst[pos + j] = (a + j * b) & 255;
    } else {
      const w = mode <= 4 ? 4 : 8;
      if (size <= w) throw new Error('Invalid PRNG');
      const init = w === 4 ? BigInt(word32LE(p, 0)) : word64LE(p, 0);
      const st = { v: init };
      for (let j = 0; j < len; j++) dst[pos + j] = generatedByte(mode, st, j);
      const f = new ByteReader(p.subarray(w));
      let count = f.getVarintNum();
      if (count > len) throw new Error('Invalid corrections');
      let prev = 0;
      while (count-- > 0) {
        const gap = f.getVarintNum();
        if (prev >= len || gap >= len - prev) {
          throw new Error('Invalid correction offset');
        }
        prev += gap;
        const b = f.getByte();
        if (b < 0) throw new Error('Truncated correction');
        dst[pos + prev] = b;
        prev++;
      }
      if (!f.eof) throw new Error('Extra corrections');
    }
    pos += len;
  }

  if (!r.eof) throw new Error('Extra hybrid records');
  return dst;
}

// Integer-only adaptive bit context mixer matching context.hpp (kind=14)
class ContextModel {
  a = new Uint16Array(256);
  b = new Uint16Array(65536);
  c = new Uint16Array(262144);
  prev = 0;
  older = 0;
  node = 1;

  constructor() {
    this.a.fill(2048);
    this.b.fill(2048);
    this.c.fill(2048);
  }

  private index(): number {
    return (((this.older * 257 + this.prev) * 256 + this.node) & 262143) >>> 0;
  }

  probability(): number {
    return (
      (this.a[this.node] +
        2 * this.b[this.prev * 256 + this.node] +
        this.c[this.index()]) >>>
      2
    );
  }

  update(bit: number): void {
    const adapt = (arr: Uint16Array, idx: number) => {
      let v = arr[idx];
      v += bit ? Math.floor((4095 - v + 31) / 32) : -Math.floor((v - 1 + 31) / 32);
      arr[idx] = v;
    };
    adapt(this.a, this.node);
    adapt(this.b, this.prev * 256 + this.node);
    adapt(this.c, this.index());
    this.node = (this.node << 1) | bit;
    if (this.node >= 256) {
      this.older = this.prev;
      this.prev = this.node - 256;
      this.node = 1;
    }
  }
}

export function contextEncode(src: Uint8Array): Uint8Array {
  const m = new ContextModel();
  const out = new ByteWriter(Math.max(16, src.length));
  let lo = 0;
  let hi = 0xffffffff;
  let pending = 0;
  let used = 0;
  let curByte = 0;

  const emit = (bit: number) => {
    curByte = ((curByte << 1) | bit) & 0xff;
    if (++used === 8) {
      out.putByte(curByte);
      used = 0;
      curByte = 0;
    }
  };
  const flush = (bit: number) => {
    emit(bit);
    while (pending > 0) {
      emit(bit ^ 1);
      pending--;
    }
  };

  for (let i = 0; i < src.length; i++) {
    const ch = src[i];
    for (let k = 7; k >= 0; k--) {
      const bit = (ch >>> k) & 1;
      const range = hi - lo + 1;
      const mid = (lo + Math.floor((range * (4096 - m.probability())) / 4096) - 1) >>> 0;
      if (bit) lo = (mid + 1) >>> 0;
      else hi = mid >>> 0;
      m.update(bit);
      for (;;) {
        if (hi < 0x80000000) flush(0);
        else if (lo >= 0x80000000) {
          flush(1);
          lo = (lo - 0x80000000) >>> 0;
          hi = (hi - 0x80000000) >>> 0;
        } else if (lo >= 0x40000000 && hi < 0xc0000000) {
          pending++;
          lo = (lo - 0x40000000) >>> 0;
          hi = (hi - 0x40000000) >>> 0;
        } else break;
        lo = (lo << 1) >>> 0;
        hi = ((hi << 1) | 1) >>> 0;
      }
    }
  }
  pending++;
  flush(lo >= 0x40000000 ? 1 : 0);
  if (used > 0) out.putByte((curByte << (8 - used)) & 0xff);
  return out.toUint8Array();
}

export function contextDecode(src: Uint8Array, n: number): Uint8Array {
  const m = new ContextModel();
  const out = new Uint8Array(n);
  const totalBits = src.length * 8;
  let pos = 0;
  const next = (): number => {
    if (pos >= totalBits + 32) throw new Error('Truncated context stream');
    const j = pos++;
    return j < totalBits ? (src[j >> 3] >>> (7 - (j & 7))) & 1 : 0;
  };
  let lo = 0;
  let hi = 0xffffffff;
  let value = 0;
  for (let j = 0; j < 32; j++) value = ((value << 1) | next()) >>> 0;

  for (let i = 0; i < n; i++) {
    let curByte = 0;
    for (let k = 7; k >= 0; k--) {
      const range = hi - lo + 1;
      const mid = (lo + Math.floor((range * (4096 - m.probability())) / 4096) - 1) >>> 0;
      const bit = value > mid ? 1 : 0;
      if (bit) lo = (mid + 1) >>> 0;
      else hi = mid >>> 0;
      m.update(bit);
      curByte = (curByte << 1) | bit;
      for (;;) {
        let offset = 0;
        if (hi < 0x80000000) offset = 0;
        else if (lo >= 0x80000000) offset = 0x80000000;
        else if (lo >= 0x40000000 && hi < 0xc0000000) offset = 0x40000000;
        else break;
        lo = ((lo - offset) << 1) >>> 0;
        hi = (((hi - offset) << 1) | 1) >>> 0;
        value = (((value - offset) << 1) | next()) >>> 0;
      }
    }
    out[i] = curByte;
  }
  return out;
}

// Partial block match against immediately preceding block (rng.cpp kind=10)
export function partialEncode(src: Uint8Array, prev: Uint8Array): Uint8Array | null {
  if (prev.length < 64 || src.length < 64) return null;
  const index = new Map<string, number>();
  for (let j = 0; j + 64 <= prev.length; j += 64) {
    const key = `${word64LE(prev, j)}`;
    if (!index.has(key)) index.set(key, j);
  }
  const out = new ByteWriter(Math.min(src.length, 65536));
  let pos = 0;
  let literal = 0;
  const flush = (end: number) => {
    if (end > literal) {
      out.putVarint((end - literal) * 2);
      out.writeBytes(src, literal, end - literal);
    }
  };
  while (pos + 64 <= src.length) {
    const key = `${word64LE(src, pos)}`;
    const off = index.get(key);
    let len = 0;
    if (off !== undefined) {
      while (
        pos + len < src.length &&
        off + len < prev.length &&
        src[pos + len] === prev[off + len]
      ) {
        len++;
      }
    }
    if (len >= 64 && off !== undefined) {
      flush(pos);
      out.putVarint(len * 2 + 1);
      out.putVarint(off);
      pos += len;
      literal = pos;
    } else {
      pos++;
    }
  }
  flush(src.length);
  return out.toUint8Array();
}

export function partialDecode(
  payload: Uint8Array,
  prev: Uint8Array,
  n: number
): Uint8Array {
  const r = new ByteReader(payload);
  const out = new Uint8Array(n);
  let pos = 0;
  while (pos < n) {
    const tag = r.getVarintNum();
    const len = Math.floor(tag / 2);
    if (!len || len > n - pos) throw new Error('Invalid partial length');
    if (tag & 1) {
      const off = r.getVarintNum();
      if (off > prev.length || len > prev.length - off) {
        throw new Error('Invalid partial reference');
      }
      out.set(prev.subarray(off, off + len), pos);
    } else {
      r.readInto(out, pos, len);
    }
    pos += len;
  }
  if (!r.eof) throw new Error('Extra partial records');
  return out;
}
