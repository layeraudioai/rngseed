import {
  ByteReader,
  ByteWriter,
  Sha256,
  U64_MASK,
  anchorHash,
  bytesConcat,
  bytesEqual,
  hexHash,
  lcg32,
  loadWord,
  maskWord,
  mix64,
  next64,
  seqAdvance,
  sha256,
  step32,
  unmix64,
  utf8Encode,
  vsize,
  word32LE,
  word64LE,
  yieldToUI,
} from './codec-util';
import { mp3FrameSize } from './codecs';

export const PAT_WINDOW = 16 * 1024 * 1024;
export const DICT_MAX = 32 * 1024 * 1024;
export const DICT_ENTRIES = 32768;
export const TABLE_MAX = 4096;
export const TABLE_BYTES = 2 * 1024 * 1024;
export const TILE_MAX = 4096;
const HASH_BITS = 19;
const HASH_SIZE = 1 << HASH_BITS;
const DICT_MAGIC = new Uint8Array([82, 78, 71, 68, 67, 84, 50, 0]); // "RNGDCT2\0"

export const Op = {
  LITERAL: 0,
  FILL: 1,
  RAMP: 2,
  QUAD: 3,
  TILE: 4,
  XOR32: 5,
  LCG32: 6,
  COUNTER: 7,
  SPLIT64: 8,
  BACKREF: 9,
  EXTERNAL: 10,
  DEFINE: 11,
  REFERENCE: 12,
  SEQ64: 13,
  XOR64: 14,
  ALPHABET: 15,
} as const;

export const OP_LABELS = [
  'literal',
  'fill',
  'ramp',
  'quadratic',
  'tile',
  'xorshift32',
  'LCG32',
  'word counter',
  'SplitMix64',
  'history',
  'shared dictionary',
  'pattern definition',
  'pattern ID',
  '64-bit sequence',
  'xorshift64',
  'bit alphabet',
];

function slotOf(data: Uint8Array, pos: number): number {
  return anchorHash(data, pos) & (HASH_SIZE - 1);
}

function matchLen(
  a: Uint8Array,
  aOff: number,
  aLen: number,
  b: Uint8Array,
  bOff: number,
  bLen: number
): number {
  const n = Math.min(aLen, bLen);
  let k = 0;
  while (k < n && a[aOff + k] === b[bOff + k]) k++;
  return k;
}

class PatternTable {
  tiles: Uint8Array[] = [];
  ids = new Map<string, number>();
  bytes = 0;

  room(n: number): boolean {
    return (
      this.tiles.length < TABLE_MAX &&
      n <= TILE_MAX &&
      this.bytes + n <= TABLE_BYTES
    );
  }

  private tileKey(t: Uint8Array): string {
    let s = '';
    for (let i = 0; i < t.length; i++) s += String.fromCharCode(t[i]);
    return s;
  }

  find(t: Uint8Array): number | undefined {
    return this.ids.get(this.tileKey(t));
  }

  add(t: Uint8Array): number {
    if (!t.length || !this.room(t.length)) {
      throw new Error('Pattern table limit exceeded');
    }
    const id = this.tiles.length;
    this.bytes += t.length;
    this.ids.set(this.tileKey(t), id);
    this.tiles.push(t);
    return id;
  }
}

