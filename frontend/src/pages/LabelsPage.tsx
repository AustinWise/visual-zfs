import { useEffect, useState } from 'react';
import { useParams, useSearchParams } from 'react-router-dom';
import { CheckCircle2, Disc, Tag, XCircle } from 'lucide-react';
import { collectLeafVdevs, formatBytes, useLabels, usePoolVdevs } from '../api/client';
import { NvlistTree } from '../components/NvlistTree';
import { UberblockRingTable } from '../components/UberblockRingTable';

export function LabelsPage() {
  const { pool } = useParams<{ pool?: string }>();
  const [searchParams, setSearchParams] = useSearchParams();
  const pathParam = searchParams.get('path') ?? '';

  const vdevsQuery = usePoolVdevs(pool);
  const leafVdevs = collectLeafVdevs(vdevsQuery.data);

  const [inputPath, setInputPath] = useState(pathParam);
  const [activeLabelIdx, setActiveLabelIdx] = useState(0);
  const [showLabelNvlist, setShowLabelNvlist] = useState(true);

  // If navigated to /pools/:pool/labels without ?path=, auto-select the first leaf vdev path.
  const effectivePath = pathParam || leafVdevs[0]?.path || '';

  useEffect(() => {
    if (effectivePath && effectivePath !== inputPath) {
      setInputPath(effectivePath);
    }
  }, [effectivePath]);

  const labelsQuery = useLabels(effectivePath || undefined);
  const data = labelsQuery.data;
  const activeLabel = data?.labels[activeLabelIdx] ?? null;

  return (
    <>
      <div className="page-header">
        <div>
          <h2>Vdev Labels &amp; Uberblock Ring (zdb -lu)</h2>
          <p className="page-subtitle">
            Inspect the 4 on-disk vdev labels (L0–L3), packed config nvlists, and all uberblock
            slots with SHA-256 label checksum verification.
          </p>
        </div>
      </div>

      {/* Vdev / Path Picker */}
      <div className="card">
        {leafVdevs.length > 0 && (
          <div style={{ marginBottom: 12 }}>
            <div className="metric-label">Pool Leaf Vdevs ({pool})</div>
            <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
              {leafVdevs.map((vd) => {
                const isSelected = vd.path === effectivePath;
                return (
                  <button
                    key={vd.guid}
                    type="button"
                    className={`tab-btn ${isSelected ? 'active' : ''}`}
                    onClick={() => {
                      if (vd.path) {
                        setInputPath(vd.path);
                        setSearchParams({ path: vd.path });
                      }
                    }}
                  >
                    <Disc size={13} />
                    <span className="mono">
                      vdev {vd.id}: {vd.path}
                    </span>
                  </button>
                );
              })}
            </div>
          </div>
        )}

        <form
          onSubmit={(e) => {
            e.preventDefault();
            if (inputPath.trim()) {
              setSearchParams({ path: inputPath.trim() });
            }
          }}
          style={{ display: 'flex', gap: 8, alignItems: 'center' }}
        >
          <input
            className="input"
            placeholder="Path to vdev image or block device…"
            value={inputPath}
            onChange={(e) => setInputPath(e.target.value)}
          />
          <button type="submit" className="btn btn-primary" style={{ flexShrink: 0 }}>
            <Tag size={14} />
            <span>Read Labels</span>
          </button>
        </form>
      </div>

      {labelsQuery.isLoading && (
        <div className="card empty-state">Reading vdev labels L0–L3 from {effectivePath}…</div>
      )}

      {labelsQuery.error && (
        <div className="error-banner">{(labelsQuery.error as Error).message}</div>
      )}

      {data && (
        <>
          {/* Summary metrics */}
          <div className="metric-grid">
            <div className="metric-card">
              <div className="metric-label">Device / File Size</div>
              <div className="metric-value">{formatBytes(data.file_size)}</div>
              <div className="metric-sub">{data.file_size} bytes</div>
            </div>
            <div className="metric-card">
              <div className="metric-label">Active TXG (Highest Valid)</div>
              <div className="metric-value" style={{ color: 'var(--success)' }}>
                {data.active_txg}
              </div>
              <div className="metric-sub">across L0–L3</div>
            </div>
            <div className="metric-card">
              <div className="metric-label">Uberblock Ring Geometry</div>
              <div className="metric-value">{data.uberblock_slots} slots</div>
              <div className="metric-sub">
                shift={data.uberblock_shift} ({data.uberblock_size} B/slot)
              </div>
            </div>
            <div className="metric-card">
              <div className="metric-label">Detected Ashift</div>
              <div className="metric-value">
                {data.ashift} ({1 << data.ashift} B)
              </div>
              <div className="metric-sub">128 KiB ring per label</div>
            </div>
          </div>

          {/* Label Comparison Tabs (L0 - L3) */}
          <div className="card">
            <div className="tabs" style={{ marginBottom: 16 }}>
              {data.labels.map((lbl) => (
                <button
                  key={lbl.index}
                  type="button"
                  className={`tab-btn ${activeLabelIdx === lbl.index ? 'active' : ''}`}
                  onClick={() => setActiveLabelIdx(lbl.index)}
                >
                  <span className="mono" style={{ fontWeight: 700 }}>
                    LABEL {lbl.index}
                  </span>
                  {lbl.nvlist_checksum_valid ? (
                    <CheckCircle2 size={13} style={{ color: 'var(--success)' }} />
                  ) : (
                    <XCircle size={13} style={{ color: 'var(--danger)' }} />
                  )}
                  <span className="badge badge-neutral" style={{ fontSize: 10 }}>
                    {lbl.uberblocks.length} UB
                  </span>
                </button>
              ))}
            </div>

            {activeLabel && (
              <div style={{ display: 'flex', flexDirection: 'column', gap: 18 }}>
                <div
                  style={{
                    display: 'flex',
                    alignItems: 'center',
                    justifyContent: 'space-between',
                    flexWrap: 'wrap',
                    gap: 10,
                  }}
                >
                  <div className="mono" style={{ fontSize: 12.5, color: 'var(--text-secondary)' }}>
                    Offset: <strong style={{ color: 'var(--text-primary)' }}>{activeLabel.offset_hex}</strong>{' '}
                    ({activeLabel.offset} B) · nvlist SHA-256:{' '}
                    {activeLabel.nvlist_checksum_valid ? (
                      <span style={{ color: 'var(--success)' }}>VALID</span>
                    ) : (
                      <span style={{ color: 'var(--danger)' }}>INVALID</span>
                    )}
                  </div>
                  <button
                    type="button"
                    className="btn btn-sm"
                    onClick={() => setShowLabelNvlist((v) => !v)}
                  >
                    {showLabelNvlist ? 'Hide Label Nvlist' : 'Show Label Nvlist'}
                  </button>
                </div>

                {/* Uberblock Ring Table */}
                <UberblockRingTable
                  uberblocks={activeLabel.uberblocks}
                  activeTxg={data.active_txg}
                  poolName={pool}
                />

                {/* Label Nvlist Inspector */}
                {showLabelNvlist && (
                  <div style={{ paddingTop: 6, borderTop: '1px solid var(--border)' }}>
                    <NvlistTree
                      data={activeLabel.nvlist}
                      title={`Label ${activeLabel.index} Packed Nvlist (zdb -l)`}
                      defaultExpandDepth={2}
                    />
                  </div>
                )}
              </div>
            )}
          </div>
        </>
      )}
    </>
  );
}
