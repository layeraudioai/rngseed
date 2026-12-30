import { SEED_ALPHABET, SEED_PREFIXES } from './version';

export const U64_MASK = 0xffffffffffffffffn;
export const U32_MASK = 0xffffffffn;

export const textEncoder = new TextEncoder();
export const textDecoder = new TextDecoder('utf-8', { fatal: false });

export function utf8Encode(s: string): Uint8Array {
  return textEncoder.encode(s);
}

export function utf8Decode(b: Uint8Array): string {
  return textDecoder.decode(b);
}

export class ByteWriter {
  private buf: Uint8Array;
  private len = 0;

  constructor(initialCapacity = 1024) {
    this.buf = new Uint8Array(Math.max(16, initialCapacity));
  }

  private ensure(extra: number): void {
    const need = this.len + extra;
    if (need <= this.buf.length) return;
    let next = this.buf.length * 2;
    while (next < need) next *= 2;
    const copy = new Uint8Array(next);
    copy.set(this.buf.subarray(0, this.len));
    this.buf = copy;
  }

  get size(): number {
    return this.len;
  }

  putByte(b: number): void {
    this.ensure(1);
    this.buf[this.len++] = b & 0xff;
  }

  writeBytes(data: Uint8Array, offset = 0, count = data.length - offset): void {
    if (count <= 0) return;
    this.ensure(count);
    this.buf.set(data.subarray(offset, offset + count), this.len);
    this.len += count;
  }

  putVarint(v: number | bigint): void {
    let n = typeof v === 'bigint' ? v : BigInt(Math.floor(v));
    if (n < 0n) throw new Error('Negative varint');
    while (n >= 128n) {
      this.putByte(Number((n & 127n) | 128n));
      n >>= 7n;
    }
    this.putByte(Number(n));
  }

  putU32LE(c: number): void {
    this.ensure(4);
    this.buf[this.len++] = c & 0xff;
    this.buf[this.len++] = (c >>> 8) & 0xff;
    this.buf[this.len++] = (c >>> 16) & 0xff;
    this.buf[this.len++] = (c >>> 24) & 0xff;
  }

  putWordLE(val: bigint, width: number): void {
    this.ensure(width);
    let x = val;
    for (let i = 0; i < width; i++) {
      this.buf[this.len++] = Number(x & 0xffn);
      x >>= 8n;
    }
  }

  toUint8Array(): Uint8Array {
    return this.buf.slice(0, this.len);
  }
}

export class ByteReader {
  readonly data: Uint8Array;
  pos = 0;

  constructor(data: Uint8Array) {
    this.data = data;
  }

  get remaining(): number {
    return this.data.length - this.pos;
  }

  get eof(): boolean {
    return this.pos >= this.data.length;
  }

  getByte(): number {
    if (this.pos >= this.data.length) return -1;
    return this.data[this.pos++];
  }

  readBytes(n: number): Uint8Array {
    if (n < 0 || n > this.data.length - this.pos) {
      throw new Error('Truncated input');
    }
    const out = this.data.slice(this.pos, this.pos + n);
    this.pos += n;
    return out;
  }

  readInto(dst: Uint8Array, dstOffset: number, n: number): void {
    if (n < 0 || n > this.data.length - this.pos) {
      throw new Error('Truncated input');
    }
    dst.set(this.data.subarray(this.pos, this.pos + n), dstOffset);
    this.pos += n;
  }

  getVarint(): bigint {
    let n = 0n;
    for (let j = 0; j < 10; j++) {
      const x = this.getByte();
      if (x < 0 || (j === 9 && x > 1)) throw new Error('Invalid integer');
      n |= BigInt(x & 127) << BigInt(7 * j);
      if (x < 128) return n;
    }
    throw new Error('Invalid integer');
  }

  getVarintNum(): number {
    const v = this.getVarint();
    if (v > BigInt(Number.MAX_SAFE_INTEGER)) {
      throw new Error('Integer exceeds safe range');
    }
    return Number(v);
  }

  getU32LE(): number {
    if (this.data.length - this.pos < 4) throw new Error('Missing checksum');
    const c =
      (this.data[this.pos] |
        (this.data[this.pos + 1] << 8) |
        (this.data[this.pos + 2] << 16) |
        (this.data[this.pos + 3] << 24)) >>>
      0;
    this.pos += 4;
    return c;
  }