export function expandPatternScript(
  script: Uint8Array,
  n: number,
  dict: Uint8Array
): Uint8Array {
  const r = new ByteReader(script);
  const out = new Uint8Array(n);
  const table = new PatternTable();
  let pos = 0;

  while (pos < n) {
    const tag = r.getVarintNum();
    const len = Math.floor(tag / 16);
    const op = tag & 15;
    if (!len || len > n - pos) {
      throw new Error('Invalid pattern record length');
    }
    if (op === Op.LITERAL) {
      r.readInto(out, pos, len);
    } else if (op === Op.FILL || op === Op.RAMP || op === Op.QUAD) {
      let a = r.getByte();
      let v = op >= Op.RAMP ? r.getByte() : 0;
      const q = op === Op.QUAD ? r.getByte() : 0;
      if (a < 0 || v < 0 || q < 0) throw new Error('Truncated byte recipe');
      for (let k = 0; k < len; k++) {
        out[pos + k] = a;
        a = (a + v) & 255;
        v = (v + q) & 255;
      }
    } else if (op === Op.TILE || op === Op.DEFINE || op === Op.REFERENCE) {
      let t: Uint8Array;
      if (op === Op.REFERENCE) {
        const id = r.getVarintNum();
        if (id >= table.tiles.length) throw new Error('Invalid pattern ID');
        t = table.tiles[id];
      } else {
        const z = r.getVarintNum();
        if (!z || z > len || z > 65536 || (op === Op.DEFINE && !table.room(z))) {
          throw new Error('Invalid tile length');
        }
        t = r.readBytes(z);
        if (op === Op.DEFINE) table.add(t);
      }
      for (let k = 0; k < len; ) {
        const z = Math.min(t.length, len - k);
        out.set(t.subarray(0, z), pos + k);
        k += z;
      }
    } else if (op === Op.BACKREF) {
      const dist = r.getVarintNum();
      if (!dist || dist > pos) throw new Error('Invalid pattern history offset');
      for (let k = 0; k < len; k++) out[pos + k] = out[pos + k - dist];
    } else if (op === Op.EXTERNAL) {
      const off = r.getVarintNum();
      if (off > dict.length || len > dict.length - off) {
        throw new Error('Invalid dictionary reference');
      }
      out.set(dict.subarray(off, off + len), pos);
    } else if (
      op === Op.XOR32 ||
      op === Op.LCG32 ||
      op === Op.SPLIT64 ||
      op === Op.XOR64
    ) {
      const w = op === Op.XOR32 || op === Op.LCG32 ? 4 : 8;
      let a = r.readWordLE(w);
      for (let k = 0; k < len; ) {
        const x = op === Op.SPLIT64 ? mix64(a) : a;
        for (let j = 0; j < w && k < len; j++) {
          out[pos + k++] = Number((x >> BigInt(8 * j)) & 0xffn);
        }
        if (op === Op.XOR32) a = BigInt(step32(Number(a & 0xffffffffn)));
        else if (op === Op.LCG32) a = BigInt(lcg32(Number(a & 0xffffffffn)));
        else if (op === Op.XOR64) a = next64(a);
        else a = (a + 0x9e3779b97f4a7c15n) & U64_MASK;
      }
    } else if (op === Op.COUNTER || op === Op.SEQ64) {
      const spec = r.getByte();
      if (
        spec < 0 ||
        (op === Op.COUNTER && spec > 5) ||
        (op === Op.SEQ64 && spec > 13)
      ) {
        throw new Error('Invalid sequence schema');
      }
      if (op === Op.SEQ64 && spec >= 8) {
        throw new Error(
          `Seeded C++ STL RNG schema ${spec} (mt19937/minstd_rand) requires the native rnggen binary`
        );
      }
      const w = op === Op.COUNTER ? 2 << Math.floor(spec / 2) : 8;
      const be = (spec & 1) === 1;
      const type = Math.floor(spec / 2);
      const mask = maskWord(w);
      const st = {
        a: r.readWordLE(w),
        b: op === Op.SEQ64 && type === 3 ? 0n : r.readWordLE(w),
      };
      const c = op === Op.SEQ64 && type === 1 ? r.readWordLE(w) : 0n;
      for (let k = 0; k < len; ) {
        for (let j = 0; j < w && k < len; j++) {
          out[pos + k++] = Number(
            (st.a >> BigInt(8 * (be ? w - 1 - j : j))) & 0xffn
          );
        }
        if (op === Op.COUNTER) st.a = (st.a + st.b) & mask;
        else seqAdvance(type, st, c);
      }
    } else if (op === Op.ALPHABET) {
      const z = r.getByte();
      if (z < 2 || z > 16) throw new Error('Invalid packed alphabet');
      const alpha = r.readBytes(z);
      const w = z <= 2 ? 1 : z <= 4 ? 2 : 4;
      let cur = 0;
      let bits = 0;
      const symMask = (1 << w) - 1;
      for (let k = 0; k < len; k++) {
        if (!bits) {
          const x = r.getByte();
          if (x < 0) throw new Error('Truncated packed alphabet');
          cur = x;
          bits = 8;
        }
        const idx = cur & symMask;
        if (idx >= z) throw new Error('Invalid packed symbol');
        out[pos + k] = alpha[idx];
        cur >>>= w;
        bits -= w;
      }
      if (cur !== 0) throw new Error('Invalid packed alphabet padding');
    } else {
      throw new Error('Unknown pattern operation');
    }
    pos += len;
  }

  if (!r.eof) throw new Error('Extra pattern records');
  return out;
}

export interface Recipe {
  bytes: Uint8Array;
  counts: number[];
  usedDict: boolean;
}

function recordOp(out: ByteWriter, len: number, op: number, param: Uint8Array): void {
  out.putVarint(len * 16 + op);
  out.writeBytes(param);
}

export function externalIndex(dict: Uint8Array, fast: boolean): Int32Array {
  if (!dict.length) return new Int32Array(0);
  let slots = HASH_SIZE;
  const stride = dict.length <= 4 * 1024 * 1024 ? 1 : 4;
  if (fast || stride === 1) {
    while (slots < 1 << 22 && slots < 2 * Math.floor(dict.length / stride)) {
      slots *= 2;
    }
  }
  const index = new Int32Array(slots);
  for (let j = 0; j + 8 <= dict.length; j += stride) {
    index[anchorHash(dict, j) & (slots - 1)] = j + 1;
  }
  return index;
}

