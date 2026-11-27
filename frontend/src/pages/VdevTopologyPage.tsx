import { useParams, useSearchParams } from 'react-router-dom';
import { Network } from 'lucide-react';
import { usePoolVdevs } from '../api/client';
import { NvlistTree } from '../components/NvlistTree';
import { VdevTopologyTree } from '../components/VdevTopologyTree';

export function VdevTopologyPage() {
  const { pool } = useParams<{ pool: string }>();
  const [searchParams] = useSearchParams();
  const highlightVdev = searchParams.get('vdev');

  const vdevsQuery = usePoolVdevs(pool);

  if (vdevsQuery.isLoading) {
    return <div className="card empty-state">Loading vdev topology for {pool}…</div>;
  }

  if (vdevsQuery.error) {
    return (
      <div className="error-banner">
        Failed to load vdevs for '{pool}': {(vdevsQuery.error as Error).message}
      </div>
    );
  }

  const data = vdevsQuery.data;
  if (!data) return null;

  return (
    <>
      <div className="page-header">
        <div>
          <h2>Vdev Topology &amp; Pool Config</h2>
          <p className="page-subtitle mono">
            Pool {data.pool} · GUID {data.guid}
            {highlightVdev !== null ? ` · Highlighting vdev ${highlightVdev}` : ''}
          </p>
        </div>
      </div>

      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Network size={16} style={{ color: 'var(--accent)' }} />
            <span>Vdev Hierarchy</span>
          </h3>
        </div>

        {data.root ? (
          <VdevTopologyTree
            node={data.root}
            poolName={data.pool}
            highlightVdevId={highlightVdev}
          />
        ) : (
          <div className="empty-state">No root vdev available.</div>
        )}

        {data.spares.length > 0 && (
          <div style={{ marginTop: 18 }}>
            <div className="sidebar-section-title">Hot Spares</div>
            {data.spares.map((sp) => (
              <VdevTopologyTree key={sp.guid} node={sp} poolName={data.pool} />
            ))}
          </div>
        )}

        {data.l2cache.length > 0 && (
          <div style={{ marginTop: 18 }}>
            <div className="sidebar-section-title">L2ARC Cache Devices</div>
            {data.l2cache.map((c) => (
              <VdevTopologyTree key={c.guid} node={c} poolName={data.pool} />
            ))}
          </div>
        )}
      </div>

      <div className="card">
        <div className="card-header">
          <h3 className="card-title">Full Pool Config Nvlist (zdb -C)</h3>
        </div>
        <NvlistTree data={data.config} defaultExpandDepth={3} />
      </div>
    </>
  );
}
