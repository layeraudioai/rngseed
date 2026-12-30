import { zipSync } from 'fflate';
import {
  ByteReader,
  ByteWriter,
  Sha256,
  budgetBytes,
  bytesEqual,
  crc32Update,
  decodePrintableSeed,
  encodePrintableSeed,
  hexHash,
  isPrintableSeedString,
  sanitizeFilename,
  sha256,
  shuffleBlock,
  step32,
  utf8Decode,
  utf8Encode,
  yieldToUI,
} from './codec-util';
import {
  contextDecode,
  contextEncode,
  hybridDecode,
  hybridEncode,
  partialDecode,
  partialEncode,
  proceduralEncode,
  stripPngMetadata,
} from './codecs';
import { lz4CompressBlock, lz4DecompressSafe } from './lz4';
import {
  DICT_MAX,
  PAT_WINDOW,
  buildSmartDictionaryBytes,
  expandPatternScript,
  loadDictionary,
  packPatternSeed,
  serializeSmartDictionary,
  trainSmartDictionary,
  type DictSourceFile,
} from './patterns';
import { CHUNK } from './version';

export type CodecName =
  | 'auto'
  | 'ultimate'
  | 'native-lz4'
  | 'native-zstd'
  | 'native-xz'
  | 'lz4'
  | 'zstd'
  | 'lzma2'
  | 'raw'
  | 'procedural'
  | 'hybrid'
  | 'context'
  | 'patterns'
  | 'patterns-fast';

export type MinifyMode = 'off' | 'reversible' | 'metadata';

export interface EncodeOptions {
  level: number; // 0..20
  codec: CodecName;
  exhaustive: boolean;
  patternSearch: boolean;
  manualPatterns: boolean;
  depth: number; // 2..8
  minify: MinifyMode;
  rngUnits: number; // 0..1000 (0.0001% units)
  lossUnits: number; // 0..100000 (0.0001% units)
  threads: number;
  memoryMiB: number;
  shortLimit?: number;
  printSeed?: boolean;
  dictionaryBytes?: Uint8Array | null;
}

export interface HeaderInfo {
  name: string;
  total: number;
  version: number;
  expectedCrc: number;
}

export function readHeader(r: ByteReader): HeaderInfo {
  const m = r.readBytes(4);
  if (
    m[0] !== 82 || // 'R'
    m[1] !== 78 || // 'N'
    m[2] !== 71 || // 'G'
    m[3] < 1 ||
    m[3] > 25
  ) {
    throw new Error('Unknown seed format');
  }
  const k = r.getVarintNum();
  if (!k || k > 4096) throw new Error('Invalid filename');
  const name = utf8Decode(r.readBytes(k));
  if (
    name === '.' ||
    name === '..' ||
    /[/\\:\0]/.test(name)
  ) {
    throw new Error('Unsafe filename');
  }
  const total = r.getVarintNum();
  const expectedCrc = m[3] === 1 ? r.getU32LE() : 0;
  return { name, total, version: m[3], expectedCrc };
}

function writeHeader(
  out: ByteWriter,
  versionByte: number,
  name: string,
  total: number
): void {
  const nameBytes = utf8Encode(name);
  out.writeBytes(new Uint8Array([82, 78, 71, versionByte]));
  out.putVarint(nameBytes.length);
  out.writeBytes(nameBytes);
  out.putVarint(total);
}

const NATIVE_ONLY_CODECS = new Set<CodecName>([
  'zstd',
  'lzma2',
  'native-lz4',
  'native-zstd',
  'native-xz',
]);

function compressBlock(
  src: Uint8Array,
  level: number,
  codec: CodecName,
  exhaustive: boolean
): { kind: number; data: Uint8Array } {
  const n = src.length;
  const eff = level;
  const lv = Math.min(level, 12);
  let bestKind = 0;
  let bestData: Uint8Array = src;

  const consider = (kind: number, data: Uint8Array | null) => {
    if (data && data.length > 0 && data.length < bestData.length) {
      bestKind = kind;
      bestData = data;
    }
  };

  if (lv > 0 && (codec === 'auto' || codec === 'procedural')) {
    const p = proceduralEncode(src, lv);
    if (p) consider(p.kind, p.data);
  }

  if (bestData.length > 1 && lv > 0 && (codec === 'auto' || codec === 'lz4')) {
    const z = lz4CompressBlock(src, lv > 2);
    consider(1, z);
  }

  if (
    lv > 0 &&
    bestData.length > 12 &&
    (codec === 'auto' || codec === 'procedural' || codec === 'hybrid')
  ) {
    const h = hybridEncode(src, lv, false);
    consider(8, h);
    if (lv >= 6) {
      const alt = hybridEncode(src, lv, true);
      consider(8, alt);
    }
  }

  if (
    eff >= 16 &&
    bestData.length > 16 &&
    n <= 256 * 1024 &&
    (codec === 'context' ||
      (codec === 'auto' && (exhaustive || bestData.length > (n * 3) / 4)))
  ) {
    consider(14, contextEncode(src));
  }

  return { kind: bestKind, data: bestData };
}

