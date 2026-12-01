import { useMemo, useState } from 'react';
import { Link, useNavigate, useParams } from 'react-router-dom';
import {
  ArrowDownUp,
  BarChart3,
  Grid2x2,
  HardDrive,
  Layers,
  List,
  ScrollText,
} from 'lucide-react';
import {
  formatBytes,
  usePoolVdevs,
  useVdevMetaslabs,
} from '../api/client';
import type { MetaslabSummary, VdevNode } from '../api/types';
import { HistogramChart } from '../components/HistogramChart';
import { ObjectLink } from '../components/ObjectLink';
import { SpaceMapExplorer } from '../components/SpaceMapExplorer';

type HeatmapMode = 'utilization' | 'fragmentation';
type ViewMode = 'grid' | 'table';
type SortKey = 'id' | 'utilization' | 'fragmentation' | 'free' | 'sm_length';

function utilizationColors(pct: number): { bg: string; border: string; text: string } {
  if (pct >= 85) {
    return {
      bg: 'rgba(248, 113, 113, 0.24)',
      border: 'rgba(248, 113, 113, 0.55)',
      text: '#fca5a5',
    };
  }
  if (pct >= 65) {
    return {
      bg: 'rgba(251, 191, 36, 0.22)',
      border: 'rgba(251, 191, 36, 0.5)',
      text: '#fcd34d',
    };
  }
  if (pct >= 30) {
    return {
      bg: 'rgba(56, 189, 248, 0.2)',
      border: 'rgba(56, 189, 248, 0.45)',
      text: '#7dd3fc',
    };
  }
  if (pct > 0) {
    return {
      bg: 'rgba(52, 211, 153, 0.16)',
      border: 'rgba(52, 211, 153, 0.4)',
      text: '#6ee7b7',
    };
  }
  return {
    bg: 'var(--bg-elevated)',
    border: 'var(--border)',
    text: 'var(--text-muted)',
  };
}

function fragmentationColors(frag: number | null): { bg: string; border: string; text: string } {
  if (frag === null) {
    return {
      bg: 'var(--bg-elevated)',
      border: 'var(--border)',
      text: 'var(--text-muted)',
    };
  }
  if (frag >= 75) {
    return {
      bg: 'rgba(248, 113, 113, 0.24)',
      border: 'rgba(248, 113, 113, 0.55)',
      text: '#fca5a5',
    };
  }
  if (frag >= 50) {
    return {
      bg: 'rgba(251, 191, 36, 0.22)',
      border: 'rgba(251, 191, 36, 0.5)',
      text: '#fcd34d',
    };
  }
  if (frag >= 25) {
    return {
      bg: 'rgba(56, 189, 248, 0.2)',
      border: 'rgba(56, 189, 248, 0.45)',
      text: '#7dd3fc',
    };
  }
  return {
    bg: 'rgba(52, 211, 153, 0.16)',
    border: 'rgba(52, 211, 153, 0.4)',
    text: '#6ee7b7',
  };
}

function fragBadgeClass(frag: number | null): string {
  if (frag === null) return 'badge-neutral';
  if (frag >= 75) return 'badge-danger';
  if (frag >= 50) return 'badge-warning';
  if (frag >= 25) return 'badge-info';
  return 'badge-success';
}

