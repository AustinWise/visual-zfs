import { useEffect, useState } from 'react';
import { Link } from 'react-router-dom';
import {
  AlertTriangle,
  BarChart3,
  Binary,
  CheckCircle2,
  ChevronLeft,
  ChevronRight,
  Filter,
  RotateCcw,
  ScrollText,
} from 'lucide-react';
import {
  formatBytes,
  useLogSpacemapEntries,
  useMetaslabSpacemap,
} from '../api/client';
import type { SpaceMapEntriesCommon } from '../api/types';
import { HistogramChart } from './HistogramChart';
import { ObjectLink } from './ObjectLink';

interface MetaslabModeProps {
  mode: 'metaslab';
  pool: string;
  vdevId: string;
  msId: string;
  onSelectMetaslab?: (vdevId: string, msId: string) => void;
}

interface LogSpacemapModeProps {
  mode: 'log';
  pool: string;
  smObj: string;
  onSelectMetaslab?: (vdevId: string, msId: string) => void;
}

type SpaceMapExplorerProps = MetaslabModeProps | LogSpacemapModeProps;

function formatSignedBytes(raw: string): string {
  const n = Number(raw);
  if (!Number.isFinite(n)) return raw;
  if (n < 0) return `-${formatBytes(Math.abs(n))}`;
  return formatBytes(n);
}