function packBlocks(
  input: Uint8Array,
  name: string,
  level: number,
  codec: CodecName,
  exhaustive: boolean,
  blockSize: number,
  shared: boolean,
  log?: (msg: string) => void
): Uint8Array {
  const total = input.length;
  const out = new ByteWriter(Math.max(128, Math.floor(total / 2)));
  writeHeader(out, shared ? 22 : 14, name, total); // RNG\26 or RNG\16

  const history: Array<{ index: number; data: Uint8Array }> = [];
  let historyBytes = 0;
  let index = 0;
  let c = 0xffffffff;

  for (let off = 0; off < total; ) {
    const n = Math.min(blockSize, total - off);
    const src = input.subarray(off, off + n);
    c = crc32Update(c, src);

    let distance = 0;
    if (level > 0 && codec === 'auto') {
      for (let h = history.length - 1; h >= 0; h--) {
        if (bytesEqual(history[h].data, src)) {
          distance = index - history[h].index;
          break;
        }
      }
    }

    let patch: Uint8Array | null = null;
    if (!distance && level >= 6 && codec === 'auto' && history.length > 0) {
      patch = partialEncode(src, history[history.length - 1].data);
    }

    if (level > 0 && codec === 'auto') {
      history.push({ index, data: src });
      historyBytes += src.length;
      const maxCount = shared ? 255 : 8;
      while (history.length > maxCount || historyBytes > 32 * 1024 * 1024) {
        historyBytes -= history.shift()!.data.length;
      }
    }
    index++;

    let blk: { kind: number; data: Uint8Array };
    if (distance > 0 && distance <= 255) {
      blk = { kind: 9, data: new Uint8Array([distance]) };
    } else {
      blk = compressBlock(src, level, codec, exhaustive);
      if (patch && patch.length < blk.data.length) {
        blk = { kind: 10, data: patch };
      }
    }

    out.putVarint(n);
    out.putVarint(blk.data.length * 16 + blk.kind);
    out.writeBytes(blk.data);
    if (log) {
      log(`Block codec ${blk.kind}: ${n} -> ${blk.data.length} bytes`);
    }
    off += n;
  }

  out.putU32LE((~c) >>> 0);
  return out.toUint8Array();
}

function decompressBlock(
  src: Uint8Array,
  kind: number,
  n: number
): Uint8Array {
  if (kind === 0) {
    if (src.length !== n) throw new Error('Invalid raw block');
    return src;
  }
  if (kind === 1) {
    return lz4DecompressSafe(src, n);
  }
  if (kind === 2) {
    throw new Error('Zstd block (kind 2) requires the native rnggen binary');
  }
  if (kind === 3) {
    throw new Error('LZMA2 block (kind 3) requires the native rnggen binary');
  }
  if (kind === 8) {
    return hybridDecode(src, n);
  }
  if (kind === 14) {
    return contextDecode(src, n);
  }
  if (kind === 11 || kind === 12) {
    throw new Error(
      `Zstd-wrapped transform block (kind ${kind}) requires the native rnggen binary`
    );
  }
  if (kind >= 4 && kind <= 7) {
    const z = src.length;
    if (
      (kind === 4 && z !== 1) ||
      (kind === 5 && z !== 2) ||
      (kind === 6 && z >= n) ||
      (kind === 7 && z !== 4)
    ) {
      throw new Error('Invalid procedural block');
    }
    const dst = new Uint8Array(n);
    let x =
      kind === 7
        ? (src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24)) >>> 0
        : 0;
    for (let j = 0; j < n; j++) {
      if (kind === 4) dst[j] = src[0];
      else if (kind === 5) dst[j] = (src[0] + j * src[1]) & 255;
      else if (kind === 6) dst[j] = src[j % z];
      else {
        if (j > 0 && j % 4 === 0) x = step32(x);
        dst[j] = (x >>> (8 * (j % 4))) & 255;
      }
    }
    return dst;
  }
  throw new Error(`Unknown block codec (${kind})`);
}

function unpackBlocks(
  r: ByteReader,
  h: HeaderInfo
): Uint8Array {
  let c = 0xffffffff;
  let left = h.total;
  const out = new ByteWriter(h.total);
  const history: Uint8Array[] = [];
  let historyBytes = 0;
  const base = h.version >= 5 ? 16 : h.version === 4 ? 8 : h.version === 3 ? 4 : 2;

  while (left > 0) {
    const length = h.version >= 11 ? r.getVarintNum() : Math.min(CHUNK, left);
    if (!length || length > CHUNK || length > left) {
      throw new Error('Invalid block length');
    }
    const tag = r.getVarintNum();
    const z = Math.floor(tag / base);
    const kind = tag % base;
    if (!z || z > CHUNK) throw new Error('Invalid block');
    if (
      (kind === 14 && h.version < 12) ||
      (kind === 12 && h.version < 10) ||
      (kind === 11 && h.version < 9)
    ) {
      throw new Error('Invalid transform version');
    }
    const payload = r.readBytes(z);
    if (kind === 15) {
      throw new Error('Zstd-wrapped recipe block (kind 15) requires the native rnggen binary');
    }

    let block: Uint8Array;
    if (kind === 13 && h.version >= 11) {
      throw new Error('Zstd dictionary block (kind 13) requires the native rnggen binary');
    } else if (kind === 10 && h.version >= 8) {
      if (!history.length) throw new Error('Missing partial history');
      block = partialDecode(payload, history[history.length - 1], length);
    } else if (kind === 9 && h.version >= 7) {
      if (z !== 1 || payload[0] === 0 || payload[0] > history.length) {
        throw new Error('Invalid block reference');
      }
      const ref = history[history.length - payload[0]];
      if (ref.length !== length) throw new Error('Invalid reference length');
      block = ref;
    } else {
      block = decompressBlock(payload, kind, length);
    }

    c = crc32Update(c, block);
    out.writeBytes(block);
    if (h.version >= 7) {
      history.push(block);
      historyBytes += block.length;
      const maxCount = h.version === 22 ? 255 : 8;
      while (history.length > maxCount || historyBytes > 32 * 1024 * 1024) {
        historyBytes -= history.shift()!.length;
      }
    }
    left -= length;
  }

  const expected = h.version >= 2 ? r.getU32LE() : h.expectedCrc;
  if (!r.eof || ((~c) >>> 0) !== expected) {
    throw new Error('Seed integrity check failed');
  }
  return out.toUint8Array();
}