export function MetaslabPage() {
  const { pool, vdevId: routeVdevId, msId: routeMsId, smObj: routeSmObj } = useParams<{
    pool: string;
    vdevId?: string;
    msId?: string;
    smObj?: string;
  }>();
  const navigate = useNavigate();

  const [heatmapMode, setHeatmapMode] = useState<HeatmapMode>('utilization');
  const [viewMode, setViewMode] = useState<ViewMode>('grid');
  const [sortKey, setSortKey] = useState<SortKey>('id');
  const [sortDesc, setSortDesc] = useState(false);
  const [groupHistTab, setGroupHistTab] = useState<'vdev' | 'pool'>('vdev');

  const vdevsQuery = usePoolVdevs(pool);
  const topVdevs: VdevNode[] = useMemo(() => {
    return vdevsQuery.data?.root?.children ?? [];
  }, [vdevsQuery.data]);

  const activeVdevId = routeVdevId ?? topVdevs[0]?.id ?? '0';
  const metaslabsQuery = useVdevMetaslabs(pool, activeVdevId);

  const data = metaslabsQuery.data;

  // Determine which space map explorer target is active (log space map vs metaslab)
  const activeLogSmObj = routeSmObj ?? null;
  const activeMsId =
    activeLogSmObj !== null
      ? null
      : routeMsId ?? (data?.metaslabs.length ? data.metaslabs[0].id : null);

  const sortedMetaslabs = useMemo(() => {
    const list = [...(data?.metaslabs ?? [])];
    list.sort((a: MetaslabSummary, b: MetaslabSummary) => {
      let cmp = 0;
      switch (sortKey) {
        case 'id':
          cmp = Number(a.id) - Number(b.id);
          break;
        case 'utilization':
          cmp = a.utilization_pct - b.utilization_pct;
          break;
        case 'fragmentation':
          cmp = (a.fragmentation ?? -1) - (b.fragmentation ?? -1);
          break;
        case 'free':
          cmp = Number(a.free) - Number(b.free);
          break;
        case 'sm_length':
          cmp = Number(a.sm_length) - Number(b.sm_length);
          break;
      }
      return sortDesc ? -cmp : cmp;
    });
    return list;
  }, [data?.metaslabs, sortKey, sortDesc]);

  if (!pool) return null;

  const handleSelectVdev = (vid: string) => {
    navigate(`/pools/${encodeURIComponent(pool)}/vdevs/${encodeURIComponent(vid)}/metaslabs`);
  };

  const handleSelectMetaslab = (vid: string, mid: string) => {
    navigate(
      `/pools/${encodeURIComponent(pool)}/vdevs/${encodeURIComponent(vid)}/metaslabs/${encodeURIComponent(mid)}`
    );
  };

  const handleSelectLogSm = (smObj: string) => {
    navigate(`/pools/${encodeURIComponent(pool)}/log-spacemaps/${encodeURIComponent(smObj)}`);
  };

  const toggleSort = (key: SortKey) => {
    if (sortKey === key) {
      setSortDesc((d) => !d);
    } else {
      setSortKey(key);
      setSortDesc(key !== 'id');
    }
  };

  const mg = data?.metaslab_group ?? null;

  return (
    <>
      {/* Page Header */}
      <div className="page-header">
        <div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            <h2>Metaslabs &amp; Space Maps</h2>
            <span className="badge badge-info">zdb -m / -mm / -M</span>
            {data?.log_spacemap_active && (
              <span className="badge badge-purple">log_spacemap active</span>
            )}
          </div>
          <p className="page-subtitle mono">
            Pool {pool} · Per-vdev allocation heatmap, free-space histograms, and space map
            segment explorer
          </p>
        </div>
        <Link
          to={`/pools/${encodeURIComponent(pool)}/vdevs?vdev=${encodeURIComponent(activeVdevId)}`}
          className="btn"
          style={{ textDecoration: 'none' }}
        >
          <HardDrive size={14} />
          <span>View in Vdev Topology</span>
        </Link>
      </div>

      {/* Top-level Vdev Selector */}
      {topVdevs.length > 0 && (
        <div className="tabs">
          {topVdevs.map((vd) => {
            const isSelected = vd.id === activeVdevId && activeLogSmObj === null;
            const allocNum = Number(vd.alloc);
            const spaceNum = Number(vd.space);
            const utilPct =
              Number.isFinite(allocNum) && Number.isFinite(spaceNum) && spaceNum > 0
                ? (allocNum / spaceNum) * 100
                : null;
            return (
              <button
                key={vd.id}
                type="button"
                className={`tab-btn ${isSelected ? 'active' : ''}`}
                onClick={() => handleSelectVdev(vd.id)}
              >
                <HardDrive size={13} />
                <span className="mono">
                  vdev {vd.id} ({vd.type})
                </span>
                {vd.is_log && <span className="badge badge-warning">LOG</span>}
                {vd.alloc_bias && vd.alloc_bias !== 'normal' && !vd.is_log && (
                  <span className="badge badge-purple">{vd.alloc_bias.toUpperCase()}</span>
                )}
                <span className="mono" style={{ fontSize: 11, opacity: 0.85 }}>
                  {vd.metaslab_count} ms
                  {utilPct !== null ? ` · ${utilPct.toFixed(1)}%` : ''}
                </span>
              </button>
            );
          })}
        </div>
      )}

      {metaslabsQuery.isLoading && (
        <div className="card empty-state">Loading metaslabs for vdev {activeVdevId}…</div>
      )}

      {metaslabsQuery.error && (
        <div className="error-banner">
          Failed to load metaslabs for vdev {activeVdevId}:{' '}
          {(metaslabsQuery.error as Error).message}
        </div>
      )}

      {data && (
        <>
          {/* Vdev & Metaslab Group Summary Metrics */}
          <div className="metric-grid">
            <div className="metric-card">
              <div className="metric-label">Top-Level Vdev</div>
              <div className="metric-value">
                {data.vdev_type}[{data.vdev_id}]
              </div>
              <div className="metric-sub">
                bias: {data.alloc_bias} · ashift={data.ashift} ({1 << data.ashift} B)
              </div>
            </div>
            <div className="metric-card">
              <div className="metric-label">Metaslabs &amp; Shift</div>
              <div className="metric-value">
                {data.metaslab_count} × {formatBytes(Math.pow(2, data.metaslab_shift))}
              </div>
              <div className="metric-sub">
                shift {data.metaslab_shift} · asize {formatBytes(data.asize)}
              </div>
            </div>
            <div className="metric-card">
              <div className="metric-label">Vdev Group Fragmentation</div>
              <div className="metric-value">
                {mg?.fragmentation !== null && mg?.fragmentation !== undefined
                  ? `${mg.fragmentation}%`
                  : '—'}
              </div>
              <div className="metric-sub">
                class ({mg?.class_name ?? '—'}):{' '}
                {mg?.class_fragmentation !== null && mg?.class_fragmentation !== undefined
                  ? `${mg.class_fragmentation}%`
                  : '—'}
              </div>
            </div>
            <div className="metric-card">
              <div className="metric-label">MOS Allocation Objects</div>
              <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', marginTop: 4 }}>
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={data.metaslab_array}
                  label={`ms_array ${data.metaslab_array}`}
                  zeroText="no array"
                />
                {data.ms_unflushed_phys_obj !== '0' && (
                  <ObjectLink
                    pool={pool}
                    objsetId="0"
                    objId={data.ms_unflushed_phys_obj}
                    label={`unflushed ${data.ms_unflushed_phys_obj}`}
                  />
                )}
              </div>
              <div className="metric-sub">
                aliquot {mg ? formatBytes(mg.aliquot) : '—'}
              </div>
            </div>
          </div>

          {/* Metaslab Grid / Heatmap & Table Card */}
          <div className="card">
            <div className="card-header" style={{ flexWrap: 'wrap' }}>
              <h3 className="card-title">
                <Grid2x2 size={16} style={{ color: 'var(--accent)' }} />
                <span>
                  Metaslab Heatmap — vdev {data.vdev_id} ({data.metaslabs.length} metaslab
                  {data.metaslabs.length === 1 ? '' : 's'})
                </span>
              </h3>

              <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                {viewMode === 'grid' && (
                  <div style={{ display: 'flex', gap: 4 }}>
                    <button
                      type="button"
                      className={`btn btn-sm ${heatmapMode === 'utilization' ? 'btn-primary' : ''}`}
                      onClick={() => setHeatmapMode('utilization')}
                    >
                      Color: Utilization
                    </button>
                    <button
                      type="button"
                      className={`btn btn-sm ${
                        heatmapMode === 'fragmentation' ? 'btn-primary' : ''
                      }`}
                      onClick={() => setHeatmapMode('fragmentation')}
                    >
                      Color: Fragmentation
                    </button>
                  </div>
                )}

                <div style={{ display: 'flex', gap: 4 }}>
                  <button
                    type="button"
                    className={`btn btn-sm ${viewMode === 'grid' ? 'btn-primary' : ''}`}
                    onClick={() => setViewMode('grid')}
                    title="Heatmap grid view"
                  >
                    <Grid2x2 size={13} />
                    <span>Heatmap</span>
                  </button>
                  <button
                    type="button"
                    className={`btn btn-sm ${viewMode === 'table' ? 'btn-primary' : ''}`}
                    onClick={() => setViewMode('table')}
                    title="Tabular zdb -m view"
                  >
                    <List size={13} />
                    <span>Table</span>
                  </button>
                </div>
              </div>
            </div>

            {/* Heatmap Legend */}
            {viewMode === 'grid' && data.metaslabs.length > 0 && (
              <div className="heatmap-legend mono">
                <span style={{ color: 'var(--text-muted)' }}>
                  {heatmapMode === 'utilization' ? 'Utilization:' : 'Fragmentation:'}
                </span>
                {heatmapMode === 'utilization' ? (
                  <>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(52, 211, 153, 0.5)' }} />
                      &lt;30%
                    </span>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(56, 189, 248, 0.55)' }} />
                      30–65%
                    </span>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(251, 191, 36, 0.55)' }} />
                      65–85%
                    </span>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(248, 113, 113, 0.6)' }} />
                      &ge;85%
                    </span>
                  </>
                ) : (
                  <>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(52, 211, 153, 0.5)' }} />
                      &lt;25%
                    </span>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(56, 189, 248, 0.55)' }} />
                      25–50%
                    </span>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(251, 191, 36, 0.55)' }} />
                      50–75%
                    </span>
                    <span className="legend-item">
                      <span className="legend-swatch" style={{ background: 'rgba(248, 113, 113, 0.6)' }} />
                      &ge;75%
                    </span>
                  </>
                )}
                <span style={{ marginLeft: 'auto', color: 'var(--text-muted)' }}>
                  Click any metaslab to inspect its space map &amp; histograms
                </span>
              </div>
            )}

            {data.metaslabs.length === 0 ? (
              <div className="empty-state">
                No metaslabs available for vdev {data.vdev_id} ({data.vdev_type}).
              </div>
            ) : viewMode === 'grid' ? (
              <div className="ms-heatmap-grid">
                {data.metaslabs.map((ms) => {
                  const isSelected = activeLogSmObj === null && activeMsId === ms.id;
                  const colors =
                    heatmapMode === 'utilization'
                      ? utilizationColors(ms.utilization_pct)
                      : fragmentationColors(ms.fragmentation);

                  return (
                    <button
                      key={ms.id}
                      type="button"
                      className={`ms-tile ${isSelected ? 'selected' : ''}`}
                      style={{
                        background: colors.bg,
                        borderColor: isSelected ? 'var(--accent)' : colors.border,
                      }}
                      onClick={() => handleSelectMetaslab(data.vdev_id, ms.id)}
                      title={`Metaslab #${ms.id} · offset ${ms.offset_hex} · ${ms.utilization_pct.toFixed(
                        2
                      )}% used · frag ${ms.fragmentation ?? '—'}% · free ${formatBytes(ms.free)}`}
                    >
                      <div className="ms-tile-top mono">
                        <span style={{ fontWeight: 700, color: 'var(--text-primary)' }}>
                          #{ms.id}
                        </span>
                        <span style={{ fontWeight: 600, color: colors.text }}>
                          {heatmapMode === 'utilization'
                            ? `${ms.utilization_pct.toFixed(1)}%`
                            : ms.fragmentation !== null
                              ? `${ms.fragmentation}%`
                              : '—'}
                        </span>
                      </div>

                      <div className="ms-tile-sub mono">
                        <span>{formatBytes(ms.free)} free</span>
                        <span>
                          {heatmapMode === 'utilization'
                            ? `frag ${ms.fragmentation !== null ? `${ms.fragmentation}%` : '—'}`
                            : `${ms.utilization_pct.toFixed(1)}% used`}
                        </span>
                      </div>

                      <div className="ms-tile-meta mono">
                        <span>sm {ms.sm_object !== '0' ? `#${ms.sm_object}` : '—'}</span>
                        <span>{ms.offset_hex}</span>
                      </div>

                      <div className="ms-tile-bar">
                        <div
                          className="ms-tile-bar-fill"
                          style={{
                            width: `${Math.min(100, Math.max(0, ms.utilization_pct))}%`,
                            background: colors.text,
                          }}
                        />
                      </div>
                    </button>
                  );
                })}
              </div>
            ) : (
              <div className="table-wrap">
                <table>
                  <thead>
                    <tr>
                      <th>
                        <button
                          type="button"
                          className="th-sort-btn"
                          onClick={() => toggleSort('id')}
                        >
                          Metaslab <ArrowDownUp size={11} />
                        </button>
                      </th>
                      <th>Offset</th>
                      <th>Space Map</th>
                      <th>
                        <button
                          type="button"
                          className="th-sort-btn"
                          onClick={() => toggleSort('free')}
                        >
                          Free / Size <ArrowDownUp size={11} />
                        </button>
                      </th>
                      <th>
                        <button
                          type="button"
                          className="th-sort-btn"
                          onClick={() => toggleSort('utilization')}
                        >
                          Util % <ArrowDownUp size={11} />
                        </button>
                      </th>
                      <th>
                        <button
                          type="button"
                          className="th-sort-btn"
                          onClick={() => toggleSort('fragmentation')}
                        >
                          Frag % <ArrowDownUp size={11} />
                        </button>
                      </th>
                      <th>
                        <button
                          type="button"
                          className="th-sort-btn"
                          onClick={() => toggleSort('sm_length')}
                        >
                          smp_length <ArrowDownUp size={11} />
                        </button>
                      </th>
                      <th>smp_alloc</th>
                      {data.log_spacemap_active && <th>Unflushed TXG</th>}
                    </tr>
                  </thead>
                  <tbody className="mono" style={{ fontSize: 12.5 }}>
                    {sortedMetaslabs.map((ms) => {
                      const isSelected = activeLogSmObj === null && activeMsId === ms.id;
                      return (
                        <tr
                          key={ms.id}
                          className={isSelected ? 'row-active' : undefined}
                          style={{ cursor: 'pointer' }}
                          onClick={() => handleSelectMetaslab(data.vdev_id, ms.id)}
                        >
                          <td style={{ fontWeight: 700 }}>#{ms.id}</td>
                          <td>{ms.offset_hex}</td>
                          <td onClick={(e) => e.stopPropagation()}>
                            <ObjectLink
                              pool={pool}
                              objsetId="0"
                              objId={ms.sm_object}
                              label={`obj ${ms.sm_object}`}
                              zeroText="—"
                            />
                          </td>
                          <td>
                            {formatBytes(ms.free)} / {formatBytes(ms.size)}
                          </td>
                          <td>{ms.utilization_pct.toFixed(2)}%</td>
                          <td>
                            <span className={`badge ${fragBadgeClass(ms.fragmentation)}`}>
                              {ms.fragmentation !== null ? `${ms.fragmentation}%` : '—'}
                            </span>
                          </td>
                          <td>
                            {ms.sm_length_hex}{' '}
                            <span style={{ color: 'var(--text-muted)' }}>
                              ({formatBytes(ms.sm_length)})
                            </span>
                          </td>
                          <td>{ms.sm_alloc_hex}</td>
                          {data.log_spacemap_active && <td>{ms.unflushed_txg}</td>}
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              </div>
            )}
          </div>

          {/* Active Space Map Explorer (Metaslab or Log Space Map) */}
          {activeLogSmObj !== null ? (
            <SpaceMapExplorer
              mode="log"
              pool={pool}
              smObj={activeLogSmObj}
              onSelectMetaslab={handleSelectMetaslab}
            />
          ) : activeMsId !== null ? (
            <SpaceMapExplorer
              mode="metaslab"
              pool={pool}
              vdevId={data.vdev_id}
              msId={activeMsId}
              onSelectMetaslab={handleSelectMetaslab}
            />
          ) : null}

          {/* Two-column lower section: Group/Pool Histograms (zdb -M) & Log Space Maps (zdb -m) */}
          <div className="alloc-lower-grid">
            {/* Vdev Group & Pool Class Histograms */}
            {mg && (
              <div className="card">
                <div className="card-header" style={{ flexWrap: 'wrap' }}>
                  <h3 className="card-title">
                    <BarChart3 size={16} style={{ color: 'var(--accent)' }} />
                    <span>Free-Space Histograms (zdb -M)</span>
                  </h3>
                  <div style={{ display: 'flex', gap: 6 }}>
                    <button
                      type="button"
                      className={`tab-btn ${groupHistTab === 'vdev' ? 'active' : ''}`}
                      style={{ padding: '4px 10px', fontSize: 12 }}
                      onClick={() => setGroupHistTab('vdev')}
                    >
                      vdev {data.vdev_id} Group
                    </button>
                    <button
                      type="button"
                      className={`tab-btn ${groupHistTab === 'pool' ? 'active' : ''}`}
                      style={{ padding: '4px 10px', fontSize: 12 }}
                      onClick={() => setGroupHistTab('pool')}
                    >
                      Pool Class ({mg.class_name})
                    </button>
                  </div>
                </div>

                {groupHistTab === 'vdev' ? (
                  <HistogramChart
                    buckets={mg.histogram}
                    subtitle={`vdev ${data.vdev_id} · fragmentation ${
                      mg.fragmentation !== null ? `${mg.fragmentation}%` : '—'
                    }`}
                    accentColor="var(--accent)"
                  />
                ) : (
                  <HistogramChart
                    buckets={mg.class_histogram}
                    subtitle={`pool ${pool} (${mg.class_name}) · fragmentation ${
                      mg.class_fragmentation !== null ? `${mg.class_fragmentation}%` : '—'
                    } · ${formatBytes(mg.class_alloc)} / ${formatBytes(mg.class_space)}`}
                    accentColor="var(--purple)"
                  />
                )}
              </div>
            )}

            {/* Pool Log Space Maps Panel */}
            <div className="card">
              <div className="card-header" style={{ flexWrap: 'wrap' }}>
                <h3 className="card-title">
                  <Layers size={16} style={{ color: 'var(--purple)' }} />
                  <span>Pool Log Space Maps</span>
                </h3>
                {data.log_spacemap_active ? (
                  <span className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                    {data.log_spacemap_valid_entries} / {data.log_spacemap_total_entries} valid
                    entries
                  </span>
                ) : (
                  <span className="badge badge-neutral">Feature inactive</span>
                )}
              </div>

              {!data.log_spacemap_active ? (
                <div className="empty-state" style={{ padding: '20px 12px' }}>
                  <code>com.delphix:log_spacemap</code> is not active on this pool.
                </div>
              ) : data.log_spacemaps.length === 0 ? (
                <div className="empty-state" style={{ padding: '20px 12px' }}>
                  No active unflushed log space maps in pool.
                </div>
              ) : (
                <div className="table-wrap">
                  <table>
                    <thead>
                      <tr>
                        <th>Object</th>
                        <th>TXG</th>
                        <th>Length</th>
                        <th>Valid / Total</th>
                        <th>Action</th>
                      </tr>
                    </thead>
                    <tbody className="mono" style={{ fontSize: 12 }}>
                      {data.log_spacemaps.map((lsm) => {
                        const isSelected = activeLogSmObj === lsm.sm_object;
                        return (
                          <tr key={lsm.sm_object} className={isSelected ? 'row-active' : undefined}>
                            <td>
                              <ObjectLink
                                pool={pool}
                                objsetId="0"
                                objId={lsm.sm_object}
                                label={`obj ${lsm.sm_object}`}
                              />
                            </td>
                            <td>{lsm.txg}</td>
                            <td>
                              {lsm.sm_length_hex}{' '}
                              <span style={{ color: 'var(--text-muted)' }}>
                                ({formatBytes(lsm.sm_length)})
                              </span>
                            </td>
                            <td>
                              <span style={{ color: 'var(--success)' }}>{lsm.valid_entries}</span> /{' '}
                              {lsm.total_entries}
                              {lsm.obsolete_entries !== '0' && (
                                <span style={{ color: 'var(--text-muted)' }}>
                                  {' '}
                                  ({lsm.obsolete_entries} obs)
                                </span>
                              )}
                            </td>
                            <td>
                              <button
                                type="button"
                                className={`btn btn-sm ${isSelected ? 'btn-primary' : ''}`}
                                onClick={() => handleSelectLogSm(lsm.sm_object)}
                              >
                                <ScrollText size={12} />
                                <span>{isSelected ? 'Viewing' : 'Explore'}</span>
                              </button>
                            </td>
                          </tr>
                        );
                      })}
                    </tbody>
                  </table>
                </div>
              )}
            </div>
          </div>
        </>
      )}
    </>
  );
}