  readWordLE(width: number): bigint {
    if (this.data.length - this.pos < width) throw new Error('Truncated input');
    let v = 0n;
    for (let j = 0; j < width; j++) {
      v |= BigInt(this.data[this.pos++]) << BigInt(8 * j);
    }
    return v;
  }
}

export function vsize(v: number | bigint): number {
  let x = typeof v === 'bigint' ? v : BigInt(v);
  let n = 1;
  while (x >= 128n) {
    x >>= 7n;
    n++;
  }
  return n;
}

// CRC-32 matching rng.cpp
const CRC_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let v = i;
  for (let j = 0; j < 8; j++) {
    v = (v >>> 1) ^ (0xedb88320 & (0 - (v & 1)));
  }
  CRC_TABLE[i] = v >>> 0;
}

export function crc32Update(
  c: number,
  data: Uint8Array,
  offset = 0,
  length = data.length - offset
): number {
  let cur = c >>> 0;
  const end = offset + length;
  for (let i = offset; i < end; i++) {
    cur = ((cur >>> 8) ^ CRC_TABLE[(cur ^ data[i]) & 255]) >>> 0;
  }
  return cur >>> 0;
}

export function crc32(data: Uint8Array): number {
  return (~crc32Update(0xffffffff, data)) >>> 0;
}

// Pure-TS SHA-256 matching sha256.hpp
const SHA_K = new Uint32Array([
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
  0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
  0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
  0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
  0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
  0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
  0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
  0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
  0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
]);

function rotr32(x: number, n: number): number {
  return ((x >>> n) | (x << (32 - n))) >>> 0;
}

export class Sha256 {
  private h = new Uint32Array([
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
  ]);
  private b = new Uint8Array(64);
  private used = 0;
  private bytes = 0n;
  private w = new Uint32Array(64);

  private block(): void {
    const b = this.b;
    const w = this.w;
    for (let j = 0; j < 16; j++) {
      w[j] =
        ((b[4 * j] << 24) |
          (b[4 * j + 1] << 16) |
          (b[4 * j + 2] << 8) |
          b[4 * j + 3]) >>>
        0;
    }
    for (let j = 16; j < 64; j++) {
      const x = w[j - 15];
      const y = w[j - 2];
      const s0 = (rotr32(x, 7) ^ rotr32(x, 18) ^ (x >>> 3)) >>> 0;
      const s1 = (rotr32(y, 17) ^ rotr32(y, 19) ^ (y >>> 10)) >>> 0;
      w[j] = (w[j - 16] + s0 + w[j - 7] + s1) >>> 0;
    }
    let a = this.h[0];
    let bb = this.h[1];
    let c = this.h[2];
    let d = this.h[3];
    let e = this.h[4];
    let f = this.h[5];
    let g = this.h[6];
    let z = this.h[7];
    for (let j = 0; j < 64; j++) {
      const S1 = (rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25)) >>> 0;
      const ch = ((e & f) ^ (~e & g)) >>> 0;
      const t = (z + S1 + ch + SHA_K[j] + w[j]) >>> 0;
      const S0 = (rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22)) >>> 0;
      const maj = ((a & bb) ^ (a & c) ^ (bb & c)) >>> 0;
      const u = (S0 + maj) >>> 0;
      z = g;
      g = f;
      f = e;
      e = (d + t) >>> 0;
      d = c;
      c = bb;
      bb = a;
      a = (t + u) >>> 0;
    }
    this.h[0] = (this.h[0] + a) >>> 0;
    this.h[1] = (this.h[1] + bb) >>> 0;
    this.h[2] = (this.h[2] + c) >>> 0;
    this.h[3] = (this.h[3] + d) >>> 0;
    this.h[4] = (this.h[4] + e) >>> 0;
    this.h[5] = (this.h[5] + f) >>> 0;
    this.h[6] = (this.h[6] + g) >>> 0;
    this.h[7] = (this.h[7] + z) >>> 0;
  }

  add(data: Uint8Array, offset = 0, length = data.length - offset): this {
    let p = offset;
    let n = length;
    this.bytes += BigInt(n);
    while (n > 0) {
      const t = Math.min(n, 64 - this.used);
      this.b.set(data.subarray(p, p + t), this.used);
      this.used += t;
      p += t;
      n -= t;
      if (this.used === 64) {
        this.block();
        this.used = 0;
      }
    }
    return this;
  }

  finish(): Uint8Array {
    const bits = this.bytes * 8n;
    this.add(new Uint8Array([0x80]));
    const zero = new Uint8Array([0]);
    while (this.used !== 56) this.add(zero);
    const lenBuf = new Uint8Array(8);
    for (let j = 7; j >= 0; j--) {
      lenBuf[7 - j] = Number((bits >> BigInt(8 * j)) & 0xffn);
    }
    this.add(lenBuf);
    const out = new Uint8Array(32);
    for (let j = 0; j < 32; j++) {
      out[j] = (this.h[j >> 2] >>> (24 - 8 * (j & 3))) & 0xff;
    }
    return out;
  }
}