function restorePattern(
  r: ByteReader,
  total: number,
  dictBytes: Uint8Array | null | undefined,
  sharedZstd: boolean,
  log?: (msg: string) => void
): Uint8Array {
  const flags = r.getByte();
  if (flags < 0 || flags > 1 || (sharedZstd && flags !== 1)) {
    throw new Error('Invalid pattern flags');
  }
  let dict: Uint8Array = new Uint8Array(0);
  if (flags === 1) {
    const expected = r.readBytes(32);
    if (!dictBytes || !dictBytes.length) {
      throw new Error(
        `This seed needs the original shared dictionary, SHA-256 ${hexHash(expected)}`
      );
    }
    const info = loadDictionary(dictBytes);
    dict = info.pool;
    if (sharedZstd && !dict.length) throw new Error('Shared Zstd dictionary is empty');
    if (!bytesEqual(sha256(dict), expected)) {
      throw new Error('Shared dictionary SHA-256 mismatch');
    }
  }

  const hasher = new Sha256();
  const out = new ByteWriter(total);

  for (let left = total; left > 0; ) {
    const n = r.getVarintNum();
    const mode = r.getByte();
    const stored = r.getVarintNum();
    if (!n || n > PAT_WINDOW || n > left || mode < 0 || mode > (sharedZstd ? 7 : 5) || !stored || stored > n + 64) {
      throw new Error('Invalid pattern window');
    }
    const raw = mode ? r.getVarintNum() : stored;
    const maxRaw = mode === 3 || mode === 5 ? n + Math.floor(n / 2) + 64 : n + 64;
    if (!raw || raw > maxRaw || (mode >= 6 && raw !== n)) {
      throw new Error('Invalid pattern recipe size');
    }
    if (mode === 2 || mode === 4) {
      r.getVarintNum();
      r.getByte();
    }
    const payload = r.readBytes(stored);
    if (mode !== 0) {
      throw new Error(
        `Compressed pattern window (mode ${mode}) requires the native rnggen binary`
      );
    }
    const decoded = expandPatternScript(payload, n, dict);
    hasher.add(decoded);
    out.writeBytes(decoded);
    left -= n;
  }

  const expected = r.readBytes(32);
  const actual = hasher.finish();
  if (!r.eof || !bytesEqual(actual, expected)) {
    throw new Error('Pattern SHA-256 reconstruction mismatch');
  }
  log?.(`Pattern SHA-256 verified: ${hexHash(actual)}`);
  return out.toUint8Array();
}

export function restoreFromReader(
  r: ByteReader,
  h: HeaderInfo,
  dictBytes?: Uint8Array | null,
  depth = 0,
  log?: (msg: string) => void
): Uint8Array {
  if (depth >= 8) throw new Error('Chain depth limit exceeded');
  if (h.version === 24 || h.version === 25) {
    return restorePattern(r, h.total, dictBytes, h.version === 25, log);
  }
  if (h.version === 23) {
    const originalSize = r.getVarintNum();
    const originalHash = r.readBytes(32);
    const expectedHash = r.readBytes(32);
    const metaCrc = r.getU32LE();
    const mc = (~crc32Update(crc32Update(0xffffffff, originalHash), expectedHash)) >>> 0;
    if (mc !== metaCrc) throw new Error('SHA metadata CRC mismatch');
    const inner = readHeader(r);
    if (inner.version === 23 || inner.total !== h.total || inner.name !== h.name || originalSize < h.total) {
      throw new Error('Invalid SHA envelope');
    }
    const data = restoreFromReader(r, inner, dictBytes, depth, log);
    if (data.length !== h.total || !bytesEqual(sha256(data), expectedHash)) {
      throw new Error('SHA-256 reconstruction mismatch');
    }
    log?.(`Original SHA-256: ${hexHash(originalHash)}`);
    log?.(`Reconstructed SHA-256: ${hexHash(expectedHash)}`);
    log?.('SHA-256 verified');
    return data;
  }
  if (h.version < 15 || h.version === 22) {
    return unpackBlocks(r, h);
  }
  if (h.version === 21) {
    const removed = r.getVarintNum();
    if (!removed || removed > budgetBytes(h.total + removed, 100000)) {
      throw new Error('Invalid metadata removal count');
    }
    const inner = readHeader(r);
    if (inner.total !== h.total || inner.name !== h.name || (inner.version >= 20 && inner.version !== 22)) {
      throw new Error('Invalid metadata seed');
    }
    const data = restoreFromReader(r, inner, dictBytes, depth, log);
    log?.(`Metadata removed: ${removed} bytes`);
    return data;
  }
  if (h.version === 20) {
    const units = r.getVarintNum();
    const changed = r.getVarintNum();
    const expectedCrc = r.getU32LE();
    if (units > 1000 || changed > budgetBytes(h.total, 100000)) {
      throw new Error('Invalid preprocessing metadata');
    }
    const inner = readHeader(r);
    if (inner.total !== h.total || inner.name !== h.name || (inner.version >= 20 && inner.version !== 22)) {
      throw new Error('Invalid preprocessing stage');
    }
    let data: Uint8Array = restoreFromReader(r, inner, dictBytes, depth, log);
    const out = data.slice();
    shuffleBlock(out, 0, h.total, units);
    const calc = (~crc32Update(0xffffffff, out)) >>> 0;
    if (calc !== expectedCrc) throw new Error('Preprocessing CRC mismatch');
    if (changed > 0) log?.(`Lossy seed: ${changed} changed bytes`);
    return out;
  }

  // Chain versions 15..19
  const inner = readHeader(r);
  if (inner.version !== 14) throw new Error('Invalid chain stage');
  const stage = unpackBlocks(r, inner);
  if (h.version === 16 || h.version === 17 || h.version === 18) {
    throw new Error(
      `Native stream chain (RNG v${h.version}) requires the native rnggen binary`
    );
  }
  const sr = new ByteReader(stage);
  const original = readHeader(sr);
  if (original.total !== h.total || original.name !== h.name) {
    throw new Error('Invalid chain metadata');
  }
  if (h.version === 19) {
    return restoreFromReader(sr, original, dictBytes, depth + 1, log);
  }
  if (original.version !== 14) throw new Error('Invalid chain metadata');
  return unpackBlocks(sr, original);
}