export function buildPatternScript(
  src: Uint8Array,
  level: number,
  dict: Uint8Array,
  external: Int32Array,
  fast = false
): Recipe {
  const n = src.length;
  const out = new ByteWriter(Math.max(32, Math.floor(n / 4)));
  const counts = new Array<number>(16).fill(0);
  let usedDict = false;

  const table = new PatternTable();
  const history = new Int32Array(HASH_SIZE);
  const tilehash = new Int32Array(HASH_SIZE);
  const extMask = external.length - 1;

  let pos = 0;
  let literal = 0;

  const flush = (e: number) => {
    if (e > literal) {
      out.putVarint((e - literal) * 16);
      out.writeBytes(src, literal, e - literal);
      counts[Op.LITERAL]++;
    }
  };

  const remember = (start: number, end: number) => {
    const step = fast && end - start > 256 ? 16 : 4;
    for (let j = start; j < end && j + 8 <= n; j += step) {
      history[slotOf(src, j)] = j + 1;
    }
  };

  const periods = [
    2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 24, 32, 48, 64, 96,
    128, 192, 256, 384, 512, 768, 1024, 1536, 2048, 4096,
  ];

  while (pos + 8 <= n) {
    const rem = n - pos;
    let bestLen = 0;
    let bestOp = 0;
    let bestParam: Uint8Array = new Uint8Array(0);
    let bestDef: Uint8Array | null = null;

    const cost = (len: number, pLen: number) => vsize(len * 16) + pLen;
    const offer = (
      len: number,
      op: number,
      param: Uint8Array,
      def: Uint8Array | null = null
    ) => {
      const c = cost(len, param.length);
      if (len <= c + 2) return;
      const old = bestLen ? bestLen - cost(bestLen, bestParam.length) : 0;
      if (len - c > old) {
        bestLen = len;
        bestOp = op;
        bestParam = param;
        bestDef = def;
      }
    };
    const offerRef = (len: number, op: number, val: number) => {
      if (len < 12) return;
      const bw = new ByteWriter(8);
      bw.putVarint(val);
      offer(len, op, bw.toUint8Array());
    };

    const h = slotOf(src, pos);
    const old = history[h];
    if (old && old - 1 < pos) {
      const at = old - 1;
      const len = matchLen(src, pos, rem, src, at, n - at);
      offerRef(len, Op.BACKREF, pos - at);
    }

    if (external.length > 0) {
      const ex = external[anchorHash(src, pos) & extMask];
      if (ex && ex - 1 < dict.length) {
        const at = ex - 1;
        const len = matchLen(src, pos, rem, dict, at, dict.length - at);
        offerRef(len, Op.EXTERNAL, at);
      }
    }

    const tid = tilehash[h];
    if (tid && tid - 1 < table.tiles.length) {
      const t = table.tiles[tid - 1];
      let k = matchLen(src, pos, rem, t, 0, t.length);
      if (k === t.length) {
        while (k < rem && src[pos + k] === t[k % t.length]) k++;
        offerRef(k, Op.REFERENCE, tid - 1);
      }
    }

    // Finite-difference runs
    const a = src[pos];
    const b = (src[pos + 1] - a) & 255;
    const c = (src[pos + 2] - src[pos + 1] - b) & 255;
    if (a === src[pos + 1] && a === src[pos + 2] && a === src[pos + 3]) {
      let k = 4;
      while (k < rem && src[pos + k] === a) k++;
      offer(k, Op.FILL, new Uint8Array([a]));
    }
    if (
      b !== 0 &&
      src[pos + 2] === ((a + 2 * b) & 255) &&
      src[pos + 3] === ((a + 3 * b) & 255)
    ) {
      let k = 4;
      while (k < rem && src[pos + k] === ((a + k * b) & 255)) k++;
      offer(k, Op.RAMP, new Uint8Array([a, b]));
    }
    if (
      c !== 0 &&
      src[pos + 3] === ((a + 3 * b + 3 * c) & 255) &&
      src[pos + 4] === ((a + 4 * b + 6 * c) & 255)
    ) {
      let k = 0;
      let x = a;
      let d = b;
      while (k < rem && src[pos + k] === x) {
        k++;
        x = (x + d) & 255;
        d = (d + c) & 255;
      }
      if (k >= 12) offer(k, Op.QUAD, new Uint8Array([a, b, c]));
    }

    // Periodic tiles
    if (bestLen < rem && (!fast || (bestLen < 32 && pos % 4 === 0))) {
      for (const period of periods) {
        if (period > 16 && (fast || level < 6)) break;
        if (period > 16 && pos % 4 !== 0) continue;
        if (period + 8 > rem) continue;
        if (
          word32LE(src, pos) !== word32LE(src, pos + period) ||
          word32LE(src, pos + 4) !== word32LE(src, pos + period + 4)
        ) {
          continue;
        }
        const k = period + matchLen(src, pos, rem - period, src, pos + period, rem - period);
        if (k < 2 * period || k < 12) continue;
        const t = src.slice(pos, pos + period);
        const existingId = table.find(t);
        const bw = new ByteWriter(period + 8);
        if (existingId !== undefined) {
          bw.putVarint(existingId);
          offer(k, Op.REFERENCE, bw.toUint8Array());
        } else {
          bw.putVarint(period);
          bw.writeBytes(t);
          if (table.room(period)) offer(k, Op.DEFINE, bw.toUint8Array(), t);
          else offer(k, Op.TILE, bw.toUint8Array());
        }
        if (k === rem && period <= 16) break;
      }
    }

    // PRNG and counter schemas
    if (bestLen < rem && rem >= 16 && (!fast || (bestLen < 64 && pos % 4 === 0))) {
      const x = word32LE(src, pos);
      const y = word32LE(src, pos + 4);
      const z = word32LE(src, pos + 8);
      const w = word32LE(src, pos + 12);

      for (const op of [Op.XOR32, Op.LCG32]) {
        const next = op === Op.XOR32 ? step32 : lcg32;
        if (next(x) !== y || next(y) !== z || next(z) !== w) continue;
        let k = 0;
        let st = x;
        while (k + 4 <= rem && word32LE(src, pos + k) === st) {
          k += 4;
          st = next(st);
        }
        const bw = new ByteWriter(4);
        bw.putU32LE(x);
        offer(k, op, bw.toUint8Array());
      }

      for (const width of [2, 4, 8]) {
        if (rem < 4 * width) continue;
        for (const be of [false, true]) {
          const mask = maskWord(width);
          const x0 = loadWord(src, pos, width, be);
          const d = (loadWord(src, pos + width, width, be) - x0) & mask;
          if (
            d === 0n ||
            loadWord(src, pos + 2 * width, width, be) !== ((x0 + 2n * d) & mask) ||
            loadWord(src, pos + 3 * width, width, be) !== ((x0 + 3n * d) & mask)
          ) {
            continue;
          }
          let k = 0;
          let st = x0;
          while (k + width <= rem && loadWord(src, pos + k, width, be) === st) {
            k += width;
            st = (st + d) & mask;
          }
          const bw = new ByteWriter(1 + 2 * width);
          bw.putByte((width === 2 ? 0 : width === 4 ? 2 : 4) + (be ? 1 : 0));
          bw.putWordLE(x0, width);
          bw.putWordLE(d, width);
          offer(k, Op.COUNTER, bw.toUint8Array());
        }
      }

      if (level >= 6 && rem >= 32) {
        const x0 = word64LE(src, pos);
        const y0 = word64LE(src, pos + 8);
        const z0 = word64LE(src, pos + 16);
        const w0 = word64LE(src, pos + 24);
        for (const op of [Op.SPLIT64, Op.XOR64]) {
          const init = op === Op.SPLIT64 ? unmix64(x0) : x0;
          const next = (s: bigint) =>
            op === Op.SPLIT64 ? (s + 0x9e3779b97f4a7c15n) & U64_MASK : next64(s);
          const val = (s: bigint) => (op === Op.SPLIT64 ? mix64(s) : s);
          const s1 = next(init);
          const s2 = next(s1);
          const s3 = next(s2);
          if (val(s1) !== y0 || val(s2) !== z0 || val(s3) !== w0) continue;
          let k = 0;
          let st = init;
          while (k + 8 <= rem && word64LE(src, pos + k) === val(st)) {
            k += 8;
            st = next(st);
          }
          const bw = new ByteWriter(8);
          bw.putWordLE(init, 8);
          offer(k, op, bw.toUint8Array());
        }

        if (pos % 4 === 0) {
          for (const be of [false, true]) {
            for (let type = 0; type < 4; type++) {
              const ax = loadWord(src, pos, 8, be);
              const ay = loadWord(src, pos + 8, 8, be);
              const az = loadWord(src, pos + 16, 8, be);
              const bb =
                type === 0
                  ? ay
                  : type === 1
                  ? (ay - ax) & U64_MASK
                  : type === 2
                  ? ay ^ ax
                  : 0n;
              const cc = type === 1 ? (az - ay - bb) & U64_MASK : 0n;
              const st = { a: ax, b: bb };
              seqAdvance(type, st, cc);
              if (st.a !== ay) continue;
              seqAdvance(type, st, cc);
              if (st.a !== az) continue;
              seqAdvance(type, st, cc);
              if (st.a !== loadWord(src, pos + 24, 8, be)) continue;
              let k = 0;
              const st2 = { a: ax, b: bb };
              while (k + 8 <= rem && loadWord(src, pos + k, 8, be) === st2.a) {
                k += 8;
                seqAdvance(type, st2, cc);
              }
              if (k >= 40) {
                const bw = new ByteWriter(25);
                bw.putByte(type * 2 + (be ? 1 : 0));
                bw.putWordLE(ax, 8);
                if (type !== 3) bw.putWordLE(bb, 8);
                if (type === 1) bw.putWordLE(cc, 8);
                offer(k, Op.SEQ64, bw.toUint8Array());
              }
            }
          }
        }
      }
    }

    if (bestLen > 0) {
      flush(pos);
      recordOp(out, bestLen, bestOp, bestParam);
      counts[bestOp]++;
      if (bestOp === Op.EXTERNAL) usedDict = true;
      if (bestOp === Op.DEFINE && bestDef) {
        const id = table.add(bestDef);
        if (bestDef.length >= 8) {
          tilehash[slotOf(bestDef, 0)] = id + 1;
        }
      }
      remember(pos, pos + bestLen);
      pos += bestLen;
      literal = pos;
    } else {
      history[h] = pos + 1;
      pos++;
    }
  }

  flush(n);
  let bytes = out.toUint8Array();
  let finalCounts = counts;

  if (bytes.length > n + vsize(n * 16)) {
    const raw = new ByteWriter(n + vsize(n * 16));
    raw.putVarint(n * 16);
    raw.writeBytes(src);
    bytes = raw.toUint8Array();
    finalCounts = new Array<number>(16).fill(0);
    finalCounts[Op.LITERAL] = 1;
    usedDict = false;
  }

  // Whole-window small-alphabet bit packing
  const ids = new Int16Array(256).fill(-1);
  const syms: number[] = [];
  let smallAlphabet = true;
  for (let i = 0; i < n; i++) {
    const v = src[i];
    if (ids[v] < 0) {
      if (syms.length === 16) {
        smallAlphabet = false;
        break;
      }
      ids[v] = syms.length;
      syms.push(v);
    }
  }
  if (smallAlphabet && syms.length >= 2) {
    const w = syms.length <= 2 ? 1 : syms.length <= 4 ? 2 : 4;
    const pw = new ByteWriter(1 + syms.length + Math.ceil((n * w) / 8));
    pw.putByte(syms.length);
    for (const s of syms) pw.putByte(s);
    let bits = 0;
    let acc = 0;
    for (let i = 0; i < n; i++) {
      acc |= ids[src[i]] << bits;
      bits += w;
      if (bits === 8) {
        pw.putByte(acc);
        bits = 0;
        acc = 0;
      }
    }
    if (bits > 0) pw.putByte(acc);
    const param = pw.toUint8Array();
    const packed = new ByteWriter(param.length + 12);
    recordOp(packed, n, Op.ALPHABET, param);
    const packedBytes = packed.toUint8Array();
    if (packedBytes.length < bytes.length) {
      bytes = packedBytes;
      finalCounts = new Array<number>(16).fill(0);
      finalCounts[Op.ALPHABET] = 1;
      usedDict = false;
    }
  }

  return { bytes, counts: finalCounts, usedDict };
}

