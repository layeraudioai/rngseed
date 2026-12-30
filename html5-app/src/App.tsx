import React, { useEffect, useRef, useState } from 'react';
import {
  formatPercentUnits,
  isPrintableSeedString,
  yieldToUI,
} from './engine/codec-util';
import {
  type CodecName,
  type EncodeOptions,
  type MinifyMode,
  encodeData,
  inspectSeedBytes,
  parseSeedInput,
  restoreSeedBytes,
  runAioOptimizer,
  verifySeedBytes,
} from './engine/engine';
import {
  buildRawDictionaryBytes,
  buildSmartDictionaryBytes,
  loadDictionary,
} from './engine/patterns';
import { RNGSEED_VERSION } from './engine/version';

const CODECS: CodecName[] = [
  'auto',
  'ultimate',
  'native-lz4',
  'native-zstd',
  'native-xz',
  'lz4',
  'zstd',
  'lzma2',
  'raw',
  'procedural',
  'hybrid',
  'context',
  'patterns',
  'patterns-fast',
];

const DICT_SIZES_KIB = [
  16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768,
];

interface ProfileSettings {
  level: number;
  codec: CodecName;
  depth: number;
  minify: MinifyMode;
  threads: number;
  memory: number;
  exhaustive: boolean;
  patterns: boolean;
  manualPatterns: boolean;
  dictSizeIndex: number;
  dictRaw: boolean;
  rngUnits: number;
  lossUnits: number;
}

const DEFAULT_PROFILE: ProfileSettings = {
  level: 12,
  codec: 'auto',
  depth: 2,
  minify: 'off',
  threads: 8,
  memory: 1024,
  exhaustive: false,
  patterns: true,
  manualPatterns: false,
  dictSizeIndex: 6, // 1024 KiB
  dictRaw: false,
  rngUnits: 0,
  lossUnits: 0,
};

function profileKey(slot: number): string {
  return `rngseed_profile_${slot}`;
}

function loadSavedProfile(slot: number): ProfileSettings {
  if (slot === 99) return { ...DEFAULT_PROFILE };
  try {
    const raw = localStorage.getItem(profileKey(slot));
    if (!raw) return { ...DEFAULT_PROFILE };
    const parsed = JSON.parse(raw) as Partial<ProfileSettings>;
    return {
      level: Math.max(0, Math.min(20, Number(parsed.level ?? DEFAULT_PROFILE.level))),
      codec: CODECS.includes(parsed.codec as CodecName)
        ? (parsed.codec as CodecName)
        : DEFAULT_PROFILE.codec,
      depth: Math.max(2, Math.min(8, Number(parsed.depth ?? DEFAULT_PROFILE.depth))),
      minify:
        parsed.minify === 'reversible' || parsed.minify === 'metadata'
          ? parsed.minify
          : 'off',
      threads: Math.max(1, Math.min(256, Number(parsed.threads ?? DEFAULT_PROFILE.threads))),
      memory: Math.max(1, Math.min(1048576, Number(parsed.memory ?? DEFAULT_PROFILE.memory))),
      exhaustive: Boolean(parsed.exhaustive ?? DEFAULT_PROFILE.exhaustive),
      patterns: Boolean(parsed.patterns ?? DEFAULT_PROFILE.patterns),
      manualPatterns: Boolean(parsed.manualPatterns ?? DEFAULT_PROFILE.manualPatterns),
      dictSizeIndex: Math.max(
        0,
        Math.min(DICT_SIZES_KIB.length - 1, Number(parsed.dictSizeIndex ?? DEFAULT_PROFILE.dictSizeIndex))
      ),
      dictRaw: Boolean(parsed.dictRaw ?? DEFAULT_PROFILE.dictRaw),
      rngUnits: Math.max(0, Math.min(1000, Number(parsed.rngUnits ?? 0))),
      lossUnits: Math.max(0, Math.min(100000, Number(parsed.lossUnits ?? 0))),
    };
  } catch {
    return { ...DEFAULT_PROFILE };
  }
}

function saveProfileSlot(slot: number, s: ProfileSettings): void {
  try {
    localStorage.setItem(profileKey(slot), JSON.stringify(s));
  } catch {
    // ignore storage errors
  }
}

