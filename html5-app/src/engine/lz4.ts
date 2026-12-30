// Pure-TS LZ4 block compressor & LZ4_decompress_safe-compatible decoder.
// Produces standard LZ4 raw blocks interoperable with C++ rngenc/rnggen (kind=1 & hybrid mode=7).

const MIN_MATCH = 4;
const LAST_LITERALS = 5;
const MFLIMIT = 12;
const MAX_DISTANCE = 65535;
const HASH_LOG = 16;
const HASH_SIZE = 1 << HASH_LOG;

function hash4(src: Uint8Array, pos: number): number {
  const v =
    (src[pos] |
      (src[pos + 1] << 8) |
      (src[pos + 2] << 16) |
      (src[pos + 3] << 24)) >>>
    0;
  return (Math.imul(v, 2654435761) >>> (32 - HASH_LOG)) & (HASH_SIZE - 1);
}

function read32(src: Uint8Array, pos: number): number {
  return (
    (src[pos] |
      (src[pos + 1] << 8) |
      (src[pos + 2] << 16) |
      (src[pos + 3] << 24)) >>>
    0
  );
}

export function lz4CompressBlock(src: Uint8Array, hc = false): Uint8Array | null {
  const n = src.length;
  if (n === 0) return new Uint8Array(0);
  if (n < MFLIMIT + 1) return null;

  const maxOut = n + Math.floor(n / 255) + 16;
  const dst = new Uint8Array(maxOut);
  const table = new Int32Array(HASH_SIZE).fill(-1);
  const prev = hc ? new Int32Array(n).fill(-1) : null;
  const maxChain = hc ? 32 : 1;

  let sp = 0;
  let dp = 0;
  let anchor = 0;
  const mflimit = n - MFLIMIT;
  const matchLimit = n - LAST_LITERALS;

  const emitSequence = (
    litStart: number,
    litLen: number,
    offset: number,
    matchLen: number
  ): boolean => {
    const ml = matchLen - MIN_MATCH;
    const needed =
      1 +
      (litLen >= 15 ? Math.floor((litLen - 15) / 255) + 1 : 0) +
      litLen +
      2 +
      (ml >= 15 ? Math.floor((ml - 15) / 255) + 1 : 0);
    if (dp + needed >= n) return false;
    const tokenPos = dp++;
    let token = 0;
    if (litLen >= 15) {
      token |= 0xf0;
      let rem = litLen - 15;
      while (rem >= 255) {
        dst[dp++] = 255;
        rem -= 255;
      }
      dst[dp++] = rem;
    } else {
      token |= litLen << 4;
    }
    if (litLen > 0) {
      dst.set(src.subarray(litStart, litStart + litLen), dp);
      dp += litLen;
    }
    dst[dp++] = offset & 0xff;
    dst[dp++] = (offset >>> 8) & 0xff;
    if (ml >= 15) {
      token |= 0x0f;
      let rem = ml - 15;
      while (rem >= 255) {
        dst[dp++] = 255;
        rem -= 255;
      }
      dst[dp++] = rem;
    } else {
      token |= ml;
    }
    dst[tokenPos] = token;
    return true;
  };

  while (sp < mflimit) {
    const h = hash4(src, sp);
    let cand = table[h];
    if (prev) prev[sp] = cand;
    table[h] = sp;

    let bestLen = 0;
    let bestOff = 0;
    let steps = maxChain;
    const v = read32(src, sp);

    while (cand >= 0 && sp - cand <= MAX_DISTANCE && steps-- > 0) {
      if (read32(src, cand) === v) {
        let len = MIN_MATCH;
        while (sp + len < matchLimit && src[cand + len] === src[sp + len]) {
          len++;
        }
        if (len > bestLen) {
          bestLen = len;
          bestOff = sp - cand;
          if (!hc || bestLen >= 128) break;
        }
      }
      if (!prev) break;
      cand = prev[cand];
    }

    if (bestLen >= MIN_MATCH) {
      if (!emitSequence(anchor, sp - anchor, bestOff, bestLen)) return null;
      const end = sp + bestLen;
      if (prev) {
        for (let i = sp + 1; i < Math.min(end, mflimit); i++) {
          const hh = hash4(src, i);
          prev[i] = table[hh];
          table[hh] = i;
        }
      } else if (end - 2 < mflimit) {
        table[hash4(src, end - 2)] = end - 2;
      }
      sp = end;
      anchor = sp;
    } else {
      sp++;
    }
  }

  const lastLit = n - anchor;
  const tailNeed =
    1 + (lastLit >= 15 ? Math.floor((lastLit - 15) / 255) + 1 : 0) + lastLit;
  if (dp + tailNeed >= n) return null;

  if (lastLit >= 15) {
    dst[dp++] = 0xf0;
    let rem = lastLit - 15;
    while (rem >= 255) {
      dst[dp++] = 255;
      rem -= 255;
    }
    dst[dp++] = rem;
  } else {
    dst[dp++] = lastLit << 4;
  }
  dst.set(src.subarray(anchor, n), dp);
  dp += lastLit;

  return dp < n ? dst.slice(0, dp) : null;
}

export function lz4DecompressSafe(
  src: Uint8Array,
  expectedLength: number
): Uint8Array {
  const dst = new Uint8Array(expectedLength);
  let sp = 0;
  let dp = 0;
  const srcEnd = src.length;

  while (sp < srcEnd) {
    const token = src[sp++];
    let litLen = token >>> 4;
    if (litLen === 15) {
      let s = 255;
      while (s === 255) {
        if (sp >= srcEnd) throw new Error('Invalid LZ4 block');
        s = src[sp++];
        litLen += s;
      }
    }
    if (litLen > srcEnd - sp || litLen > expectedLength - dp) {
      throw new Error('Invalid LZ4 block');
    }
    dst.set(src.subarray(sp, sp + litLen), dp);
    sp += litLen;
    dp += litLen;

    if (sp >= srcEnd) break;
    if (srcEnd - sp < 2) throw new Error('Invalid LZ4 block');
    const offset = src[sp] | (src[sp + 1] << 8);
    sp += 2;
    if (offset === 0 || offset > dp) throw new Error('Invalid LZ4 block');

    let matchLen = token & 0x0f;
    if (matchLen === 15) {
      let s = 255;
      while (s === 255) {
        if (sp >= srcEnd) throw new Error('Invalid LZ4 block');
        s = src[sp++];
        matchLen += s;
      }
    }
    matchLen += MIN_MATCH;
    if (matchLen > expectedLength - dp) throw new Error('Invalid LZ4 block');

    let mp = dp - offset;
    for (let i = 0; i < matchLen; i++) {
      dst[dp++] = dst[mp++];
    }
  }

  if (dp !== expectedLength) {
    throw new Error('Invalid LZ4 block');
  }
  return dst;
}