function wrapShaEnvelope(
  innerBytes: Uint8Array,
  name: string,
  innerTotal: number,
  originalTotal: number,
  originalHash: Uint8Array,
  expectedHash: Uint8Array
): Uint8Array {
  const out = new ByteWriter(innerBytes.length + name.length + 100);
  writeHeader(out, 23, name, innerTotal); // RNG\27
  out.putVarint(originalTotal);
  out.writeBytes(originalHash);
  out.writeBytes(expectedHash);
  const mc = (~crc32Update(crc32Update(0xffffffff, originalHash), expectedHash)) >>> 0;
  out.putU32LE(mc);
  out.writeBytes(innerBytes);
  return out.toUint8Array();
}

function ultimatePack(
  input: Uint8Array,
  name: string,
  level: number,
  opt: EncodeOptions,
  log?: (msg: string) => void
): Uint8Array {
  let best = packBlocks(input, name, level, 'auto', opt.exhaustive, CHUNK, false);
  log?.(`Direct AUTO: ${best.length} bytes`);
  if (!opt.exhaustive && best.length <= 128) {
    log?.('Adaptive search: compact recipe; skipping optional candidates');
    return best;
  }

  for (const c of ['lz4', 'procedural', 'hybrid', 'context'] as CodecName[]) {
    if (c === 'context' && (level < 16 || input.length > 256 * 1024)) continue;
    try {
      const first = packBlocks(input, name, level, c, opt.exhaustive, CHUNK, false);
      const second = packBlocks(first, 'stage.rngseed', level, 'auto', opt.exhaustive, CHUNK, false);
      const cand = new ByteWriter(second.length + name.length + 32);
      writeHeader(cand, 15, name, input.length); // RNG\17 chain
      cand.writeBytes(second);
      const bytes = cand.toUint8Array();
      log?.(`Chain ${c}: ${bytes.length} bytes`);
      if (bytes.length < best.length) {
        best = bytes;
        log?.('Chain accepted');
      }
    } catch (e) {
      log?.(`Chain failed (${c}): ${e instanceof Error ? e.message : String(e)}`);
    }
  }

  if (level > 0 && input.length > 65536) {
    for (const bs of [65536, 262144, 16384, 1048576]) {
      if (!opt.exhaustive && bs >= input.length) {
        log?.(`Adaptive search: redundant block size ${bs} skipped`);
        continue;
      }
      const cand = packBlocks(input, name, level, 'auto', opt.exhaustive, bs, true);
      log?.(`Shared-history seed search ${bs}: ${cand.length} bytes`);
      if (cand.length < best.length) best = cand;
    }
  }

  for (let d = 2; d < opt.depth; d++) {
    const second = packBlocks(best, 'stage.rngseed', level, 'auto', opt.exhaustive, CHUNK, false);
    const cand = new ByteWriter(second.length + name.length + 32);
    writeHeader(cand, 19, name, input.length); // RNG\23 recursive chain
    cand.writeBytes(second);
    const bytes = cand.toUint8Array();
    log?.(`Recursive stage ${d + 1}: ${bytes.length} bytes`);
    if (bytes.length >= best.length) {
      log?.('Recursive search stopped: no improvement');
      break;
    }
    best = bytes;
  }

  return best;
}

export interface EncodeResult {
  seedBytes: Uint8Array;
  printable: string;
  printableLength: number;
  usedPatternSchema: boolean;
  originalSize: number;
  seedSize: number;
  reductionPct: number;
  filename: string;
  sha256Hex: string;
}