function downloadBlob(bytes: Uint8Array, filename: string): void {
  const blob = new Blob([bytes as BlobPart], { type: 'application/octet-stream' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

async function readFileBytes(file: File): Promise<Uint8Array> {
  const buf = await file.arrayBuffer();
  return new Uint8Array(buf);
}

function chooseSeedName(filename: string, reserved: Set<string>): string {
  for (let i = 1; ; i++) {
    const cand = `${filename}${i === 1 ? '' : ` (${i})`}.rngseed`;
    if (!reserved.has(cand.toLowerCase())) {
      reserved.add(cand.toLowerCase());
      return cand;
    }
  }
}

interface ConfirmDialogState {
  title: string;
  message: string;
  confirmLabel: string;
  altLabel?: string;
  resolve: (choice: 'yes' | 'alt' | 'cancel') => void;
}

export default function App() {
  const initial = loadSavedProfile(0);
  const [inputText, setInputText] = useState('');
  const [outputText, setOutputText] = useState('');
  const [selectedFile, setSelectedFile] = useState<File | null>(null);
  const [droppedFiles, setDroppedFiles] = useState<File[]>([]);

  const [level, setLevel] = useState(initial.level);
  const [codec, setCodec] = useState<CodecName>(initial.codec);
  const [depth, setDepth] = useState(initial.depth);
  const [minify, setMinify] = useState<MinifyMode>(initial.minify);
  const [threads, setThreads] = useState(String(initial.threads));
  const [memory, setMemory] = useState(String(initial.memory));
  const [exhaustive, setExhaustive] = useState(initial.exhaustive);
  const [patterns, setPatterns] = useState(initial.patterns);
  const [manualPatterns, setManualPatterns] = useState(initial.manualPatterns);
  const [shortLimit, setShortLimit] = useState('128');
  const [dictSizeIndex, setDictSizeIndex] = useState(initial.dictSizeIndex);
  const [dictRaw, setDictRaw] = useState(initial.dictRaw);
  const [rngUnits, setRngUnits] = useState(initial.rngUnits);
  const [lossUnits, setLossUnits] = useState(initial.lossUnits);
  const [profileSlot, setProfileSlot] = useState(1);

  const [dictName, setDictName] = useState('');
  const [dictBytes, setDictBytes] = useState<Uint8Array | null>(null);

  const [status, setStatus] = useState('Ready — drop a file here.');
  const [progress, setProgress] = useState('Progress: waiting');
  const [consoleLog, setConsoleLog] = useState('');
  const [running, setRunning] = useState(false);
  const [dragOver, setDragOver] = useState(false);
  const [confirmDialog, setConfirmDialog] = useState<ConfirmDialogState | null>(null);

  const cancelRef = useRef(false);
  const consoleRef = useRef<HTMLDivElement | null>(null);
  const inputFileRef = useRef<HTMLInputElement | null>(null);
  const dictFileRef = useRef<HTMLInputElement | null>(null);
  const multiFileRef = useRef<HTMLInputElement | null>(null);
  const multiCallbackRef = useRef<((files: File[]) => void) | null>(null);

  useEffect(() => {
    if (consoleRef.current) {
      consoleRef.current.scrollTop = consoleRef.current.scrollHeight;
    }
  }, [consoleLog]);

  const appendLog = (line: string) => {
    setConsoleLog((prev) => {
      const next = prev.length > 400000 ? '[Older console output cleared]\n' : prev;
      return `${next}${line}\n`;
    });
    if (line.includes('Progress ')) {
      const idx = line.lastIndexOf('Progress ');
      setProgress(line.slice(idx));
    }
  };

  const askConfirm = (
    title: string,
    message: string,
    confirmLabel = 'Yes',
    altLabel?: string
  ): Promise<'yes' | 'alt' | 'cancel'> => {
    return new Promise((resolve) => {
      setConfirmDialog({ title, message, confirmLabel, altLabel, resolve });
    });
  };

  const currentProfile = (): ProfileSettings => ({
    level,
    codec,
    depth,
    minify,
    threads: Math.max(1, Math.min(256, parseInt(threads, 10) || 8)),
    memory: Math.max(1, Math.min(1048576, parseInt(memory, 10) || 1024)),
    exhaustive,
    patterns,
    manualPatterns,
    dictSizeIndex,
    dictRaw,
    rngUnits,
    lossUnits,
  });

  const applyProfile = (s: ProfileSettings) => {
    setLevel(s.level);
    setCodec(s.codec);
    setDepth(s.depth);
    setMinify(s.minify);
    setThreads(String(s.threads));
    setMemory(String(s.memory));
    setExhaustive(s.exhaustive);
    setPatterns(s.patterns);
    setManualPatterns(s.manualPatterns);
    setDictSizeIndex(s.dictSizeIndex);
    setDictRaw(s.dictRaw);
    setRngUnits(s.rngUnits);
    setLossUnits(s.lossUnits);
  };

  const buildEncodeOptions = (
    mode: 'encode' | 'short' | 'print-short',
    overrideDict?: Uint8Array | null
  ): EncodeOptions => {
    const isShort = mode === 'short' || mode === 'print-short';
    const parsedShort = parseInt(shortLimit, 10);
    if (isShort && (Number.isNaN(parsedShort) || parsedShort < 16 || parsedShort > 30000)) {
      throw new Error('Short seed limit must be 16..30000');
    }
    return {
      level,
      codec,
      exhaustive,
      patternSearch: patterns,
      manualPatterns,
      depth,
      minify,
      rngUnits,
      lossUnits,
      threads: Math.max(1, Math.min(256, parseInt(threads, 10) || 8)),
      memoryMiB: Math.max(1, Math.min(1048576, parseInt(memory, 10) || 1024)),
      shortLimit: isShort ? parsedShort : undefined,
      printSeed: mode === 'print-short',
      dictionaryBytes: overrideDict !== undefined ? overrideDict : dictBytes,
    };
  };

  const approveEncoding = async (
    mode: 'encode' | 'short' | 'print-short'
  ): Promise<boolean> => {
    const manual =
      codec !== 'auto' &&
      codec !== 'ultimate' &&
      codec !== 'patterns' &&
      codec !== 'patterns-fast' &&
      !codec.startsWith('native-');
    const direct =
      codec === 'patterns' ||
      codec === 'patterns-fast' ||
      (manual && (!!dictBytes || manualPatterns));
    if (direct && (minify !== 'off' || rngUnits > 0 || lossUnits > 0)) {
      setStatus('Pattern mode is lossless: turn off minify, shuffle and lossy settings.');
      return false;
    }
    if ((mode === 'short' || mode === 'print-short') && lossUnits > 0) {
      setStatus('Short seeds require lossless mode.');
      return false;
    }
    if (lossUnits > 0) {
      const choice = await askConfirm(
        'Lossy compression',
        'Lossy output may be unusable. Original inputs are preserved. Continue?',
        'Continue'
      );
      return choice === 'yes';
    }
    return true;
  };

  const pickMultipleFiles = (
    accept = '*/*'
  ): Promise<File[]> => {
    return new Promise((resolve) => {
      multiCallbackRef.current = resolve;
      if (multiFileRef.current) {
        multiFileRef.current.accept = accept;
        multiFileRef.current.value = '';
        multiFileRef.current.click();
      } else {
        resolve([]);
      }
    });
  };

  const selectSourceFiles = async (title: string): Promise<File[]> => {
    if (droppedFiles.length > 0) {
      const choice = await askConfirm(
        title,
        `Use the ${droppedFiles.length} files dropped into the window?\nYes: use these files. Choose other: pick new files.`,
        'Use dropped files',
        'Choose other'
      );
      if (choice === 'cancel') return [];
      if (choice === 'yes') return droppedFiles;
      setDroppedFiles([]);
    }
    return pickMultipleFiles();
  };

  const runOperation = async (
    title: string,
    fn: () => Promise<void>
  ): Promise<void> => {
    if (running) return;
    cancelRef.current = false;
    setRunning(true);
    saveProfileSlot(0, currentProfile());
    setProgress('Progress: waiting');
    setStatus('Running — see live console.');
    appendLog(`\n--- ${title} ---`);
    const started = performance.now();
    try {
      await yieldToUI();
      await fn();
      const elapsed = ((performance.now() - started) / 1000).toFixed(3);
      appendLog(`Elapsed: ${elapsed} seconds`);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      if (msg === 'Cancelled' || cancelRef.current) {
        appendLog('Operation cancelled.');
        setStatus('Operation cancelled.');
      } else {
        appendLog(`Error: ${msg}`);
        setStatus('Operation failed. Check console output.');
      }
      const elapsed = ((performance.now() - started) / 1000).toFixed(3);
      appendLog(`Elapsed: ${elapsed} seconds`);
    } finally {
      setRunning(false);
    }
  };

  const handleSingleAction = async (
    action: 'encode' | 'restore' | 'verify' | 'inspect' | 'short' | 'print-short'
  ) => {
    if (running) return;
    const isEncode = action === 'encode' || action === 'short' || action === 'print-short';
    if (!selectedFile && !inputText.trim()) {
      setStatus('Select an input file or paste a printable seed.');
      return;
    }
    if (isEncode && !(await approveEncoding(action))) return;

    await runOperation(`New operation (${action})`, async () => {
      if (isEncode) {
        if (!selectedFile) {
          throw new Error('Encoding requires selecting or dropping an input file.');
        }
        const raw = await readFileBytes(selectedFile);
        const opt = buildEncodeOptions(action);
        const res = await encodeData(raw, selectedFile.name, opt, appendLog);
        if (cancelRef.current) throw new Error('Cancelled');
        const outName = outputText.trim() || `${selectedFile.name}.rngseed`;
        if (action === 'short') {
          appendLog(res.printable);
          setStatus(`Short seed ready (${res.printableLength} characters).`);
        } else {
          downloadBlob(res.seedBytes, outName);
          if (action === 'print-short') appendLog(res.printable);
          setStatus(
            `Operation completed successfully (${res.seedSize} bytes, ${res.reductionPct.toFixed(1)}% reduction).`
          );
        }
      } else {
        let seedBytes: Uint8Array;
        if (selectedFile && selectedFile.name === inputText.trim()) {
          seedBytes = await readFileBytes(selectedFile);
        } else if (isPrintableSeedString(inputText)) {
          seedBytes = parseSeedInput(inputText);
        } else if (selectedFile) {
          seedBytes = await readFileBytes(selectedFile);
        } else {
          seedBytes = parseSeedInput(inputText);
        }

        if (action === 'inspect') {
          const lines = inspectSeedBytes(seedBytes);
          for (const l of lines) appendLog(l);
          setStatus('Seed inspected.');
        } else if (action === 'verify') {
          const v = verifySeedBytes(seedBytes, dictBytes, appendLog);
          appendLog(v.message);
          appendLog(`Verified output: ${v.filename} (${v.bytes} bytes)`);
          setStatus(v.message);
        } else {
          const r = restoreSeedBytes(seedBytes, dictBytes, appendLog);
          const outName = outputText.trim() || r.filename;
          downloadBlob(r.data, outName);
          appendLog(`Restored ${outName} (${r.data.length} bytes)`);
          setStatus(`Restored ${outName} (${r.data.length} bytes).`);
        }
      }
    });
  };

  const handleBatch = async (
    mode: 'encode' | 'short' | 'restore' | 'verify'
  ) => {
    if (running) return;
    const isEncode = mode === 'encode' || mode === 'short';
    const files = await selectSourceFiles(
      mode === 'short'
        ? 'Batch short seeds: select source files'
        : mode === 'encode'
        ? 'Batch encode: select source files'
        : mode === 'restore'
        ? 'Batch restore: select seeds'
        : 'Batch verify: select seeds'
    );
    if (!files.length) return;
    if (isEncode && !(await approveEncoding(mode === 'short' ? 'print-short' : 'encode'))) {
      return;
    }

    await runOperation(`Batch ${mode} (${files.length} files)`, async () => {
      let ok = 0;
      let fail = 0;
      let cancelled = 0;
      const reserved = new Set<string>();
      for (let i = 0; i < files.length; i++) {
        if (cancelRef.current) {
          cancelled = files.length - i;
          break;
        }
        const f = files[i];
        appendLog(`\n--- Batch ${i + 1}/${files.length}: ${f.name} ---`);
        setStatus(`Batch ${i + 1}/${files.length}: ${f.name}`);
        try {
          const raw = await readFileBytes(f);
          if (isEncode) {
            const opt = buildEncodeOptions(mode === 'short' ? 'print-short' : 'encode');
            const res = await encodeData(raw, f.name, opt, appendLog);
            const dest = chooseSeedName(f.name, reserved);
            downloadBlob(res.seedBytes, dest);
            if (mode === 'short') appendLog(res.printable);
          } else if (mode === 'verify') {
            const v = verifySeedBytes(raw, dictBytes, appendLog);
            appendLog(`${v.message} (${v.filename}, ${v.bytes} bytes)`);
          } else {
            const r = restoreSeedBytes(raw, dictBytes, appendLog);
            downloadBlob(r.data, r.filename);
            appendLog(`Restored ${r.filename} (${r.data.length} bytes)`);
          }
          ok++;
        } catch (err) {
          fail++;
          appendLog(`Error: ${err instanceof Error ? err.message : String(err)}`);
        }
        await yieldToUI();
      }
      const notStarted = files.length - ok - fail - cancelled;
      const summary = `Batch: ${ok} succeeded, ${fail} failed, ${cancelled} cancelled, ${notStarted} not started.`;
      appendLog(`\n${summary}`);
      setStatus(summary);
      setProgress('Progress: batch finished');
    });
  };

  const handleBuildDictionary = async () => {
    if (running) return;
    const files = await selectSourceFiles('Build one dictionary: select source files');
    if (!files.length) return;
    const kib = DICT_SIZES_KIB[dictSizeIndex] ?? 1024;
    await runOperation(`Build dictionary (${files.length} source files)`, async () => {
      const sources = await Promise.all(
        files.map(async (f) => ({ name: f.name, data: await readFileBytes(f) }))
      );
      const result = dictRaw
        ? await buildRawDictionaryBytes(
            sources,
            kib * 1024,
            appendLog,
            () => cancelRef.current
          )
        : await buildSmartDictionaryBytes(
            sources,
            kib * 1024,
            appendLog,
            () => cancelRef.current
          );
      setDictBytes(result.bytes);
      setDictName('dictionary.rngdict');
      setPatterns(true);
      downloadBlob(result.bytes, 'dictionary.rngdict');
      setStatus('Dictionary selected and downloaded. Try patterns-fast or a manual codec.');
    });
  };

  const handleInspectDictionary = async () => {
    if (running) return;
    if (!dictBytes) {
      setStatus('Select a dictionary to inspect.');
      return;
    }
    await runOperation('Inspect shared dictionary', async () => {
      const info = loadDictionary(dictBytes);
      appendLog(
        `Dictionary format: ${
          info.structured ? 'RNGDCT2 shared pattern table' : 'legacy raw corpus'
        }`
      );
      appendLog(`Stored bytes: ${info.stored}`);
      appendLog(`Expanded reference bytes: ${info.pool.length}`);
      appendLog(`Reference SHA-256: ${info.sha256Hex}`);
      if (info.structured) {
        appendLog(`Pattern entries: ${info.lengths.length}`);
        let off = 0;
        const shown = Math.min(info.lengths.length, 32);
        for (let j = 0; j < shown; j++) {
          appendLog(`Pattern ${j}: offset ${off}, ${info.lengths[j]} bytes`);
          off += info.lengths[j];
        }
        if (info.lengths.length > shown) {
          appendLog(`... ${info.lengths.length - shown} more entries`);
        }
      }
      setStatus('Dictionary inspected.');
    });
  };

  const handleAio = async () => {
    if (running) return;
    const files = await selectSourceFiles('AIO: select all source files to learn and encode');
    if (!files.length) return;
    let deep = exhaustive;
    if (deep) {
      const choice = await askConfirm(
        'AIO search mode',
        'Exhaustive is enabled and can be slow. Use the full search?\nChoose "Exhaustive" for full search or "Fast AIO" for bounded search.',
        'Exhaustive',
        'Fast AIO'
      );
      if (choice === 'cancel') return;
      deep = choice === 'yes';
    }
    const kib = DICT_SIZES_KIB[dictSizeIndex] ?? 1024;
    const mem = Math.max(256, parseInt(memory, 10) || 1024);
    await runOperation(`AIO optimize ${files.length} files`, async () => {
      const sources = await Promise.all(
        files.map(async (f) => ({ name: f.name, data: await readFileBytes(f) }))
      );
      const res = await runAioOptimizer(
        sources,
        { level, dictLimitKiB: kib, memoryMiB: mem, exhaustive: deep },
        appendLog,
        () => cancelRef.current
      );
      downloadBlob(res.zipBytes, 'RNGSeed-AIO.zip');
      if (res.sharedDictUsed) {
        setDictBytes(res.sharedDictBytes);
        setDictName('shared.rngdict');
        setPatterns(true);
        setStatus('AIO package verified. Dictionary selected; downloaded RNGSeed-AIO.zip.');
      } else {
        setDictBytes(null);
        setDictName('');
        setStatus('AIO verified. No dictionary needed; downloaded RNGSeed-AIO.zip.');
      }
    });
  };

  const handleDrop = (e: React.DragEvent) => {
    e.preventDefault();
    setDragOver(false);
    if (running) return;
    const files = Array.from(e.dataTransfer.files);
    if (files.length === 1) {
      setDroppedFiles([]);
      setSelectedFile(files[0]);
      setInputText(files[0].name);
      setStatus('File selected.');
    } else if (files.length > 1) {
      setDroppedFiles(files);
      setSelectedFile(null);
      setInputText('');
      setStatus(
        `${files.length} files selected. Choose AIO, a Batch action or Build many...`
      );
    } else {
      setStatus('Drop individual files, not folders.');
    }
  };

  const handleCopyConsole = async () => {
    try {
      await navigator.clipboard.writeText(consoleLog);
      setStatus('Console copied to clipboard.');
    } catch {
      setStatus('Could not copy console output.');
    }
  };

  return (
    <div
      className="min-h-screen flex items-center justify-center p-4"
      onDragOver={(e) => {
        e.preventDefault();
        setDragOver(true);
      }}
      onDragLeave={(e) => {
        if (e.currentTarget === e.target) setDragOver(false);
      }}
      onDrop={handleDrop}
    >
      <div
        className={`win-window w-full max-w-[610px] rounded-[2px] overflow-hidden ${
          dragOver ? 'ring-2 ring-[#0078d4]' : ''
        }`}
      >
        {/* Title bar matching Win32 caption */}
        <div className="win-titlebar px-3 py-1.5 flex items-center justify-between">
          <span className="text-[12.5px] font-semibold tracking-tight text-[#111111]">
            RNGSeed {RNGSEED_VERSION}
          </span>
          <span className="text-[11px] text-[#555555]">
            Browser Engine (RNG v14–v24 · RNGDCT2)
          </span>
        </div>

        <div className="p-[14px] space-y-2.5 text-[12px]">
          {/* Input file / seed */}
          <div>
            <div className="flex items-center justify-between mb-1">
              <label htmlFor="rng-input" className="text-[#111111]">
                Input file / seed
              </label>
              <button
                type="button"
                className="win-btn w-[85px] h-[24px]"
                disabled={running}
                onClick={handleAio}
              >
                AIO...
              </button>
            </div>
            <div className="flex gap-2">
              <input
                id="rng-input"
                type="text"
                className="win-input flex-1"
                value={inputText}
                placeholder="Drop a file, click Browse, or paste an RO./RN. seed..."
                onChange={(e) => {
                  setInputText(e.target.value);
                  if (selectedFile && e.target.value !== selectedFile.name) {
                    setSelectedFile(null);
                  }
                }}
              />
              <button
                type="button"
                className="win-btn w-[85px] h-[24px]"
                disabled={running}
                onClick={() => inputFileRef.current?.click()}
              >
                Browse
              </button>
            </div>
          </div>

          {/* Output (optional) */}
          <div>
            <label htmlFor="rng-output" className="block mb-1 text-[#111111]">
              Output filename (optional)
            </label>
            <div className="flex gap-2">
              <input
                id="rng-output"
                type="text"
                className="win-input flex-1"
                value={outputText}
                placeholder="Auto (.rngseed on encode, stored original filename on restore)"
                onChange={(e) => setOutputText(e.target.value)}
              />
            </div>
          </div>

          {/* Level / Codec / Exhaustive */}
          <div className="flex flex-wrap items-center gap-2 pt-0.5">
            <label htmlFor="rng-level" className="w-[42px]">
              Level
            </label>
            <select
              id="rng-level"
              className="win-input w-[68px]"
              value={level}
              onChange={(e) => setLevel(Number(e.target.value))}
            >
              {Array.from({ length: 21 }, (_, i) => (
                <option key={i} value={i}>
                  {i}
                </option>
              ))}
            </select>

            <label htmlFor="rng-codec" className="ml-2 w-[42px]">
              Codec
            </label>
            <select
              id="rng-codec"
              className="win-input w-[150px]"
              value={codec}
              onChange={(e) => setCodec(e.target.value as CodecName)}
            >
              {CODECS.map((c) => (
                <option key={c} value={c}>
                  {c}
                </option>
              ))}
            </select>

            <label className="ml-auto flex items-center gap-1.5 cursor-pointer select-none">
              <input
                type="checkbox"
                checked={exhaustive}
                onChange={(e) => setExhaustive(e.target.checked)}
              />
              <span>Exhaustive (slow)</span>
            </label>
          </div>

          {/* Short seed / Pattern search */}
          <div className="flex flex-wrap items-center gap-2">
            <label htmlFor="rng-short" className="w-[100px]">
              Short seed limit
            </label>
            <input
              id="rng-short"
              type="number"
              min={16}
              max={30000}
              className="win-input w-[68px]"
              value={shortLimit}
              onChange={(e) => setShortLimit(e.target.value)}
            />
            <button
              type="button"
              className="win-btn h-[24px] px-3"
              disabled={running}
              onClick={() => handleSingleAction('print-short')}
            >
              Print short seed
            </button>
            <label className="ml-auto flex items-center gap-1.5 cursor-pointer select-none">
              <input
                type="checkbox"
                checked={patterns}
                onChange={(e) => setPatterns(e.target.checked)}
              />
              <span>Pattern search</span>
            </label>
          </div>

          {/* Core actions */}
          <div className="grid grid-cols-4 gap-2 pt-0.5">
            <button
              type="button"
              className="win-btn h-[32px] font-medium"
              disabled={running}
              onClick={() => handleSingleAction('encode')}
            >
              Encode
            </button>
            <button
              type="button"
              className="win-btn h-[32px]"
              disabled={running}
              onClick={() => handleSingleAction('restore')}
            >
              Restore
            </button>
            <button
              type="button"
              className="win-btn h-[32px]"
              disabled={running}
              onClick={() => handleSingleAction('verify')}
            >
              Verify
            </button>
            <button
              type="button"
              className="win-btn h-[32px]"
              disabled={running}
              onClick={() => handleSingleAction('inspect')}
            >
              Inspect
            </button>
          </div>

          {/* Batch actions */}
          <div className="grid grid-cols-4 gap-2">
            <button
              type="button"
              className="win-btn h-[26px]"
              disabled={running}
              onClick={() => handleBatch('encode')}
            >
              Batch encode...
            </button>
            <button
              type="button"
              className="win-btn h-[26px]"
              disabled={running}
              onClick={() => handleBatch('short')}
            >
              Batch short...
            </button>
            <button
              type="button"
              className="win-btn h-[26px]"
              disabled={running}
              onClick={() => handleBatch('restore')}
            >
              Batch restore...
            </button>
            <button
              type="button"
              className="win-btn h-[26px]"
              disabled={running}
              onClick={() => handleBatch('verify')}
            >
              Batch verify...
            </button>
          </div>

          {/* Status line */}
          <div className="min-h-[34px] text-[12px] text-[#111111] py-1 leading-snug">
            {status}
          </div>

          {/* Threads / Memory / Cancel */}
          <div className="flex items-center gap-2">
            <label htmlFor="rng-threads">Threads</label>
            <input
              id="rng-threads"
              type="number"
              min={1}
              max={256}
              className="win-input w-[64px]"
              value={threads}
              onChange={(e) => setThreads(e.target.value)}
            />
            <label htmlFor="rng-memory" className="ml-3">
              Memory MiB
            </label>
            <input
              id="rng-memory"
              type="number"
              min={1}
              max={1048576}
              className="win-input w-[84px]"
              value={memory}
              onChange={(e) => setMemory(e.target.value)}
            />
            <button
              type="button"
              className="win-btn ml-auto w-[130px] h-[25px]"
              disabled={!running}
              onClick={() => {
                cancelRef.current = true;
              }}
            >
              Cancel
            </button>
          </div>

          {/* Progress label */}
          <div className="text-[12px] text-[#222222] pt-0.5">{progress}</div>

          {/* Console */}
          <div
            ref={consoleRef}
            className="win-console h-[210px] p-2 select-text"
            aria-label="Operation console output"
          >
            {consoleLog || ''}
          </div>

          {/* Console actions + Chain depth */}
          <div className="flex items-center gap-2">
            <button
              type="button"
              className="win-btn w-[124px] h-[26px]"
              onClick={() => setConsoleLog('')}
            >
              Clear console
            </button>
            <button
              type="button"
              className="win-btn w-[124px] h-[26px]"
              onClick={handleCopyConsole}
            >
              Copy console
            </button>
            <label htmlFor="rng-depth" className="ml-auto">
              Chain depth
            </label>
            <select
              id="rng-depth"
              className="win-input w-[68px]"
              value={depth}
              onChange={(e) => setDepth(Number(e.target.value))}
            >
              {[2, 3, 4, 5, 6, 7, 8].map((d) => (
                <option key={d} value={d}>
                  {d}
                </option>
              ))}
            </select>
          </div>

          {/* Minification mode */}
          <div>
            <select
              className="win-input w-full"
              value={minify}
              onChange={(e) => setMinify(e.target.value as MinifyMode)}
            >
              <option value="off">Minification off</option>
              <option value="reversible">Reversible minification</option>
              <option value="metadata">
                PNG text metadata removal (loss budget)
              </option>
            </select>
          </div>

          {/* RNG shuffle % */}
          <div className="flex items-center gap-3">
            <label htmlFor="rng-shuffle" className="w-[100px]">
              RNG shuffle %
            </label>
            <input
              id="rng-shuffle"
              type="range"
              min={0}
              max={1000}
              value={rngUnits}
              onChange={(e) => setRngUnits(Number(e.target.value))}
              className="flex-1"
            />
            <span className="w-[78px] text-right tabular-nums">
              {formatPercentUnits(rngUnits)}%
            </span>
          </div>

          {/* Lossy % */}
          <div className="flex items-center gap-3">
            <label htmlFor="rng-lossy" className="w-[100px]">
              Lossy % (risk)
            </label>
            <input
              id="rng-lossy"
              type="range"
              min={0}
              max={100000}
              value={lossUnits}
              onChange={(e) => setLossUnits(Number(e.target.value))}
              className="flex-1"
            />
            <span className="w-[78px] text-right tabular-nums">
              {formatPercentUnits(lossUnits)}%
            </span>
          </div>

          {/* Profiles */}
          <div className="grid grid-cols-4 gap-2">
            <select
              className="win-input"
              value={profileSlot}
              onChange={(e) => setProfileSlot(Number(e.target.value))}
            >
              <option value={1}>Profile 1</option>
              <option value={2}>Profile 2</option>
              <option value={3}>Profile 3</option>
            </select>
            <button
              type="button"
              className="win-btn h-[25px]"
              onClick={() => {
                saveProfileSlot(profileSlot, currentProfile());
                setStatus(`Saved Profile ${profileSlot}.`);
              }}
            >
              Save profile
            </button>
            <button
              type="button"
              className="win-btn h-[25px]"
              onClick={() => {
                applyProfile(loadSavedProfile(profileSlot));
                setStatus(`Loaded Profile ${profileSlot}.`);
              }}
            >
              Load profile
            </button>
            <button
              type="button"
              className="win-btn h-[25px]"
              onClick={() => {
                applyProfile(loadSavedProfile(99));
                setStatus('Settings reset to defaults.');
              }}
            >
              Reset
            </button>
          </div>

          {/* Dictionary row 1 */}
          <div className="flex flex-wrap items-center gap-2 pt-0.5">
            <label htmlFor="rng-dict-size">Dict limit (KiB)</label>
            <select
              id="rng-dict-size"
              className="win-input w-[96px]"
              value={dictSizeIndex}
              onChange={(e) => setDictSizeIndex(Number(e.target.value))}
            >
              {DICT_SIZES_KIB.map((k, idx) => (
                <option key={k} value={idx}>
                  {k}
                </option>
              ))}
            </select>
            <label className="flex items-center gap-1.5 ml-2 cursor-pointer select-none">
              <input
                type="checkbox"
                checked={dictRaw}
                onChange={(e) => setDictRaw(e.target.checked)}
              />
              <span>Legacy raw</span>
            </label>
            <label className="flex items-center gap-1.5 ml-auto cursor-pointer select-none">
              <input
                type="checkbox"
                checked={manualPatterns}
                onChange={(e) => setManualPatterns(e.target.checked)}
              />
              <span>Manual + fast patterns</span>
            </label>
          </div>

          {/* Dictionary row 2 */}
          <div className="flex items-center gap-2">
            <input
              type="text"
              className="win-input flex-1"
              value={dictName}
              readOnly
              placeholder="No shared dictionary selected"
            />
            <button
              type="button"
              className="win-btn w-[62px] h-[24px]"
              disabled={running}
              onClick={() => dictFileRef.current?.click()}
            >
              Browse
            </button>
            <button
              type="button"
              className="win-btn w-[52px] h-[24px]"
              disabled={running}
              onClick={() => {
                setDictName('');
                setDictBytes(null);
              }}
            >
              Clear
            </button>
            <button
              type="button"
              className="win-btn w-[68px] h-[24px]"
              disabled={running}
              onClick={handleInspectDictionary}
            >
              Inspect
            </button>
            <button
              type="button"
              className="win-btn w-[108px] h-[24px]"
              disabled={running}
              onClick={handleBuildDictionary}
            >
              Build many...
            </button>
          </div>
        </div>
      </div>

      {/* Hidden file pickers */}
      <input
        ref={inputFileRef}
        type="file"
        className="hidden"
        onChange={(e) => {
          const f = e.target.files?.[0];
          if (f) {
            setDroppedFiles([]);
            setSelectedFile(f);
            setInputText(f.name);
            setStatus('File selected.');
          }
          e.target.value = '';
        }}
      />
      <input
        ref={dictFileRef}
        type="file"
        className="hidden"
        onChange={async (e) => {
          const f = e.target.files?.[0];
          if (f) {
            const b = await readFileBytes(f);
            setDictBytes(b);
            setDictName(f.name);
            setStatus(`Dictionary selected: ${f.name} (${b.length} bytes).`);
          }
          e.target.value = '';
        }}
      />
      <input
        ref={multiFileRef}
        type="file"
        multiple
        className="hidden"
        onChange={(e) => {
          const files = Array.from(e.target.files ?? []);
          multiCallbackRef.current?.(files);
          multiCallbackRef.current = null;
        }}
      />

      {/* In-app modal dialog replacing Win32 MessageBoxW */}
      {confirmDialog && (
        <div className="fixed inset-0 bg-black/30 flex items-center justify-center p-4 z-50">
          <div className="win-window w-full max-w-[400px] p-4 space-y-3">
            <div className="font-semibold text-[13px]">{confirmDialog.title}</div>
            <div className="text-[12px] whitespace-pre-line text-[#222222]">
              {confirmDialog.message}
            </div>
            <div className="flex justify-end gap-2 pt-1">
              <button
                type="button"
                className="win-btn px-4 h-[26px]"
                onClick={() => {
                  const r = confirmDialog.resolve;
                  setConfirmDialog(null);
                  r('yes');
                }}
              >
                {confirmDialog.confirmLabel}
              </button>
              {confirmDialog.altLabel && (
                <button
                  type="button"
                  className="win-btn px-4 h-[26px]"
                  onClick={() => {
                    const r = confirmDialog.resolve;
                    setConfirmDialog(null);
                    r('alt');
                  }}
                >
                  {confirmDialog.altLabel}
                </button>
              )}
              <button
                type="button"
                className="win-btn px-4 h-[26px]"
                onClick={() => {
                  const r = confirmDialog.resolve;
                  setConfirmDialog(null);
                  r('cancel');
                }}
              >
                Cancel
              </button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
