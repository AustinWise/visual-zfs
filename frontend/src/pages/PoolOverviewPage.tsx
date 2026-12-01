import { Link, useParams } from 'react-router-dom';
import { CheckCircle2, Cpu, FolderTree, Grid2x2, Layers, Network, ShieldCheck, Tag } from 'lucide-react';
import { formatUtcTimestamp, usePoolSummary, usePoolVdevs } from '../api/client';
import { BlkptrCard } from '../components/BlkptrCard';
import { NvlistTree } from '../components/NvlistTree';
import { VdevTopologyTree } from '../components/VdevTopologyTree';

export function PoolOverviewPage() {
  const { pool } = useParams<{ pool: string }>();
  const summaryQuery = usePoolSummary(pool);
  const vdevsQuery = usePoolVdevs(pool);

  if (summaryQuery.isLoading) {
    return <div className="card empty-state">Loading pool summary for {pool}…</div>;
  }

  if (summaryQuery.error) {
    return (
      <div className="error-banner">
        Failed to load pool '{pool}': {(summaryQuery.error as Error).message}
      </div>
    );
  }

  const summary = summaryQuery.data;
  if (!summary) return null;

  return (
    <>
      <div className="page-header">
        <div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            <h2 className="mono">{summary.name}</h2>
            <span className="badge badge-success">{summary.state_name}</span>
            <span className="badge badge-info">SPA v{summary.version}</span>
            <span className="badge badge-neutral">TXG {summary.uberblock.txg}</span>
          </div>
          <p className="page-subtitle mono">
            GUID {summary.guid} ({summary.guid_hex}) · Last sync{' '}
            {formatUtcTimestamp(summary.uberblock.timestamp)}
          </p>
        </div>
        <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
          <Link
            to={`/pools/${encodeURIComponent(summary.name)}/objsets/0`}
            className="btn btn-primary"
            style={{ textDecoration: 'none' }}
          >
            <Cpu size={14} />
            <span>MOS (Objset 0)</span>
          </Link>
          <Link
            to={`/pools/${encodeURIComponent(summary.name)}/datasets`}
            className="btn"
            style={{ textDecoration: 'none' }}
          >
            <FolderTree size={14} />
            <span>Datasets &amp; Features</span>
          </Link>
          <Link to={`/pools/${encodeURIComponent(summary.name)}/vdevs`} className="btn">
            <Network size={14} />
            <span>Vdev Topology</span>
          </Link>
          <Link to={`/pools/${encodeURIComponent(summary.name)}/metaslabs`} className="btn">
            <Grid2x2 size={14} />
            <span>Metaslabs &amp; Space Maps</span>
          </Link>
          <Link to={`/pools/${encodeURIComponent(summary.name)}/labels`} className="btn">
            <Tag size={14} />
            <span>Labels &amp; Uberblocks</span>
          </Link>
        </div>
      </div>

      {/* Key Metrics */}
      <div className="metric-grid">
        <div className="metric-card">
          <div className="metric-label">Pool GUID</div>
          <div className="metric-value">{summary.guid}</div>
          <div className="metric-sub">{summary.guid_hex}</div>
        </div>
        <div className="metric-card">
          <div className="metric-label">Active Uberblock TXG</div>
          <div className="metric-value">{summary.uberblock.txg}</div>
          <div className="metric-sub">config_txg: {summary.config_txg}</div>
        </div>
        <div className="metric-card">
          <div className="metric-label">Uberblock GUID Sum</div>
          <div className="metric-value">{summary.uberblock.guid_sum}</div>
          <div className="metric-sub">magic: {summary.uberblock.magic}</div>
        </div>
        <div className="metric-card">
          <div className="metric-label">Ashift Range</div>
          <div className="metric-value">
            {summary.min_ashift === summary.max_ashift
              ? `${summary.min_ashift} (${1 << summary.min_ashift} B)`
              : `${summary.min_ashift}..${summary.max_ashift}`}
          </div>
          <div className="metric-sub">
            {summary.root_vdev_children} top-level vdev
            {summary.root_vdev_children === 1 ? '' : 's'}
          </div>
        </div>
      </div>

      {/* Active Uberblock & Root Blkptr */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Layers size={16} style={{ color: 'var(--accent)' }} />
            <span>Active Uberblock (zdb -u)</span>
          </h3>
          <span className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
            mmp_magic={summary.uberblock.mmp_magic} · checkpoint_txg={summary.uberblock.checkpoint_txg}
          </span>
        </div>

        <BlkptrCard
          bp={summary.uberblock.rootbp}
          poolName={summary.name}
          title="Root Block Pointer (ub_rootbp -> MOS Objset)"
          objsetLink={{ pool: summary.name, objsetId: '0', label: 'Explore MOS (Objset 0)' }}
        />
      </div>

      {/* Feature Flags */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <ShieldCheck size={16} style={{ color: 'var(--success)' }} />
            <span>Features for Read ({summary.features_for_read.length})</span>
          </h3>
        </div>
        {summary.features_for_read.length > 0 ? (
          <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8 }}>
            {summary.features_for_read.map((feat) => (
              <span key={feat} className="badge badge-neutral" style={{ padding: '4px 10px' }}>
                <CheckCircle2 size={12} style={{ color: 'var(--success)' }} />
                {feat}
              </span>
            ))}
          </div>
        ) : (
          <div style={{ color: 'var(--text-muted)', fontSize: 13 }}>
            No read-required feature flags listed in config.
          </div>
        )}
      </div>

      {/* Vdev Topology Preview */}
      {vdevsQuery.data?.root && (
        <div className="card">
          <div className="card-header">
            <h3 className="card-title">
              <Network size={16} style={{ color: 'var(--accent)' }} />
              <span>Vdev Topology</span>
            </h3>
            <Link
              to={`/pools/${encodeURIComponent(summary.name)}/vdevs`}
              className="btn btn-sm"
              style={{ textDecoration: 'none' }}
            >
              Full View
            </Link>
          </div>
          <VdevTopologyTree node={vdevsQuery.data.root} poolName={summary.name} />
        </div>
      )}

      {/* MOS Config Nvlist */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">MOS Configuration Nvlist (zdb -C)</h3>
        </div>
        <NvlistTree data={summary.config} defaultExpandDepth={2} />
      </div>
    </>
  );
}