export function packPatternSeed(
  input: Uint8Array,
  name: string,
  level: number,
  dict: Uint8Array,
  memoryMiB: number,
  fast: boolean,
  log?: (msg: string) => void
): { seed: Uint8Array; usedDict: boolean; counts: number[] } {
  if (memoryMiB < 128) throw new Error('Pattern engine needs at least 128 MiB');
  const ext = externalIndex(dict, fast);
  const nameBytes = utf8Encode(name);
  const out = new ByteWriter(Math.max(128, Math.floor(input.length / 2)));
  out.writeBytes(new Uint8Array([82, 78, 71, 24])); // "RNG\30" (v24)
  out.putVarint(nameBytes.length);
  out.writeBytes(nameBytes);
  out.putVarint(input.length);
  out.putByte(dict.length ? 1 : 0);
  if (dict.length) {
    out.writeBytes(sha256(dict));
  }
  const hasher = new Sha256();
  const totalCounts = new Array<number>(16).fill(0);
  let usedDict = false;
  const cap = memoryMiB < 256 ? 4 * 1024 * 1024 : memoryMiB < 512 ? 8 * 1024 * 1024 : PAT_WINDOW;

  for (let off = 0; off < input.length; ) {
    const n = Math.min(cap, input.length - off);
    const slice = input.subarray(off, off + n);
    hasher.add(slice);
    const r = buildPatternScript(slice, level, dict, ext, fast);
    usedDict = usedDict || r.usedDict;
    for (let j = 0; j < 16; j++) totalCounts[j] += r.counts[j];
    // mode = 0 (uncompressed pattern recipe — 100% binary compatible with C++ rnggen)
    out.putVarint(n);
    out.putByte(0);
    out.putVarint(r.bytes.length);
    out.writeBytes(r.bytes);
    off += n;
  }

  out.writeBytes(hasher.finish());

  if (log) {
    const parts: string[] = [];
    for (let j = 0; j < 16; j++) {
      if (totalCounts[j]) parts.push(`${OP_LABELS[j]}=${totalCounts[j]}`);
    }
    log(`Pattern recipes: ${parts.join(' ') || 'empty'}`);
    if (usedDict) log('Shared dictionary references used');
  }

  return { seed: out.toUint8Array(), usedDict, counts: totalCounts };
}