export function sha256(data: Uint8Array): Uint8Array {
  return new Sha256().add(data).finish();
}

export function hexHash(d: Uint8Array): string {
  const hex = '0123456789abcdef';
  let s = '';
  for (let i = 0; i < d.length; i++) {
    s += hex[d[i] >> 4] + hex[d[i] & 15];
  }
  return s;
}

export function bytesEqual(a: Uint8Array, b: Uint8Array): boolean {
  if (a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) {
    if (a[i] !== b[i]) return false;
  }
  return true;
}

export function bytesConcat(...parts: Uint8Array[]): Uint8Array {
  let total = 0;
  for (const p of parts) total += p.length;
  const out = new Uint8Array(total);
  let off = 0;
  for (const p of parts) {
    out.set(p, off);
    off += p.length;
  }
  return out;
}

// Printable seed base64url encoding matching rng.cpp
export function encodePrintableSeed(data: Uint8Array, prefix = 'RN.'): string {
  let out = prefix;
  let v = 0;
  let bits = 0;
  for (let i = 0; i < data.length; i++) {
    v = (v << 8) | data[i];
    bits += 8;
    while (bits >= 6) {
      bits -= 6;
      out += SEED_ALPHABET[(v >>> bits) & 63];
    }
  }
  if (bits > 0) {
    out += SEED_ALPHABET[(v << (6 - bits)) & 63];
  }
  return out;
}

export function decodePrintableSeed(input: string): Uint8Array {
  const s = input.trim();
  if (s.length < 3 || !SEED_PREFIXES.has(s.slice(0, 3))) {
    throw new Error('Invalid seed prefix');
  }
  const out: number[] = [];
  let v = 0;
  let bits = 0;
  for (let j = 3; j < s.length; j++) {
    const k = SEED_ALPHABET.indexOf(s[j]);
    if (k < 0) throw new Error('Invalid seed character');
    v = (v << 6) | k;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push((v >>> bits) & 0xff);
    }
  }
  if (bits === 6 || (bits > 0 && (v & ((1 << bits) - 1)) !== 0)) {
    throw new Error('Invalid seed padding');
  }
  return new Uint8Array(out);
}

export function isPrintableSeedString(s: string): boolean {
  const t = s.trim();
  return t.length > 3 && SEED_PREFIXES.has(t.slice(0, 3));
}

// PRNG helpers matching rng.cpp & hybrid.hpp
export function step32(x: number): number {
  let v = x >>> 0;
  v = (v ^ (v << 13)) >>> 0;
  v = (v ^ (v >>> 17)) >>> 0;
  v = (v ^ (v << 5)) >>> 0;
  return v >>> 0;
}

export function lcg32(x: number): number {
  return (Math.imul(x >>> 0, 1664525) + 1013904223) >>> 0;
}

export function word32LE(data: Uint8Array, pos: number): number {
  return (
    (data[pos] |
      (data[pos + 1] << 8) |
      (data[pos + 2] << 16) |
      (data[pos + 3] << 24)) >>>
    0
  );
}

export function word64LE(data: Uint8Array, pos: number): bigint {
  return (
    BigInt(data[pos]) |
    (BigInt(data[pos + 1]) << 8n) |
    (BigInt(data[pos + 2]) << 16n) |
    (BigInt(data[pos + 3]) << 24n) |
    (BigInt(data[pos + 4]) << 32n) |
    (BigInt(data[pos + 5]) << 40n) |
    (BigInt(data[pos + 6]) << 48n) |
    (BigInt(data[pos + 7]) << 56n)
  );
}

