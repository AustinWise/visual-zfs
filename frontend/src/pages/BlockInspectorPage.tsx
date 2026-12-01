import { useEffect, useState } from 'react';
import { Link, useParams, useSearchParams } from 'react-router-dom';
import { Binary, Play } from 'lucide-react';
import { useBlockRead } from '../api/client';
import type { BlockReadRequest } from '../api/types';
import { BlockInspectorPanel } from '../components/BlockInspectorPanel';

function buildRequestFromParams(
  searchParams: URLSearchParams,
  viewOffset: number
): BlockReadRequest | null {
  const objset = searchParams.get('objset');
  const obj = searchParams.get('obj');
  if (objset !== null && obj !== null) {
    const level = Number(searchParams.get('level') ?? '0') || 0;
    const isSpill = searchParams.get('spill') === '1';
    return {
      objset_id: objset,
      object_id: obj,
      level,
      blkid: searchParams.get('blkid') ?? '0',
      is_spill: isSpill,
      parse_indirect: level > 0 || searchParams.get('indirect') === '1',
      view_offset: String(viewOffset),
      view_len: 65536,
    };
  }

  const spec = searchParams.get('spec');
  if (spec && spec.trim()) {
    const req: BlockReadRequest = {
      spec: spec.trim(),
      view_offset: String(viewOffset),
      view_len: 65536,
    };
    if (searchParams.get('decompress') === '1') req.decompress = true;
    if (searchParams.get('verify') === '1') req.verify_checksum = true;
    if (searchParams.get('indirect') === '1') req.parse_indirect = true;
    return req;
  }

  const vdev = searchParams.get('vdev');
  const offset = searchParams.get('offset');
  const psize = searchParams.get('psize');
  if (vdev && offset && psize) {
    const req: BlockReadRequest = {
      vdev,
      offset,
      psize,
      lsize: searchParams.get('lsize') ?? undefined,
      decompress: searchParams.get('decompress') === '1',
      verify_checksum: searchParams.get('verify') === '1',
      parse_indirect: searchParams.get('indirect') === '1',
      byteorder: searchParams.get('byteorder') ?? undefined,
      is_gang: searchParams.get('gang') === '1',
      view_offset: String(viewOffset),
      view_len: 65536,
    };
    const comp = searchParams.get('compress');
    if (comp !== null && comp !== '') req.compress_id = Number(comp);
    const ck = searchParams.get('checksum');
    if (ck !== null && ck !== '') req.checksum_id = Number(ck);
    const exp = searchParams.get('expected');
    if (exp) req.expected_checksum = exp;
    return req;
  }

  return null;
}

