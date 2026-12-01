import { useMemo, useState } from 'react';
import { Check, ChevronLeft, ChevronRight, Copy, Search, X } from 'lucide-react';
import { formatBytes } from '../api/client';

interface HexViewerProps {
  hex: string;
  baseOffset?: number;
  totalSize?: number;
  windowLen?: number;
  onChangeWindowOffset?: (nextOffset: number) => void;
  title?: string;
  maxHeight?: number;
}

function hexToBytes(hex: string): Uint8Array {
  const len = Math.floor(hex.length / 2);
  const out = new Uint8Array(len);
  for (let i = 0; i < len; i++) {
    out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

function decodeSelectedValues(bytes: Uint8Array, start: number, end: number) {
  const len = end - start + 1;
  const slice = bytes.subarray(start, end + 1);
  const dv = new DataView(slice.buffer, slice.byteOffset, slice.byteLength);

  const u8 = len >= 1 ? slice[0] : null;
  const u16le = len >= 2 ? dv.getUint16(0, true) : null;
  const u16be = len >= 2 ? dv.getUint16(0, false) : null;
  const u32le = len >= 4 ? dv.getUint32(0, true) : null;
  const u32be = len >= 4 ? dv.getUint32(0, false) : null;
  const u64le = len >= 8 ? dv.getBigUint64(0, true) : null;
  const u64be = len >= 8 ? dv.getBigUint64(0, false) : null;

  let ascii = '';
  const previewCap = Math.min(slice.length, 64);
  for (let i = 0; i < previewCap; i++) {
    const b = slice[i];
    ascii += b >= 0x20 && b <= 0x7e ? String.fromCharCode(b) : '.';
  }
  if (slice.length > previewCap) ascii += '…';

  return { len, u8, u16le, u16be, u32le, u32be, u64le, u64be, ascii };
}

export function HexViewer({
  hex,
  baseOffset = 0,
  totalSize,
  windowLen,
  onChangeWindowOffset,
  title,
  maxHeight = 520,
}: HexViewerProps) {
  const bytes = useMemo(() => hexToBytes(hex), [hex]);
  const [selStart, setSelStart] = useState<number | null>(null);
  const [selEnd, setSelEnd] = useState<number | null>(null);
  const [searchQuery, setSearchQuery] = useState('');
  const [viewMode, setViewMode] = useState<'hex' | 'text'>('hex');
  const [copiedMode, setCopiedMode] = useState<'hex' | 'ascii' | null>(null);

  const normStart =
    selStart !== null && selEnd !== null ? Math.min(selStart, selEnd) : selStart;
  const normEnd =
    selStart !== null && selEnd !== null ? Math.max(selStart, selEnd) : selStart;

  const matchSet = useMemo(() => {
    const set = new Set<number>();
    const q = searchQuery.trim();
    if (!q || bytes.length === 0) return set;

    // If query looks like hex bytes (e.g. "0x..." or pairs of hex digits separated by spaces)
    let needle: number[] = [];
    if (q.startsWith('0x') || q.startsWith('0X')) {
      const clean = q.slice(2).replace(/\s+/g, '');
      if (clean.length >= 2 && clean.length % 2 === 0 && /^[0-9a-fA-F]+$/.test(clean)) {
        for (let i = 0; i < clean.length; i += 2) {
          needle.push(parseInt(clean.slice(i, i + 2), 16));
        }
      }
    }
    if (needle.length === 0) {
      for (let i = 0; i < q.length; i++) {
        needle.push(q.charCodeAt(i) & 0xff);
      }
    }

    if (needle.length === 0 || needle.length > bytes.length) return set;
    for (let i = 0; i <= bytes.length - needle.length; i++) {
      let ok = true;
      for (let j = 0; j < needle.length; j++) {
        if (bytes[i + j] !== needle[j]) {
          ok = false;
          break;
        }
      }
      if (ok) {
        for (let j = 0; j < needle.length; j++) {
          set.add(i + j);
        }
      }
    }
    return set;
  }, [bytes, searchQuery]);

  const handleByteClick = (idx: number, shiftKey: boolean) => {
    if (shiftKey && selStart !== null) {
      setSelEnd(idx);
    } else {
      setSelStart(idx);
      setSelEnd(idx);
    }
  };

  const selectedInfo = useMemo(() => {
    if (normStart === null || normEnd === null || normEnd >= bytes.length) return null;
    return decodeSelectedValues(bytes, normStart, normEnd);
  }, [bytes, normStart, normEnd]);

  const decodedText = useMemo(() => {
    if (viewMode !== 'text') return '';
    try {
      return new TextDecoder('utf-8', { fatal: false }).decode(bytes);
    } catch {
      let out = '';
      for (let i = 0; i < bytes.length; i++) {
        const b = bytes[i];
        out += b === 0x0a || b === 0x0d || b === 0x09 || (b >= 0x20 && b <= 0x7e)
          ? String.fromCharCode(b)
          : '.';
      }
      return out;
    }
  }, [bytes, viewMode]);

  const handleCopy = (mode: 'hex' | 'ascii') => {
    const start = normStart ?? 0;
    const end = normEnd !== null ? normEnd : bytes.length - 1;
    const target = bytes.subarray(start, end + 1);
    let text = '';
    if (mode === 'hex') {
      text = Array.from(target)
        .map((b) => b.toString(16).padStart(2, '0'))
        .join(' ');
    } else {
      text = Array.from(target)
        .map((b) => (b >= 0x20 && b <= 0x7e ? String.fromCharCode(b) : '.'))
        .join('');
    }
    navigator.clipboard?.writeText(text);
    setCopiedMode(mode);
    setTimeout(() => setCopiedMode(null), 1500);
  };

  const rowCount = Math.ceil(bytes.length / 16);
  const effectiveTotal = totalSize ?? bytes.length;
  const effectiveWindow = windowLen ?? bytes.length;
  const canPagePrev = Boolean(onChangeWindowOffset && baseOffset > 0);
  const canPageNext = Boolean(
    onChangeWindowOffset && baseOffset + bytes.length < effectiveTotal
  );

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
      {/* Toolbar */}
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: 10,
          flexWrap: 'wrap',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          {title && (
            <span className="mono" style={{ fontWeight: 600, fontSize: 12.5 }}>
              {title}
            </span>
          )}
          <span className="badge badge-neutral">
            {bytes.length > 0
              ? `0x${baseOffset.toString(16)} .. 0x${(baseOffset + bytes.length - 1).toString(16)} (${formatBytes(bytes.length)} of ${formatBytes(effectiveTotal)})`
              : '0 bytes'}
          </span>
          <div style={{ display: 'inline-flex', gap: 4 }}>
            <button
              type="button"
              className={`tab-btn ${viewMode === 'hex' ? 'active' : ''}`}
              style={{ padding: '3px 9px', fontSize: 11.5 }}
              onClick={() => setViewMode('hex')}
            >
              Hex + ASCII
            </button>
            <button
              type="button"
              className={`tab-btn ${viewMode === 'text' ? 'active' : ''}`}
              style={{ padding: '3px 9px', fontSize: 11.5 }}
              onClick={() => setViewMode('text')}
            >
              UTF-8 Text
            </button>
          </div>
        </div>

        <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
          {viewMode === 'hex' && (
            <div style={{ position: 'relative', display: 'flex', alignItems: 'center' }}>
              <Search
                size={12}
                style={{
                  position: 'absolute',
                  left: 8,
                  color: 'var(--text-muted)',
                  pointerEvents: 'none',
                }}
              />
              <input
                className="input"
                placeholder="Search ASCII or 0xdead…"
                value={searchQuery}
                onChange={(e) => setSearchQuery(e.target.value)}
                style={{ width: 195, padding: '4px 24px 4px 26px', fontSize: 11.5 }}
              />
              {searchQuery && (
                <button
                  type="button"
                  onClick={() => setSearchQuery('')}
                  style={{
                    position: 'absolute',
                    right: 6,
                    background: 'transparent',
                    border: 'none',
                    color: 'var(--text-muted)',
                    cursor: 'pointer',
                    padding: 0,
                    display: 'inline-flex',
                  }}
                >
                  <X size={12} />
                </button>
              )}
            </div>
          )}

          <button
            type="button"
            className="btn btn-sm"
            disabled={bytes.length === 0}
            onClick={() => handleCopy('hex')}
            title={normStart !== null ? 'Copy selected bytes as hex' : 'Copy visible bytes as hex'}
          >
            {copiedMode === 'hex' ? <Check size={12} /> : <Copy size={12} />}
            <span>{copiedMode === 'hex' ? 'Copied' : 'Copy Hex'}</span>
          </button>
          <button
            type="button"
            className="btn btn-sm"
            disabled={bytes.length === 0}
            onClick={() => handleCopy('ascii')}
          >
            {copiedMode === 'ascii' ? <Check size={12} /> : <Copy size={12} />}
            <span>{copiedMode === 'ascii' ? 'Copied' : 'Copy ASCII'}</span>
          </button>

          {onChangeWindowOffset && effectiveTotal > effectiveWindow && (
            <>
              <button
                type="button"
                className="btn btn-sm"
                disabled={!canPagePrev}
                onClick={() => {
                  setSelStart(null);
                  setSelEnd(null);
                  onChangeWindowOffset(Math.max(0, baseOffset - effectiveWindow));
                }}
              >
                <ChevronLeft size={12} />
                <span>Prev</span>
              </button>
              <button
                type="button"
                className="btn btn-sm"
                disabled={!canPageNext}
                onClick={() => {
                  setSelStart(null);
                  setSelEnd(null);
                  onChangeWindowOffset(baseOffset + effectiveWindow);
                }}
              >
                <span>Next</span>
                <ChevronRight size={12} />
              </button>
            </>
          )}
        </div>
      </div>

      {/* Selected Byte Range Inspector Bar */}
      {viewMode === 'hex' && selectedInfo && normStart !== null && normEnd !== null && (
        <div className="hex-selection-bar mono">
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            <span className="badge badge-info">
              Sel: 0x{(baseOffset + normStart).toString(16)}..0x{(baseOffset + normEnd).toString(16)}{' '}
              ({selectedInfo.len} B)
            </span>
            {selectedInfo.u8 !== null && (
              <span>
                u8=<strong>{selectedInfo.u8}</strong> (0x{selectedInfo.u8.toString(16).padStart(2, '0')})
              </span>
            )}
            {selectedInfo.u16le !== null && (
              <span>
                u16 LE=<strong>{selectedInfo.u16le}</strong> / BE={selectedInfo.u16be}
              </span>
            )}
            {selectedInfo.u32le !== null && (
              <span>
                u32 LE=<strong>{selectedInfo.u32le}</strong> / BE={selectedInfo.u32be}
              </span>
            )}
            {selectedInfo.u64le !== null && (
              <span>
                u64 LE=<strong>{selectedInfo.u64le.toString()}</strong> (0x
                {selectedInfo.u64le.toString(16)})
              </span>
            )}
            <span style={{ color: 'var(--success)' }}>"{selectedInfo.ascii}"</span>
          </div>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => {
              setSelStart(null);
              setSelEnd(null);
            }}
          >
            Clear
          </button>
        </div>
      )}

      {/* Body */}
      {bytes.length === 0 ? (
        <div className="empty-state" style={{ padding: '20px 12px' }}>
          No byte data in this range.
        </div>
      ) : viewMode === 'text' ? (
        <pre
          className="mono"
          style={{
            margin: 0,
            padding: '12px 14px',
            background: 'var(--bg-canvas)',
            border: '1px solid var(--border)',
            borderRadius: 8,
            fontSize: 12.5,
            lineHeight: 1.55,
            maxHeight,
            overflow: 'auto',
            whiteSpace: 'pre-wrap',
            wordBreak: 'break-word',
            color: 'var(--text-primary)',
          }}
        >
          {decodedText}
        </pre>
      ) : (
        <div className="hex-viewer-wrap mono" style={{ maxHeight }}>
          <div className="hex-viewer-header">
            <span className="hex-off-col">OFFSET</span>
            <span className="hex-bytes-col">
              00 01 02 03 04 05 06 07 &nbsp; 08 09 0a 0b 0c 0d 0e 0f
            </span>
            <span className="hex-ascii-col">ASCII (click / Shift+click to select)</span>
          </div>
          {Array.from({ length: rowCount }, (_, row) => {
            const rowStart = row * 16;
            const addr = baseOffset + rowStart;
            return (
              <div key={row} className="hex-row">
                <span className="hex-off-col">
                  {addr.toString(16).padStart(8, '0')}
                </span>
                <span className="hex-bytes-col">
                  {Array.from({ length: 16 }, (_, col) => {
                    const idx = rowStart + col;
                    const gap = col === 8 ? ' hex-mid-gap' : '';
                    if (idx >= bytes.length) {
                      return (
                        <span key={col} className={`hex-byte hex-pad${gap}`}>
                          {'  '}
                        </span>
                      );
                    }
                    const b = bytes[idx];
                    const isSelected =
                      normStart !== null && normEnd !== null && idx >= normStart && idx <= normEnd;
                    const isMatch = matchSet.has(idx);
                    const isZero = b === 0;
                    const cls = [
                      'hex-byte',
                      gap.trim(),
                      isZero ? 'hex-zero' : '',
                      isMatch ? 'hex-match' : '',
                      isSelected ? 'hex-selected' : '',
                    ]
                      .filter(Boolean)
                      .join(' ');
                    return (
                      <span
                        key={col}
                        className={cls}
                        onClick={(e) => handleByteClick(idx, e.shiftKey)}
                      >
                        {b.toString(16).padStart(2, '0')}
                      </span>
                    );
                  })}
                </span>
                <span className="hex-ascii-col">
                  {Array.from({ length: 16 }, (_, col) => {
                    const idx = rowStart + col;
                    if (idx >= bytes.length) return <span key={col}> </span>;
                    const b = bytes[idx];
                    const printable = b >= 0x20 && b <= 0x7e;
                    const isSelected =
                      normStart !== null && normEnd !== null && idx >= normStart && idx <= normEnd;
                    const isMatch = matchSet.has(idx);
                    const cls = [
                      'hex-char',
                      printable ? '' : 'hex-nonprint',
                      isMatch ? 'hex-match' : '',
                      isSelected ? 'hex-selected' : '',
                    ]
                      .filter(Boolean)
                      .join(' ');
                    return (
                      <span
                        key={col}
                        className={cls}
                        onClick={(e) => handleByteClick(idx, e.shiftKey)}
                      >
                        {printable ? String.fromCharCode(b) : '.'}
                      </span>
                    );
                  })}
                </span>
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
}