export async function encodeData(
  input: Uint8Array,
  rawName: string,
  opt: EncodeOptions,
  log?: (msg: string) => void
): Promise<EncodeResult> {
  const name = sanitizeFilename(rawName);
  const total = input.length;
  const level = Math.max(0, Math.min(20, Math.floor(opt.level)));
  const codec = opt.codec;

  if (NATIVE_ONLY_CODECS.has(codec)) {
    throw new Error(
      `Codec "${codec}" requires native libzstd/liblzma/liblz4frame (available in the C++ CLI build). Use auto, ultimate, lz4, procedural, hybrid, context, patterns, patterns-fast, or raw in the browser.`
    );
  }

  const fastOnly = codec === 'patterns-fast';
  const forcePatterns = codec === 'patterns' || fastOnly;
  const hasDict = !!(opt.dictionaryBytes && opt.dictionaryBytes.length > 0);
  const manualPatterns =
    !forcePatterns && codec !== 'auto' && codec !== 'ultimate' && (opt.manualPatterns || hasDict);

  if (
    (forcePatterns || manualPatterns) &&
    (opt.lossUnits > 0 || opt.rngUnits > 0 || opt.minify !== 'off')
  ) {
    throw new Error(
      'Pattern mode is lossless: turn off Ultimate, minify, shuffle and lossy settings.'
    );
  }
  if ((forcePatterns || manualPatterns) && opt.memoryMiB < 128) {
    throw new Error('Pattern engine needs at least 128 MiB');
  }
  if (opt.shortLimit && opt.lossUnits > 0) {
    throw new Error('Short seed mode is lossless');
  }

  const originalHash = sha256(input);
  let envelope: Uint8Array | null = null;

  if (!forcePatterns) {
    await yieldToUI();
    let stage: Uint8Array;
    if (codec === 'ultimate') {
      stage = ultimatePack(input, name, level, opt, log);
    } else {
      stage = packBlocks(input, name, level, codec, opt.exhaustive, CHUNK, false, log);
    }

    if (opt.minify === 'reversible' && codec === 'auto' && level > 0) {
      const mini = ultimatePack(input, name, level, opt, log);
      if (mini.length < stage.length) stage = mini;
    }

    if (opt.minify === 'metadata' && opt.lossUnits > 0) {
      const stripped = stripPngMetadata(input, budgetBytes(total, opt.lossUnits));
      if (stripped.removed > 0) {
        const inner =
          codec === 'ultimate'
            ? ultimatePack(stripped.data, name, level, opt, log)
            : packBlocks(stripped.data, name, level, codec, opt.exhaustive, CHUNK, false);
        const w = new ByteWriter(inner.length + name.length + 32);
        writeHeader(w, 21, name, stripped.data.length); // RNG\25
        w.putVarint(stripped.removed);
        w.writeBytes(inner);
        const cand = w.toUint8Array();
        log?.(`PNG metadata candidate: ${cand.length} bytes; removed: ${stripped.removed} bytes`);
        if (cand.length < stage.length) {
          stage = cand;
          log?.('Metadata candidate accepted');
        }
      } else {
        log?.('No supported metadata removal within budget');
      }
      if (opt.rngUnits > 0) log?.('Metadata mode skips raw shuffling and quantization');
    } else if (opt.rngUnits > 0 || opt.lossUnits > 0) {
      const transformed = input.slice();
      const limit = budgetBytes(total, opt.lossUnits);
      let changed = 0;
      for (let j = 0; j < total && changed < limit; j++) {
        if (j < 4096 || total - j <= 4096) continue;
        const q = transformed[j] & 0xf0;
        if (q !== transformed[j]) {
          transformed[j] = q;
          changed++;
        }
      }
      const c = (~crc32Update(0xffffffff, transformed)) >>> 0;
      shuffleBlock(transformed, 0, total, opt.rngUnits);
      const inner =
        codec === 'ultimate'
          ? ultimatePack(transformed, name, level, opt, log)
          : packBlocks(transformed, name, level, codec, opt.exhaustive, CHUNK, false);
      const w = new ByteWriter(inner.length + name.length + 32);
      writeHeader(w, 20, name, total); // RNG\24
      w.putVarint(opt.rngUnits);
      w.putVarint(changed);
      w.putU32LE(c);
      w.writeBytes(inner);
      const cand = w.toUint8Array();
      log?.(`Preprocessing candidate: ${cand.length} bytes; changed bytes: ${changed} / ${limit}`);
      if (cand.length < stage.length) {
        stage = cand;
        log?.('Preprocessing accepted');
      } else {
        log?.('Preprocessing rejected: no size improvement');
      }
    }

    // Verify inner stage & wrap in RNG v23 SHA-256 envelope
    const sr = new ByteReader(stage);
    const sh = readHeader(sr);
    const restored = restoreFromReader(sr, sh, opt.dictionaryBytes, 0);
    const expectedHash = sha256(restored);
    if (!opt.lossUnits && (!bytesEqual(expectedHash, originalHash) || sh.total !== total)) {
      throw new Error('Lossless SHA-256 mismatch');
    }
    envelope = wrapShaEnvelope(stage, sh.name, sh.total, total, originalHash, expectedHash);
  }

  // Pattern engine candidate
  let patternWinner: Uint8Array | null = null;
  const tryPatterns =
    forcePatterns ||
    manualPatterns ||
    (opt.patternSearch &&
      (codec === 'auto' || codec === 'ultimate') &&
      opt.rngUnits === 0 &&
      opt.lossUnits === 0 &&
      opt.minify !== 'metadata' &&
      (level >= 6 || (level > 0 && (hasDict || !!opt.shortLimit))));

  if (tryPatterns) {
    await yieldToUI();
    const fast = fastOnly || manualPatterns;
    if (fast) {
      log?.('Fast pattern path: one recipe pass, no transform or seeded brute-force search');
    }
    const runPat = (dictPool: Uint8Array, preferEqual = false) => {
      const res = packPatternSeed(input, name, level, dictPool, opt.memoryMiB, fast, log);
      let candidate = res.seed;
      // Drop unused dictionary digest if fast pass did not reference the dictionary
      if (fast && dictPool.length > 0 && !res.usedDict) {
        const cr = new ByteReader(candidate);
        const ch = readHeader(cr);
        const fl = cr.getByte();
        if (fl === 1) {
          cr.readBytes(32); // drop digest
          const rest = cr.readBytes(cr.remaining);
          const ind = new ByteWriter(rest.length + ch.name.length + 32);
          writeHeader(ind, 24, ch.name, ch.total);
          ind.putByte(0);
          ind.writeBytes(rest);
          candidate = ind.toUint8Array();
          log?.('No dictionary references; emitted self-contained seed');
        }
      }
      log?.(
        `${dictPool.length ? 'Shared pattern' : 'Self-contained pattern'} candidate: ${candidate.length} bytes`
      );
      if (
        (patternWinner &&
          (candidate.length > patternWinner.length ||
            (candidate.length === patternWinner.length && !preferEqual))) ||
        (!forcePatterns && !patternWinner && envelope && candidate.length >= envelope.length)
      ) {
        return res.usedDict;
      }
      const tr = new ByteReader(candidate);
      const th = readHeader(tr);
      const check = restoreFromReader(tr, th, opt.dictionaryBytes, 0);
      if (check.length !== total || !bytesEqual(sha256(check), originalHash)) {
        throw new Error('Pattern verification failed');
      }
      patternWinner = candidate;
      return res.usedDict;
    };

    if (fast && hasDict && opt.dictionaryBytes) {
      const info = loadDictionary(opt.dictionaryBytes);
      const used = runPat(info.pool);
      if (info.structured && used) {
        log?.('Checking independent fast seed: shared lookup must save complete seed bytes');
        runPat(new Uint8Array(0), true);
      }
    } else {
      runPat(new Uint8Array(0));
      if (hasDict && opt.dictionaryBytes) {
        const info = loadDictionary(opt.dictionaryBytes);
        if (info.pool.length > 0) runPat(info.pool);
      }
    }
  }

  const finalBytes = patternWinner ?? envelope!;
  const usedPatternSchema = patternWinner !== null;
  const printableLength = 3 + Math.floor((finalBytes.length * 4 + 2) / 3);
  log?.(
    `Selected ${usedPatternSchema ? 'pattern schema' : 'legacy SHA envelope'}; printable seed: ${printableLength} characters`
  );
  if (opt.shortLimit && printableLength > opt.shortLimit) {
    throw new Error(
      `Shortest candidate is ${printableLength} characters; requested limit is ${opt.shortLimit}. No output created.`
    );
  }
  const printable =
    !opt.shortLimit || opt.printSeed
      ? encodePrintableSeed(finalBytes, usedPatternSchema ? 'RO.' : 'RN.')
      : '';
  const reductionPct = total > 0 ? 100 * (1 - finalBytes.length / total) : 0;
  log?.(`${total} original bytes; ${finalBytes.length} binary seed bytes`);
  if (total > 0) {
    log?.(`Size reduction: ${reductionPct.toFixed(2)}%`);
  }

  return {
    seedBytes: finalBytes,
    printable,
    printableLength,
    usedPatternSchema,
    originalSize: total,
    seedSize: finalBytes.length,
    reductionPct,
    filename: name,
    sha256Hex: hexHash(originalHash),
  };
}