export function BlockInspectorPage() {
  const { pool } = useParams<{ pool: string }>();
  const [searchParams, setSearchParams] = useSearchParams();

  const [specInput, setSpecInput] = useState(searchParams.get('spec') ?? '');
  const [vdevInput, setVdevInput] = useState(searchParams.get('vdev') ?? '0');
  const [offsetInput, setOffsetInput] = useState(searchParams.get('offset') ?? '');
  const [psizeInput, setPsizeInput] = useState(searchParams.get('psize') ?? '0x200');
  const [lsizeInput, setLsizeInput] = useState(searchParams.get('lsize') ?? '');
  const [decompress, setDecompress] = useState(searchParams.get('decompress') !== '0');
  const [verifyChecksum, setVerifyChecksum] = useState(searchParams.get('verify') !== '0');
  const [parseIndirect, setParseIndirect] = useState(searchParams.get('indirect') === '1');
  const [viewOffset, setViewOffset] = useState(0);

  // Sync form inputs when URL changes (e.g. clicking a DVA link or BlkptrCard)
  useEffect(() => {
    setViewOffset(0);
    if (searchParams.get('spec')) {
      setSpecInput(searchParams.get('spec') ?? '');
    }
    if (searchParams.get('vdev')) setVdevInput(searchParams.get('vdev') ?? '0');
    if (searchParams.get('offset')) setOffsetInput(searchParams.get('offset') ?? '');
    if (searchParams.get('psize')) setPsizeInput(searchParams.get('psize') ?? '');
    if (searchParams.get('lsize')) setLsizeInput(searchParams.get('lsize') ?? '');
    if (searchParams.has('decompress')) setDecompress(searchParams.get('decompress') === '1');
    if (searchParams.has('verify')) setVerifyChecksum(searchParams.get('verify') === '1');
    if (searchParams.has('indirect')) setParseIndirect(searchParams.get('indirect') === '1');
  }, [searchParams]);

  const activeReq = buildRequestFromParams(searchParams, viewOffset);
  const readQuery = useBlockRead(pool, activeReq);

  if (!pool) return null;

  const handleSubmitSpec = (e: React.FormEvent) => {
    e.preventDefault();
    const trimmed = specInput.trim();
    if (!trimmed) return;
    const next = new URLSearchParams();
    next.set('spec', trimmed);
    setSearchParams(next);
  };

  const handleSubmitFields = (e: React.FormEvent) => {
    e.preventDefault();
    if (!vdevInput.trim() || !offsetInput.trim() || !psizeInput.trim()) return;
    const next = new URLSearchParams();
    next.set('vdev', vdevInput.trim());
    next.set('offset', offsetInput.trim());
    next.set('psize', psizeInput.trim());
    if (lsizeInput.trim()) next.set('lsize', lsizeInput.trim());
    if (decompress) next.set('decompress', '1');
    if (verifyChecksum) next.set('verify', '1');
    if (parseIndirect) next.set('indirect', '1');
    setSearchParams(next);
  };

  return (
    <>
      <div className="breadcrumb mono">
        <Link to={`/pools/${encodeURIComponent(pool)}`}>{pool}</Link>
        <span>/</span>
        <span style={{ color: 'var(--text-primary)' }}>blocks (zdb -R)</span>
      </div>

      <div className="page-header">
        <div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
            <Binary size={20} style={{ color: 'var(--accent)' }} />
            <h2>Block Reader &amp; Hex Inspector</h2>
          </div>
          <p className="page-subtitle">
            Read arbitrary blocks by DVA (<span className="mono">zdb -R</span>) or inspect
            compressed, embedded, and indirect blocks with checksum verification.
          </p>
        </div>
      </div>

      {/* Quick zdb -R Specifier Input */}
      <div className="card">
        <div className="card-header" style={{ marginBottom: 10 }}>
          <h3 className="card-title">Quick zdb -R Specifier</h3>
          <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
            vdev:hex_offset:[hex_lsize/]hex_psize[:dci]
          </span>
        </div>

        <form
          onSubmit={handleSubmitSpec}
          style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap' }}
        >
          <input
            className="input"
            placeholder="e.g. 0:4f400:4000/e00:dc or 0:50400:20000/400:di"
            value={specInput}
            onChange={(e) => setSpecInput(e.target.value)}
            style={{ flex: 1, minWidth: 260 }}
          />
          <button type="submit" className="btn btn-primary">
            <Play size={14} />
            <span>Read Spec</span>
          </button>
        </form>
      </div>

      {/* Structured DVA Form */}
      <div className="card">
        <div className="card-header" style={{ marginBottom: 10 }}>
          <h3 className="card-title">DVA / Offset Query</h3>
          <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
            Accepts decimal or 0x-prefixed hex (512-byte aligned)
          </span>
        </div>

        <form
          onSubmit={handleSubmitFields}
          style={{ display: 'flex', flexDirection: 'column', gap: 12 }}
        >
          <div
            style={{
              display: 'grid',
              gridTemplateColumns: 'repeat(auto-fit, minmax(170px, 1fr))',
              gap: 10,
            }}
          >
            <div>
              <label className="metric-label" style={{ display: 'block' }}>
                Vdev ID / Path
              </label>
              <input
                className="input"
                value={vdevInput}
                onChange={(e) => setVdevInput(e.target.value)}
                placeholder="0"
              />
            </div>
            <div>
              <label className="metric-label" style={{ display: 'block' }}>
                Offset (bytes or 0x…)
              </label>
              <input
                className="input"
                value={offsetInput}
                onChange={(e) => setOffsetInput(e.target.value)}
                placeholder="0x4f400"
              />
            </div>
            <div>
              <label className="metric-label" style={{ display: 'block' }}>
                Physical Size (psize)
              </label>
              <input
                className="input"
                value={psizeInput}
                onChange={(e) => setPsizeInput(e.target.value)}
                placeholder="0xe00"
              />
            </div>
            <div>
              <label className="metric-label" style={{ display: 'block' }}>
                Logical Size (lsize, optional)
              </label>
              <input
                className="input"
                value={lsizeInput}
                onChange={(e) => setLsizeInput(e.target.value)}
                placeholder="0x4000 (auto if empty)"
              />
            </div>
          </div>

          <div
            style={{
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              gap: 12,
              flexWrap: 'wrap',
            }}
          >
            <div style={{ display: 'flex', alignItems: 'center', gap: 16, flexWrap: 'wrap', fontSize: 13 }}>
              <label style={{ display: 'inline-flex', alignItems: 'center', gap: 6, cursor: 'pointer' }}>
                <input
                  type="checkbox"
                  checked={decompress}
                  onChange={(e) => setDecompress(e.target.checked)}
                />
                <span>Decompress (:d)</span>
              </label>
              <label style={{ display: 'inline-flex', alignItems: 'center', gap: 6, cursor: 'pointer' }}>
                <input
                  type="checkbox"
                  checked={verifyChecksum}
                  onChange={(e) => setVerifyChecksum(e.target.checked)}
                />
                <span>Verify / Compute Checksums (:c)</span>
              </label>
              <label style={{ display: 'inline-flex', alignItems: 'center', gap: 6, cursor: 'pointer' }}>
                <input
                  type="checkbox"
                  checked={parseIndirect}
                  onChange={(e) => setParseIndirect(e.target.checked)}
                />
                <span>Parse as Indirect blkptr_t[] (:i)</span>
              </label>
            </div>

            <button type="submit" className="btn btn-primary">
              <Play size={14} />
              <span>Read Block</span>
            </button>
          </div>
        </form>
      </div>

      {/* Results */}
      {readQuery.isLoading && (
        <div className="card empty-state">Reading block from pool {pool}…</div>
      )}

      {readQuery.error && (
        <div className="error-banner">
          Block read failed: {(readQuery.error as Error).message}
        </div>
      )}

      {readQuery.data && (
        <div className="card">
          <BlockInspectorPanel
            pool={pool}
            data={readQuery.data}
            onChangeViewOffset={setViewOffset}
          />
        </div>
      )}

      {!activeReq && (
        <div className="card empty-state">
          Enter a <span className="mono">zdb -R</span> specifier or DVA coordinates above, or click{' '}
          <strong>Inspect Block</strong> on any block pointer across the pool.
        </div>
      )}
    </>
  );
}