// ===== RNGDCT2 Shared Dictionary =====

export interface DictInfo {
  structured: boolean;
  stored: number;
  lengths: number[];
  pool: Uint8Array;
  sha256Hex: string;
}

export function loadDictionary(rawBytes: Uint8Array): DictInfo {
  if (!rawBytes.length || rawBytes.length > DICT_MAX) {
    throw new Error('Dictionary must be 1 byte to 32 MiB on disk');
  }
  const isMagic =
    rawBytes.length >= 8 &&
    DICT_MAGIC.every((b, i) => rawBytes[i] === b);
  if (!isMagic) {
    return {
      structured: false,
      stored: rawBytes.length,
      lengths: [],
      pool: rawBytes,
      sha256Hex: hexHash(sha256(rawBytes)),
    };
  }

  const r = new ByteReader(rawBytes.subarray(8));
  const total = r.getVarintNum();
  const entries = r.getVarintNum();
  if (total > DICT_MAX || entries > DICT_ENTRIES || (!total) !== (!entries)) {
    throw new Error('Invalid dictionary table bounds');
  }
  const meta = new ByteWriter(entries * 2 + 16);
  meta.putVarint(total);
  meta.putVarint(entries);
  const lengths: number[] = [];
  let sum = 0;
  for (let j = 0; j < entries; j++) {
    const len = r.getVarintNum();
    if (!len || len > 16384 || len > total - sum) {
      throw new Error('Invalid dictionary entry length');
    }
    sum += len;
    lengths.push(len);
    meta.putVarint(len);
  }
  if (sum !== total) {
    throw new Error('Dictionary entry sizes do not match table');
  }

  const pool = new Uint8Array(total);
  let poolOff = 0;
  const hasher = new Sha256();
  hasher.add(meta.toUint8Array());

  for (let left = total; left > 0; ) {
    const n = r.getVarintNum();
    const mode = r.getByte();
    const stored = r.getVarintNum();
    if (!n || n > 4 * 1024 * 1024 || n > left || mode < 0 || mode > 3 || !stored || stored > n + 64) {
      throw new Error('Invalid dictionary window');
    }
    const raw = mode === 2 ? r.getVarintNum() : mode === 3 ? n : stored;
    if (!raw || raw > n + 64 || (mode === 0 && stored !== n)) {
      throw new Error('Invalid dictionary recipe size');
    }
    let payload = r.readBytes(stored);
    if (mode === 2 || mode === 3) {
      throw new Error(
        'Zstd-compressed RNGDCT2 dictionary window requires the native rnggen binary'
      );
    }
    if (mode === 1) {
      payload = expandPatternScript(payload, n, new Uint8Array(0));
    }
    if (payload.length !== n) {
      throw new Error('Invalid expanded dictionary window');
    }
    hasher.add(payload);
    pool.set(payload, poolOff);
    poolOff += n;
    left -= n;
  }

  const expectedDigest = r.readBytes(32);
  if (!r.eof || !bytesEqual(expectedDigest, hasher.finish())) {
    throw new Error('Dictionary SHA-256 mismatch');
  }

  return {
    structured: true,
    stored: rawBytes.length,
    lengths,
    pool,
    sha256Hex: hexHash(sha256(pool)),
  };
}