export function parseSeedInput(input: Uint8Array | string): Uint8Array {
  if (typeof input === 'string') {
    if (!isPrintableSeedString(input)) {
      throw new Error('Input is not a valid printable seed (expected R1.–RP. prefix)');
    }
    return decodePrintableSeed(input);
  }
  return input;
}

export function inspectSeedBytes(seedBytes: Uint8Array): string[] {
  const r = new ByteReader(seedBytes);
  const h = readHeader(r);
  const lines: string[] = [
    `Format: RNG v${h.version}`,
    `Filename: ${h.name}`,
    `Stored output bytes: ${h.total}`,
  ];
  let cur = h;
  if (cur.version === 23) {
    const origSize = r.getVarintNum();
    const origHash = r.readBytes(32);
    const expHash = r.readBytes(32);
    r.getU32LE();
    lines.push(`Original bytes: ${origSize}`);
    lines.push(`Original SHA-256: ${hexHash(origHash)}`);
    lines.push(`Expected SHA-256: ${hexHash(expHash)}`);
    cur = readHeader(r);
    lines.push(`Inner format: RNG v${cur.version}`);
  }
  if (cur.version === 24 || cur.version === 25) {
    const flags = r.getByte();
    if (flags < 0 || flags > 1) throw new Error('Invalid pattern flags');
    lines.push('Pattern schema: lossless SHA-256');
    if (flags === 1) {
      const d = r.readBytes(32);
      lines.push(`Shared dictionary SHA-256: ${hexHash(d)}`);
    } else {
      lines.push('Self-contained dictionary');
    }
  }
  if (cur.version === 21) {
    const removed = r.getVarintNum();
    lines.push(`Removed metadata bytes: ${removed}`);
    lines.push(`Reconstructed bytes: ${cur.total}`);
  }
  if (cur.version === 20) {
    const units = r.getVarintNum();
    const changed = r.getVarintNum();
    lines.push(`Shuffle budget units (0.0001%): ${units}`);
    lines.push(`Changed bytes: ${changed}`);
  }
  return lines;
}