export function SpaceMapExplorer(props: SpaceMapExplorerProps) {
  const { pool, mode, onSelectMetaslab } = props;
  const targetKey =
    mode === 'metaslab'
      ? `ms:${props.vdevId}:${props.msId}`
      : `log:${props.smObj}`;

  const [op, setOp] = useState<'all' | 'alloc' | 'free'>('all');
  const [txg, setTxg] = useState('');
  const [minTxg, setMinTxg] = useState('');
  const [maxTxg, setMaxTxg] = useState('');
  const [vdevFilter, setVdevFilter] = useState('');
  const [msFilter, setMsFilter] = useState('');
  const [onlyValid, setOnlyValid] = useState(false);
  const [offset, setOffset] = useState(0);
  const [limit, setLimit] = useState(100);
  const [histTab, setHistTab] = useState<'on_disk' | 'in_memory'>('on_disk');

  useEffect(() => {
    setOffset(0);
    setOp('all');
    setTxg('');
    setMinTxg('');
    setMaxTxg('');
    setVdevFilter('');
    setMsFilter('');
    setOnlyValid(false);
  }, [targetKey]);

  const msQuery = useMetaslabSpacemap(
    pool,
    mode === 'metaslab' ? props.vdevId : undefined,
    mode === 'metaslab' ? props.msId : undefined,
    {
      offset,
      limit,
      op,
      txg,
      minTxg,
      maxTxg,
      includeRangeTree: true,
      enabled: mode === 'metaslab',
    }
  );

  const logQuery = useLogSpacemapEntries(
    pool,
    mode === 'log' ? props.smObj : undefined,
    {
      offset,
      limit,
      op,
      txg,
      minTxg,
      maxTxg,
      vdevId: vdevFilter,
      metaslabId: msFilter,
      onlyValid,
      enabled: mode === 'log',
    }
  );

  const activeQuery = mode === 'metaslab' ? msQuery : logQuery;
  const common: SpaceMapEntriesCommon | undefined = activeQuery.data;

  const hasActiveFilters =
    op !== 'all' ||
    txg.trim() !== '' ||
    minTxg.trim() !== '' ||
    maxTxg.trim() !== '' ||
    vdevFilter.trim() !== '' ||
    msFilter.trim() !== '' ||
    onlyValid;

  const resetFilters = () => {
    setOp('all');
    setTxg('');
    setMinTxg('');
    setMaxTxg('');
    setVdevFilter('');
    setMsFilter('');
    setOnlyValid(false);
    setOffset(0);
  };

  if (activeQuery.isLoading && !common) {
    return (
      <div className="card empty-state">
        {mode === 'metaslab'
          ? `Loading metaslab #${props.msId} space map & range tree…`
          : `Loading log space map object ${props.smObj}…`}
      </div>
    );
  }

  if (activeQuery.error) {
    return (
      <div className="error-banner">
        Failed to load space map: {(activeQuery.error as Error).message}
      </div>
    );
  }

  if (!common) return null;

  const msData = mode === 'metaslab' ? msQuery.data : undefined;
  const logData = mode === 'log' ? logQuery.data : undefined;

  const smObjectId = msData ? msData.metaslab.sm_object : logData!.sm_object;
  const smLength = msData ? msData.metaslab.sm_length : logData!.sm_length;
  const smLengthHex = msData ? msData.metaslab.sm_length_hex : logData!.sm_length_hex;
  const smAlloc = msData ? msData.metaslab.sm_alloc : logData!.sm_alloc;
  const smAllocHex = msData ? msData.metaslab.sm_alloc_hex : logData!.sm_alloc_hex;

  const filteredTotalNum = Number(common.filtered_total);
  const startRow = filteredTotalNum === 0 ? 0 : common.offset + 1;
  const endRow = common.offset + common.entries.length;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
      {/* Header & Summary Card */}
      <div className="card">
        <div className="card-header" style={{ flexWrap: 'wrap' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            <h3 className="card-title">
              <ScrollText size={16} style={{ color: 'var(--accent)' }} />
              {msData ? (
                <span>
                  Metaslab #{msData.metaslab.id} Space Map (vdev {msData.vdev_id})
                </span>
              ) : (
                <span>
                  Pool Log Space Map (TXG {logData!.log_txg})
                </span>
              )}
            </h3>
            {smObjectId !== '0' ? (
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={smObjectId}
                label={`MOS obj ${smObjectId}`}
              />
            ) : (
              <span className="badge badge-neutral">Uninitialized (sm_object=0)</span>
            )}
            {common.consistent_with_summary ? (
              <span className="badge badge-success">
                <CheckCircle2 size={11} />
                Summary Consistent
              </span>
            ) : (
              <span className="badge badge-danger">
                <AlertTriangle size={11} />
                Summary Mismatch
              </span>
            )}
          </div>
          {msData && (
            <span className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
              offset {msData.metaslab.offset_hex} · size {formatBytes(msData.metaslab.size)} · shift{' '}
              {msData.metaslab.sm_shift}
            </span>
          )}
        </div>

        {/* Summary Metrics */}
        <div className="metric-grid">
          <div className="metric-card">
            <div className="metric-label">Space Map Length (smp_length)</div>
            <div className="metric-value">{formatBytes(smLength)}</div>
            <div className="metric-sub">
              {smLengthHex} ({smLength} B)
            </div>
          </div>
          <div className="metric-card">
            <div className="metric-label">Summary Alloc (smp_alloc)</div>
            <div className="metric-value">{formatSignedBytes(smAlloc)}</div>
            <div className="metric-sub">
              {smAllocHex} · net {formatSignedBytes(common.net_alloc_bytes)}
            </div>
          </div>
          <div className="metric-card">
            <div className="metric-label">Total Entries (Alloc / Free)</div>
            <div className="metric-value">{Number(common.total_entries).toLocaleString()}</div>
            <div className="metric-sub">
              <span style={{ color: 'var(--success)' }}>{common.alloc_entries} A</span> /{' '}
              <span style={{ color: 'var(--warning)' }}>{common.free_entries} F</span>
            </div>
          </div>
          <div className="metric-card">
            <div className="metric-label">TXG Span</div>
            <div className="metric-value">
              {common.min_txg && common.max_txg
                ? common.min_txg === common.max_txg
                  ? `TXG ${common.min_txg}`
                  : `${common.min_txg} – ${common.max_txg}`
                : '—'}
            </div>
            <div className="metric-sub">
              {common.txgs.length} unique TXG{common.txgs.length === 1 ? '' : 's'}
              {common.txgs_truncated ? '+' : ''}
            </div>
          </div>

          {msData && (
            <>
              <div className="metric-card">
                <div className="metric-label">Effective Space (Free / Util)</div>
                <div className="metric-value">{formatBytes(msData.metaslab.free)} free</div>
                <div className="metric-sub">
                  {msData.metaslab.utilization_pct.toFixed(2)}% used · frag{' '}
                  {msData.metaslab.fragmentation !== null
                    ? `${msData.metaslab.fragmentation}%`
                    : '—'}
                </div>
              </div>
              {msData.range_tree && (
                <div className="metric-card">
                  <div className="metric-label">In-Memory Range Tree (zdb -mmm)</div>
                  <div className="metric-value">
                    {Number(msData.range_tree.segments).toLocaleString()} segments
                  </div>
                  <div className="metric-sub">
                    maxsize {formatBytes(msData.range_tree.largest_allocatable)} ·{' '}
                    {msData.range_tree.free_pct.toFixed(1)}% free
                  </div>
                </div>
              )}
              {msData.metaslab.unflushed_txg !== '0' && (
                <div className="metric-card">
                  <div className="metric-label">Log Space Map Flush State</div>
                  <div className="metric-value">unflushed txg {msData.metaslab.unflushed_txg}</div>
                  <div className="metric-sub">
                    +{formatBytes(msData.metaslab.unflushed_allocs)} / -
                    {formatBytes(msData.metaslab.unflushed_frees)}
                  </div>
                </div>
              )}
            </>
          )}

          {logData && (
            <>
              <div className="metric-card">
                <div className="metric-label">Log Blocks / Metaslabs</div>
                <div className="metric-value">{logData.nblocks} blocks</div>
                <div className="metric-sub">
                  mscount {logData.mscount} · blksz {formatBytes(logData.sm_blksz)}
                </div>
              </div>
              <div className="metric-card">
                <div className="metric-label">Valid vs Obsolete Entries</div>
                <div className="metric-value">
                  {common.valid_entries ?? '0'} / {common.total_entries} valid
                </div>
                <div className="metric-sub">{common.obsolete_entries ?? '0'} obsolete</div>
              </div>
            </>
          )}
        </div>

        {/* Metaslab On-Disk vs In-Memory Histogram */}
        {msData && (
          <div
            style={{
              marginTop: 16,
              paddingTop: 14,
              borderTop: '1px solid var(--border)',
            }}
          >
            <div
              style={{
                display: 'flex',
                alignItems: 'center',
                justifyContent: 'space-between',
                gap: 12,
                marginBottom: 12,
                flexWrap: 'wrap',
              }}
            >
              <div style={{ display: 'flex', alignItems: 'center', gap: 8, fontWeight: 600 }}>
                <BarChart3 size={15} style={{ color: 'var(--accent)' }} />
                <span>Metaslab #{msData.metaslab.id} Free-Space Histograms</span>
              </div>
              <div style={{ display: 'flex', gap: 6 }}>
                <button
                  type="button"
                  className={`tab-btn ${histTab === 'on_disk' ? 'active' : ''}`}
                  style={{ padding: '4px 10px', fontSize: 12 }}
                  onClick={() => setHistTab('on_disk')}
                >
                  On-Disk Histogram (zdb -mm)
                </button>
                <button
                  type="button"
                  className={`tab-btn ${histTab === 'in_memory' ? 'active' : ''}`}
                  style={{ padding: '4px 10px', fontSize: 12 }}
                  onClick={() => setHistTab('in_memory')}
                  disabled={!msData.range_tree}
                >
                  In-Memory Range Tree (zdb -mmm)
                </button>
              </div>
            </div>

            {histTab === 'on_disk' ? (
              <HistogramChart
                buckets={msData.metaslab.on_disk_histogram}
                subtitle={`Fragmentation ${
                  msData.metaslab.fragmentation !== null ? `${msData.metaslab.fragmentation}%` : '—'
                } · sm_shift=${msData.metaslab.sm_shift}`}
                accentColor="var(--accent)"
              />
            ) : (
              <HistogramChart
                buckets={msData.range_tree?.in_memory_histogram ?? []}
                subtitle={
                  msData.range_tree
                    ? `${msData.range_tree.segments} segments · maxsize ${formatBytes(
                        msData.range_tree.largest_allocatable
                      )}`
                    : undefined
                }
                accentColor="var(--success)"
              />
            )}
          </div>
        )}
      </div>

      {/* Segment Explorer & Filter Bar */}
      <div className="card">
        <div className="card-header" style={{ flexWrap: 'wrap' }}>
          <h3 className="card-title">
            <Filter size={15} style={{ color: 'var(--accent)' }} />
            <span>Space Map Segment Explorer</span>
          </h3>
          <div className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
            Showing {startRow}–{endRow} of {Number(common.filtered_total).toLocaleString()} matching
            {hasActiveFilters ? ` (${Number(common.total_entries).toLocaleString()} total)` : ''}
          </div>
        </div>

        {/* Filter Controls */}
        <div className="sm-filter-bar">
          {/* Operation segmented control */}
          <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
            {(['all', 'alloc', 'free'] as const).map((choice) => (
              <button
                key={choice}
                type="button"
                className={`btn btn-sm ${op === choice ? 'btn-primary' : ''}`}
                onClick={() => {
                  setOp(choice);
                  setOffset(0);
                }}
              >
                {choice === 'all' ? 'All Ops' : choice === 'alloc' ? 'ALLOC' : 'FREE'}
              </button>
            ))}
          </div>

          {/* Exact TXG dropdown (if TXGs exist) */}
          {common.txgs.length > 0 && (
            <select
              className="input sm-filter-select"
              value={txg}
              onChange={(e) => {
                setTxg(e.target.value);
                if (e.target.value) {
                  setMinTxg('');
                  setMaxTxg('');
                }
                setOffset(0);
              }}
              title="Filter by exact TXG"
            >
              <option value="">All TXGs ({common.txgs.length})</option>
              {common.txgs.map((t) => (
                <option key={t} value={t}>
                  TXG {t}
                </option>
              ))}
            </select>
          )}

          <input
            className="input sm-filter-input"
            placeholder="Min TXG"
            value={minTxg}
            onChange={(e) => {
              setMinTxg(e.target.value);
              if (e.target.value) setTxg('');
              setOffset(0);
            }}
          />
          <input
            className="input sm-filter-input"
            placeholder="Max TXG"
            value={maxTxg}
            onChange={(e) => {
              setMaxTxg(e.target.value);
              if (e.target.value) setTxg('');
              setOffset(0);
            }}
          />

          {mode === 'log' && (
            <>
              <input
                className="input sm-filter-input"
                placeholder="Vdev ID"
                value={vdevFilter}
                onChange={(e) => {
                  setVdevFilter(e.target.value);
                  setOffset(0);
                }}
                style={{ width: 95 }}
              />
              <input
                className="input sm-filter-input"
                placeholder="Metaslab ID"
                value={msFilter}
                onChange={(e) => {
                  setMsFilter(e.target.value);
                  setOffset(0);
                }}
                style={{ width: 115 }}
              />
              <label
                style={{
                  display: 'inline-flex',
                  alignItems: 'center',
                  gap: 6,
                  fontSize: 12,
                  color: 'var(--text-secondary)',
                  cursor: 'pointer',
                  whiteSpace: 'nowrap',
                }}
              >
                <input
                  type="checkbox"
                  checked={onlyValid}
                  onChange={(e) => {
                    setOnlyValid(e.target.checked);
                    setOffset(0);
                  }}
                />
                <span>Valid only</span>
              </label>
            </>
          )}

          <select
            className="input sm-filter-select"
            value={limit}
            onChange={(e) => {
              setLimit(Number(e.target.value));
              setOffset(0);
            }}
            style={{ width: 110 }}
            title="Entries per page"
          >
            <option value={50}>50 / page</option>
            <option value={100}>100 / page</option>
            <option value={200}>200 / page</option>
            <option value={500}>500 / page</option>
          </select>

          {hasActiveFilters && (
            <button
              type="button"
              className="btn btn-sm"
              onClick={resetFilters}
              title="Clear all filters"
            >
              <RotateCcw size={12} />
              <span>Reset</span>
            </button>
          )}
        </div>

        {/* Filtered Totals Strip */}
        <div
          className="mono"
          style={{
            display: 'flex',
            gap: 16,
            flexWrap: 'wrap',
            fontSize: 12,
            color: 'var(--text-secondary)',
            marginBottom: 12,
          }}
        >
          <span>
            Alloc:{' '}
            <strong style={{ color: 'var(--success)' }}>
              {common.filtered_alloc_entries} ({formatBytes(common.filtered_alloc_bytes)})
            </strong>
          </span>
          <span>
            Free:{' '}
            <strong style={{ color: 'var(--warning)' }}>
              {common.filtered_free_entries} ({formatBytes(common.filtered_free_bytes)})
            </strong>
          </span>
        </div>

        {/* Segment Table */}
        {common.entries.length === 0 ? (
          <div className="empty-state" style={{ padding: '24px 16px' }}>
            {hasActiveFilters
              ? 'No space map entries match the current filters.'
              : 'This space map contains no entries.'}
          </div>
        ) : (
          <div className="table-wrap">
            <table>
              <thead>
                <tr>
                  <th>#</th>
                  <th>Op</th>
                  <th>TXG</th>
                  <th>Pass</th>
                  <th>Offset Range (hex)</th>
                  <th>Length</th>
                  {mode === 'log' && <th>Vdev / Metaslab</th>}
                  {mode === 'log' && <th>Status</th>}
                  <th>Inspect Disk</th>
                </tr>
              </thead>
              <tbody className="mono" style={{ fontSize: 12.5 }}>
                {common.entries.map((entry) => {
                  const targetVdev =
                    entry.vdev_id ?? (mode === 'metaslab' ? props.vdevId : null);
                  const inspectUrl =
                    targetVdev !== null
                      ? `/pools/${encodeURIComponent(pool)}/blocks?vdev=${encodeURIComponent(
                          targetVdev
                        )}&offset=${encodeURIComponent(entry.offset_hex)}&psize=${encodeURIComponent(
                          entry.length
                        )}&lsize=${encodeURIComponent(entry.length)}`
                      : null;

                  return (
                    <tr key={`${entry.index}-${entry.offset}-${entry.op}`}>
                      <td style={{ color: 'var(--text-muted)' }}>{entry.index}</td>
                      <td>
                        <span
                          className={`badge ${
                            entry.op === 'alloc' ? 'badge-success' : 'badge-warning'
                          }`}
                        >
                          {entry.op === 'alloc' ? 'ALLOC' : 'FREE'}
                        </span>
                      </td>
                      <td>
                        <button
                          type="button"
                          className="btn btn-sm"
                          style={{
                            padding: '1px 7px',
                            fontSize: 11.5,
                            fontFamily: 'var(--font-mono)',
                          }}
                          title={`Filter by TXG ${entry.txg}`}
                          onClick={() => {
                            setTxg(entry.txg);
                            setMinTxg('');
                            setMaxTxg('');
                            setOffset(0);
                          }}
                        >
                          {entry.txg}
                        </button>
                      </td>
                      <td style={{ color: 'var(--text-muted)' }}>{entry.sync_pass}</td>
                      <td>
                        <span>{entry.offset_hex}</span>
                        <span style={{ color: 'var(--text-muted)' }}> – </span>
                        <span>{entry.end_offset_hex}</span>
                      </td>
                      <td>
                        <strong>{formatBytes(entry.length)}</strong>{' '}
                        <span style={{ color: 'var(--text-muted)', fontSize: 11.5 }}>
                          ({entry.length_hex})
                        </span>
                      </td>
                      {mode === 'log' && (
                        <td>
                          {entry.vdev_id !== null && entry.metaslab_id !== null ? (
                            onSelectMetaslab ? (
                              <button
                                type="button"
                                className="obj-pill"
                                style={{ cursor: 'pointer' }}
                                onClick={() =>
                                  onSelectMetaslab(entry.vdev_id!, entry.metaslab_id!)
                                }
                              >
                                vdev {entry.vdev_id} / ms #{entry.metaslab_id}
                              </button>
                            ) : (
                              <Link
                                to={`/pools/${encodeURIComponent(pool)}/vdevs/${encodeURIComponent(
                                  entry.vdev_id
                                )}/metaslabs/${encodeURIComponent(entry.metaslab_id)}`}
                                className="obj-pill"
                              >
                                vdev {entry.vdev_id} / ms #{entry.metaslab_id}
                              </Link>
                            )
                          ) : (
                            <span style={{ color: 'var(--text-muted)' }}>
                              vdev {entry.vdev_id ?? '—'}
                            </span>
                          )}
                        </td>
                      )}
                      {mode === 'log' && (
                        <td>
                          {entry.is_obsolete === null ? (
                            <span className="badge badge-neutral">—</span>
                          ) : entry.is_obsolete ? (
                            <span className="badge badge-neutral">OBSOLETE</span>
                          ) : (
                            <span className="badge badge-info">VALID</span>
                          )}
                        </td>
                      )}
                      <td>
                        {inspectUrl ? (
                          <Link
                            to={inspectUrl}
                            className="dva-pill"
                            style={{ padding: '2px 7px', fontSize: 11.5 }}
                            title={`Inspect ${targetVdev}:${entry.offset_hex}:${entry.length_hex} in Block Inspector`}
                          >
                            <Binary size={11} />
                            <span>
                              {targetVdev}:{entry.offset_hex}:{entry.length_hex}
                            </span>
                          </Link>
                        ) : (
                          '—'
                        )}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        )}

        {/* Pagination Footer */}
        {(common.offset > 0 || common.has_more) && (
          <div
            style={{
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              marginTop: 12,
              gap: 12,
              flexWrap: 'wrap',
            }}
          >
            <button
              type="button"
              className="btn btn-sm"
              disabled={common.offset === 0}
              onClick={() => setOffset(Math.max(0, common.offset - limit))}
            >
              <ChevronLeft size={14} />
              <span>Previous</span>
            </button>
            <span className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
              Page {Math.floor(common.offset / limit) + 1} of{' '}
              {Math.max(1, Math.ceil(filteredTotalNum / limit))}
            </span>
            <button
              type="button"
              className="btn btn-sm"
              disabled={!common.has_more || common.next_offset === null}
              onClick={() => {
                if (common.next_offset !== null) setOffset(common.next_offset);
              }}
            >
              <span>Next</span>
              <ChevronRight size={14} />
            </button>
          </div>
        )}
      </div>
    </div>
  );
}