export interface DictTable {
  pool: Uint8Array;
  lengths: number[];
}

export function serializeSmartDictionary(table: DictTable): Uint8Array {
  const meta = new ByteWriter(table.lengths.length * 2 + 16);
  meta.putVarint(table.pool.length);
  meta.putVarint(table.lengths.length);
  for (const n of table.lengths) meta.putVarint(n);
  const metaBytes = meta.toUint8Array();

  const out = new ByteWriter(8 + metaBytes.length + table.pool.length + 64);
  out.writeBytes(DICT_MAGIC);
  out.writeBytes(metaBytes);

  const hasher = new Sha256();
  hasher.add(metaBytes);
  hasher.add(table.pool);

  for (let pos = 0; pos < table.pool.length; ) {
    const n = Math.min(4 * 1024 * 1024, table.pool.length - pos);
    const bytes = table.pool.subarray(pos, pos + n);
    const r = buildPatternScript(bytes, 9, new Uint8Array(0), new Int32Array(0), true);
    let best = bytes;
    let mode = 0;
    if (r.bytes.length + vsize(r.bytes.length) < bytes.length + vsize(bytes.length)) {
      best = r.bytes;
      mode = 1;
    }
    out.putVarint(n);
    out.putByte(mode);
    out.putVarint(best.length);
    out.writeBytes(best);
    pos += n;
  }

  out.writeBytes(hasher.finish());
  return out.toUint8Array();
}