export function verifySeedBytes(
  seedBytes: Uint8Array,
  dictBytes?: Uint8Array | null,
  log?: (msg: string) => void
): { message: string; filename: string; bytes: number } {
  const r = new ByteReader(seedBytes);
  const h = readHeader(r);
  const data = restoreFromReader(r, h, dictBytes, 0, log);
  const strong = h.version === 23 || h.version === 24 || h.version === 25;
  return {
    message: strong
      ? 'Seed verified (SHA-256 and inner integrity)'
      : 'Seed verified (legacy integrity)',
    filename: h.name,
    bytes: data.length,
  };
}

export function restoreSeedBytes(
  seedBytes: Uint8Array,
  dictBytes?: Uint8Array | null,
  log?: (msg: string) => void
): { data: Uint8Array; filename: string } {
  const r = new ByteReader(seedBytes);
  const h = readHeader(r);
  const data = restoreFromReader(r, h, dictBytes, 0, log);
  return { data, filename: h.name };
}

// ===== AIO Multi-file Corpus Optimizer =====

interface FileStats {
  entropy: number;
  repeat: number;
  zero: number;
  group: string;
}

function sampleStats(data: Uint8Array): FileStats {
  const total = data.length;
  const counts = new Float64Array(256);
  const seenWords = new Set<string>();
  let n = 0;
  let words = 0;
  let repeats = 0;
  const span = Math.min(32768, total);
  for (let k = 0; k < 4 && span > 0; k++) {
    const offset = Math.floor(((total - span) / 3) * k);
    if (k > 0 && offset === 0) break;
    const end = offset + span;
    for (let i = offset; i < end; i++) {
      counts[data[i]]++;
      n++;
    }
    for (let j = offset; j + 8 <= end; j += 8) {
      const key = `${data[j]},${data[j + 1]},${data[j + 2]},${data[j + 3]},${data[j + 4]},${data[j + 5]},${data[j + 6]},${data[j + 7]}`;
      words++;
      if (seenWords.has(key)) repeats++;
      else seenWords.add(key);
    }
  }
  let entropy = 0;
  if (n > 0) {
    for (let i = 0; i < 256; i++) {
      if (counts[i] > 0) {
        const p = counts[i] / n;
        entropy -= p * Math.log2(p);
      }
    }
  }
  const zero = n > 0 ? counts[0] / n : 0;
  const repeat = words > 0 ? repeats / words : 0;
  const group =
    total === 0
      ? 'empty'
      : repeat > 0.35 || zero > 0.35
      ? 'repeating'
      : entropy > 7.65
      ? 'high-entropy'
      : entropy < 5.5
      ? 'structured'
      : 'mixed';
  return { entropy, repeat, zero, group };
}

export interface AioResult {
  zipBytes: Uint8Array;
  sharedDictBytes: Uint8Array;
  sharedDictUsed: boolean;
  originalBytes: number;
  independentBytes: number;
  finalBytes: number;
  patterns: number;
  sharedSeeds: number;
}