export function loadWord(
  data: Uint8Array,
  pos: number,
  width: number,
  be: boolean
): bigint {
  let v = 0n;
  for (let j = 0; j < width; j++) {
    v |= BigInt(data[pos + j]) << BigInt(8 * (be ? width - 1 - j : j));
  }
  return v;
}

export function maskWord(width: number): bigint {
  return width === 8 ? U64_MASK : (1n << BigInt(8 * width)) - 1n;
}

export function next64(x: bigint): bigint {
  let v = x & U64_MASK;
  v = (v ^ ((v << 13n) & U64_MASK)) & U64_MASK;
  v = (v ^ (v >> 7n)) & U64_MASK;
  v = (v ^ ((v << 17n) & U64_MASK)) & U64_MASK;
  return v;
}

export function mix64(x: bigint): bigint {
  let v = x & U64_MASK;
  v = ((v ^ (v >> 30n)) * 0xbf58476d1ce4e5b9n) & U64_MASK;
  v = ((v ^ (v >> 27n)) * 0x94d049bb133111ebn) & U64_MASK;
  return (v ^ (v >> 31n)) & U64_MASK;
}

export function unmix64(x: bigint): bigint {
  let v = x & U64_MASK;
  v = (v ^ (v >> 31n) ^ (v >> 62n)) & U64_MASK;
  v = (v * 0x319642b2d24d8ec3n) & U64_MASK;
  v = (v ^ (v >> 27n) ^ (v >> 54n)) & U64_MASK;
  v = (v * 0x96de1b173f119089n) & U64_MASK;
  v = (v ^ (v >> 30n) ^ (v >> 60n)) & U64_MASK;
  return v;
}

export function seqAdvance(
  type: number,
  state: { a: bigint; b: bigint },
  c: bigint
): void {
  if (type === 0) {
    const t = (state.a + state.b) & U64_MASK;
    state.a = state.b;
    state.b = t;
  } else if (type === 1) {
    state.a = (state.a + state.b) & U64_MASK;
    state.b = (state.b + c) & U64_MASK;
  } else if (type === 2) {
    state.a = (state.a ^ state.b) & U64_MASK;
  } else {
    state.a =
      (state.a * 6364136223846793005n + 1442695040888963407n) & U64_MASK;
  }
}

export function anchorHash(data: Uint8Array, pos: number): number {
  let x = word64LE(data, pos);
  x = (x ^ (x >> 33n)) & U64_MASK;
  x = (x * 0xff51afd7ed558ccdn) & U64_MASK;
  x = (x ^ (x >> 33n)) & U64_MASK;
  return Number(x & 0xffffffffn) >>> 0;
}

export function formatPercentUnits(units: number): string {
  const frac = String(10000 + (units % 10000)).slice(1);
  return `${Math.floor(units / 10000)}.${frac}`;
}

export function budgetBytes(n: number, units: number): number {
  return (
    Math.floor(n / 1_000_000) * units +
    Math.floor(((n % 1_000_000) * units) / 1_000_000)
  );
}

// Swap equal adjacent 64-byte blocks strictly inside the first/last 4096 bytes.
export function shuffleBlock(
  buf: Uint8Array,
  offset: number,
  total: number,
  units: number
): void {
  if (!units || total < 8192) return;
  const lo = Math.max(offset, 4096);
  const hi = Math.min(offset + buf.length, total - 4096);
  if (hi <= lo) return;
  const pairs = Math.floor(budgetBytes(hi - lo, units) / 128);
  for (let j = 0; j < pairs; j++) {
    const at = lo - offset + j * 128;
    for (let k = 0; k < 64; k++) {
      const tmp = buf[at + k];
      buf[at + k] = buf[at + 64 + k];
      buf[at + 64 + k] = tmp;
    }
  }
}

export function sanitizeFilename(name: string): string {
  const clean = name.replace(/[/\\:\0]/g, '_').trim();
  if (!clean || clean === '.' || clean === '..') return 'file.bin';
  return clean.slice(0, 4096);
}

export function yieldToUI(): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, 0));
}

export function formatBytes(n: number): string {
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(2)} KiB`;
  return `${(n / (1024 * 1024)).toFixed(2)} MiB`;
}