export interface DictSourceFile {
  name: string;
  data: Uint8Array;
}

const TRAIN_SIZES = [16, 32, 64, 128, 256, 512, 1024, 2048, 4096];
const MAX_PATTERN = 8192;

interface SketchEntry {
  key: string;
  source: number;
  offset: number;
  len: number;
  occ: number;
  files: number;
  lastSource: number;
  lastEnd: number;
}

export async function trainSmartDictionary(
  sources: DictSourceFile[],
  targetBytes: number,
  log?: (msg: string) => void,
  shouldCancel?: () => boolean
): Promise<DictTable> {
  if (!sources.length || sources.length > 65536) {
    throw new Error('Select 1..65536 dictionary source files');
  }
  const map = new Map<string, SketchEntry>();
  const MAX_KEYS = 40000;

  const observe = (
    data: Uint8Array,
    pos: number,
    len: number,
    fileIdx: number
  ) => {
    if (len < 12 || len > MAX_PATTERN || pos + len > data.length) return;
    // Fast 64-bit FNV-style fingerprint key
    let h1 = 0x811c9dc5;
    let h2 = 0x9e3779b1;
    const end = pos + len;
    for (let i = pos; i < end; i++) {
      h1 = Math.imul(h1 ^ data[i], 0x01000193) >>> 0;
      h2 = Math.imul(h2 ^ (data[i] + i), 0x85ebca6b) >>> 0;
    }
    const key = `${len}:${h1.toString(16)}:${h2.toString(16)}`;
    const e = map.get(key);
    if (e) {
      if (e.lastSource === fileIdx && pos < e.lastEnd) return;
      if (e.lastSource !== fileIdx) {
        e.files++;
        e.lastSource = fileIdx;
      }
      e.occ++;
      e.lastEnd = pos + len;
      return;
    }
    if (map.size < MAX_KEYS) {
      map.set(key, {
        key,
        source: fileIdx,
        offset: pos,
        len,
        occ: 1,
        files: 1,
        lastSource: fileIdx,
        lastEnd: pos + len,
      });
    }
  };

  for (let fIdx = 0; fIdx < sources.length; fIdx++) {
    if (shouldCancel?.()) throw new Error('Cancelled');
    const src = sources[fIdx];
    log?.(`Progress dictionary: mining file ${fIdx + 1}/${sources.length} (${src.name})`);
    const data = src.data;
    const n = data.length;
    for (let i = 0; i + 8 <= n; i++) {
      const h = anchorHash(data, i);
      const shortAnchor = (h & 15) === 0 || (i & 63) === 0;
      const largeAnchor = (h & 127) === 0 || (i & 511) === 0;
      if (shortAnchor) {
        for (let j = 0; j < 4; j++) observe(data, i, TRAIN_SIZES[j], fIdx);
      }
      if (largeAnchor) {
        for (let j = 4; j < TRAIN_SIZES.length; j++) {
          observe(data, i, TRAIN_SIZES[j], fIdx);
        }
      }
      if (data[i] === 255 && i + 4 <= n && (data[i + 1] & 0xe0) === 0xe0) {
        const w = mp3FrameSize(data, i);
        if (w && w <= 4096 && i + w + 4 <= n && mp3FrameSize(data, i + w)) {
          observe(data, i, w, fIdx);
        }
      }
      if ((i & 0x3ffff) === 0 && i > 0) await yieldToUI();
    }
    await yieldToUI();
  }

  const ranked: SketchEntry[] = [];
  for (const e of map.values()) {
    if (e.occ >= 2 && (sources.length === 1 || e.files >= 2)) {
      ranked.push(e);
    }
  }
  const score = (e: SketchEntry) => {
    const uses = e.files >= 2 ? e.files : Math.min(e.occ, 8);
    return (uses * (e.len - 8)) / (e.len + 3);
  };
  ranked.sort((a, b) => score(b) - score(a) || b.len - a.len);
  log?.(
    `Progress dictionary: ${ranked.length} recurring candidate patterns; ranking by expected savings`
  );

  const chunks: Uint8Array[] = [];
  const lengths: number[] = [];
  const seenExact = new Set<string>();
  let poolSize = 0;
  let estimate = 64;

  for (const e of ranked) {
    if (shouldCancel?.()) throw new Error('Cancelled');
    if (lengths.length >= DICT_ENTRIES || estimate >= targetBytes) break;
    const slice = sources[e.source].data.subarray(e.offset, e.offset + e.len);
    const exactHash = hexHash(sha256(slice));
    if (seenExact.has(exactHash)) continue;
    const cost = slice.length;
    const reference = vsize(e.len * 16) + vsize(poolSize) + 1;
    const uses = e.files >= 2 ? e.files : Math.min(e.occ, 8);
    if (cost <= reference || uses * (cost - reference) <= cost + vsize(e.len)) {
      continue;
    }
    const entryCost = cost + vsize(e.len);
    if (entryCost > targetBytes - estimate) continue;
    seenExact.add(exactHash);
    chunks.push(slice.slice());
    lengths.push(slice.length);
    poolSize += slice.length;
    estimate += entryCost;
  }

  return { pool: bytesConcat(...chunks), lengths };
}