export async function runAioOptimizer(
  files: DictSourceFile[],
  opt: { level: number; dictLimitKiB: number; memoryMiB: number; exhaustive: boolean },
  log: (msg: string) => void,
  shouldCancel: () => boolean
): Promise<AioResult> {
  if (!files.length) throw new Error('Select at least one source file for AIO');
  const limitBytes = Math.min(DICT_MAX, opt.dictLimitKiB * 1024);
  const usedNames = new Set<string>();
  const seedNames = files.map((f) => {
    const base = sanitizeFilename(f.name);
    for (let j = 1; ; j++) {
      const candidate = `${base}${j === 1 ? '' : ` (${j})`}.rngseed`;
      if (!usedNames.has(candidate.toLowerCase())) {
        usedNames.add(candidate.toLowerCase());
        return candidate;
      }
    }
  });

  log(
    `AIO lossless optimizer: ${files.length} files; level ${opt.level}; dictionary cap ${opt.dictLimitKiB} KiB`
  );
  log(
    opt.exhaustive
      ? 'AIO exhaustive search: full codec and dictionary trials'
      : 'AIO fast search: bounded codec trials and adaptive shared dictionary profiles'
  );

  const emptyTable = { pool: new Uint8Array(0), lengths: [] as number[] };
  const emptyBlob = serializeSmartDictionary(emptyTable);

  const baseSeeds: Uint8Array[] = [];
  const baseChoices: string[] = [];
  let originalBytes = 0;
  let baselineBytes = emptyBlob.length;

  for (let i = 0; i < files.length; i++) {
    if (shouldCancel()) throw new Error('Cancelled');
    const f = files[i];
    const stats = sampleStats(f.data);
    originalBytes += f.data.length;
    log(
      `Progress AIO independent ${i + 1}/${files.length}: ${stats.group} entropy=${stats.entropy.toFixed(2)} repeated=${stats.repeat.toFixed(2)}`
    );
    const codecs: CodecName[] = opt.exhaustive
      ? ['raw', 'patterns-fast', 'patterns', 'lz4', 'hybrid', 'procedural', 'context']
      : ['patterns-fast', 'lz4', 'raw'];
    let bestSeed: Uint8Array | null = null;
    let bestChoice = 'raw';
    for (const c of codecs) {
      if (c === 'context' && (opt.level < 16 || f.data.length > 128 * 1024)) continue;
      try {
        const res = await encodeData(
          f.data,
          f.name,
          {
            level: c === 'raw' ? 0 : opt.level,
            codec: c,
            exhaustive: opt.exhaustive,
            patternSearch: c === 'patterns' || c === 'patterns-fast',
            manualPatterns: false,
            depth: 2,
            minify: 'off',
            rngUnits: 0,
            lossUnits: 0,
            threads: 1,
            memoryMiB: Math.max(256, opt.memoryMiB),
          }
        );
        if (!bestSeed || res.seedBytes.length < bestSeed.length) {
          bestSeed = res.seedBytes;
          bestChoice = `${c}@${c === 'raw' ? 0 : opt.level}`;
        }
      } catch {
        // skip unavailable candidate
      }
      await yieldToUI();
    }
    if (!bestSeed) throw new Error(`No AIO seed for ${f.name}`);
    baseSeeds.push(bestSeed);
    baseChoices.push(bestChoice);
    baselineBytes += bestSeed.length;
    log(`AIO independent winner (${f.name}): ${bestChoice} = ${bestSeed.length} bytes`);
  }

  log(`AIO independent package: ${baselineBytes} bytes (including empty dictionary)`);

  let bestDict = emptyBlob;
  let bestSeeds = baseSeeds.slice();
  let bestTotal = baselineBytes;
  let bestPatterns = 0;
  let bestShared = 0;

  const shouldTrain =
    opt.exhaustive || baseSeeds.some((s) => s.length > 128);
  if (shouldTrain) {
    const trained = await buildSmartDictionaryBytes(
      files,
      limitBytes,
      log,
      shouldCancel
    );
    if (trained.info.lengths.length > 0) {
      const trialSeeds: Uint8Array[] = [];
      let sum = trained.bytes.length;
      let sharedCount = 0;
      for (let i = 0; i < files.length; i++) {
        if (shouldCancel()) throw new Error('Cancelled');
        const f = files[i];
        const res = await encodeData(f.data, f.name, {
          level: opt.level,
          codec: 'patterns-fast',
          exhaustive: false,
          patternSearch: true,
          manualPatterns: false,
          depth: 2,
          minify: 'off',
          rngUnits: 0,
          lossUnits: 0,
          threads: 1,
          memoryMiB: Math.max(256, opt.memoryMiB),
          dictionaryBytes: trained.bytes,
        });
        if (res.seedBytes.length < baseSeeds[i].length) {
          trialSeeds.push(res.seedBytes);
          sum += res.seedBytes.length;
          sharedCount++;
        } else {
          trialSeeds.push(baseSeeds[i]);
          sum += baseSeeds[i].length;
        }
      }
      log(`AIO dictionary profile total: ${sum} bytes (${sharedCount} shared seeds)`);
      if (sum < bestTotal) {
        bestDict = trained.bytes;
        bestSeeds = trialSeeds;
        bestTotal = sum;
        bestPatterns = trained.info.lengths.length;
        bestShared = sharedCount;
      }
    }
  } else {
    log('AIO fast dictionary skipped: all independent seeds are already compact.');
  }

  // Final lossless round-trip verification of every output seed
  const zipEntries: Record<string, Uint8Array> = {
    'shared.rngdict': bestDict,
  };
  for (let i = 0; i < files.length; i++) {
    log(`Progress AIO verifying ${i + 1}/${files.length}`);
    const restored = restoreSeedBytes(bestSeeds[i], bestDict);
    if (
      restored.data.length !== files[i].data.length ||
      !bytesEqual(sha256(restored.data), sha256(files[i].data))
    ) {
      throw new Error(`AIO verification failed for ${files[i].name}`);
    }
    zipEntries[seedNames[i]] = bestSeeds[i];
    log(
      `AIO final seed ${seedNames[i]}: ${bestSeeds[i].length} bytes (${
        bestSeeds[i].length === baseSeeds[i].length ? baseChoices[i] : 'shared pattern'
      })`
    );
  }

  const zipBytes = zipSync(zipEntries, { level: 0 });
  log('Progress AIO complete');
  if (!bestShared) {
    log(
      `AIO dictionary not needed: no shared package beat independent seeds. Empty dictionary is ${emptyBlob.length} bytes.`
    );
  }
  log(`AIO selected: ${bestPatterns} patterns, ${bestShared} dictionary-dependent seeds`);
  log(
    `AIO original ${originalBytes} bytes; independent ${baselineBytes} bytes; selected ${bestTotal} bytes; savings ${
      baselineBytes - bestTotal
    } bytes`
  );

  return {
    zipBytes,
    sharedDictBytes: bestDict,
    sharedDictUsed: bestShared > 0,
    originalBytes,
    independentBytes: baselineBytes,
    finalBytes: bestTotal,
    patterns: bestPatterns,
    sharedSeeds: bestShared,
  };
}