export async function buildSmartDictionaryBytes(
  sources: DictSourceFile[],
  targetBytes: number,
  log?: (msg: string) => void,
  shouldCancel?: () => boolean
): Promise<{ bytes: Uint8Array; info: DictInfo }> {
  log?.(`Training shared pattern dictionary, ${targetBytes} byte on-disk budget`);
  const table = await trainSmartDictionary(sources, targetBytes, log, shouldCancel);
  let packed = serializeSmartDictionary(table);
  while (packed.length > targetBytes && table.lengths.length > 0) {
    const keep = Math.min(
      table.lengths.length - 1,
      Math.max(1, Math.floor((table.lengths.length * targetBytes) / packed.length))
    );
    while (table.lengths.length > keep) {
      const len = table.lengths.pop()!;
      table.pool = table.pool.subarray(0, table.pool.length - len);
    }
    packed = serializeSmartDictionary(table);
  }
  if (packed.length > targetBytes) throw new Error('Dictionary budget too small');
  const info = loadDictionary(packed);
  log?.('Progress dictionary: complete');
  log?.(
    `Smart dictionary: ${table.lengths.length} reusable patterns, ${table.pool.length} expanded reference bytes, ${packed.length} stored bytes`
  );
  if (!table.lengths.length) {
    log?.('No sufficiently beneficial recurring patterns found. Use Legacy raw mode for a reference corpus.');
  }
  log?.(`Dictionary reference SHA-256 ${info.sha256Hex}`);
  return { bytes: packed, info };
}

export async function buildRawDictionaryBytes(
  sources: DictSourceFile[],
  limitBytes: number,
  log?: (msg: string) => void,
  shouldCancel?: () => boolean
): Promise<{ bytes: Uint8Array; info: DictInfo }> {
  const seen = new Set<string>();
  const collected: Uint8Array[] = [];
  let total = 0;

  log?.(
    `Building shared dictionary from ${sources.length} source file(s) (${limitBytes} bytes maximum)`
  );

  for (let i = 0; i < sources.length; i++) {
    if (shouldCancel?.()) throw new Error('Cancelled');
    const src = sources[i];
    log?.(`Progress dictionary: file ${i + 1}/${sources.length}, ${total} bytes collected`);
    let start = 0;
    let gear = 0;
    const d = src.data;
    for (let j = 0; j < d.length; j++) {
      gear = ((gear << 1) + Math.imul(d[j] + 1, 0x9e3779b1)) >>> 0;
      const chunkLen = j + 1 - start;
      if (chunkLen >= 16384 || (chunkLen >= 512 && (gear & 4095) === 0)) {
        const chunk = d.subarray(start, j + 1);
        if (chunk.length <= limitBytes - total) {
          const h = hexHash(sha256(chunk));
          if (!seen.has(h)) {
            seen.add(h);
            collected.push(chunk.slice());
            total += chunk.length;
          }
        }
        start = j + 1;
        gear = 0;
        if (total > limitBytes - 16384) break;
      }
    }
    if (start < d.length && d.length - start <= limitBytes - total) {
      const chunk = d.subarray(start);
      const h = hexHash(sha256(chunk));
      if (!seen.has(h)) {
        seen.add(h);
        collected.push(chunk.slice());
        total += chunk.length;
      }
    }
    await yieldToUI();
    if (total > limitBytes - 16384) {
      log?.('Dictionary capacity reached; remaining source data not included.');
      break;
    }
  }

  if (!total) throw new Error('Dictionary corpus is empty');
  const pool = bytesConcat(...collected);
  const info = loadDictionary(pool);
  log?.('Progress dictionary: complete');
  log?.(`Shared dictionary: ${pool.length} bytes; SHA-256 ${info.sha256Hex}`);
  return { bytes: pool, info };
}
