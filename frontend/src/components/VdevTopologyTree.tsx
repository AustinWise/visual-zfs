import { Link } from 'react-router-dom';
import { Disc, Grid2x2, HardDrive, Layers, Server, Tag } from 'lucide-react';
import type { VdevNode } from '../api/types';
import { formatBytes } from '../api/client';

interface VdevTopologyTreeProps {
  node: VdevNode;
  poolName: string;
  highlightVdevId?: string | null;
}

function stateBadgeClass(stateName: string): string {
  switch (stateName) {
    case 'HEALTHY':
      return 'badge-success';
    case 'DEGRADED':
      return 'badge-warning';
    case 'FAULTED':
    case 'REMOVED':
    case 'CANT_OPEN':
      return 'badge-danger';
    default:
      return 'badge-neutral';
  }
}

function vdevIcon(type: string, isLeaf: boolean) {
  if (type === 'root') return <Server size={15} style={{ color: 'var(--accent)' }} />;
  if (isLeaf) return <HardDrive size={15} style={{ color: 'var(--success)' }} />;
  if (type === 'mirror' || type.startsWith('raidz') || type.startsWith('draid')) {
    return <Layers size={15} style={{ color: 'var(--purple)' }} />;
  }
  return <Disc size={15} style={{ color: 'var(--accent)' }} />;
}

export function VdevTopologyTree({ node, poolName, highlightVdevId }: VdevTopologyTreeProps) {
  const isHighlighted =
    highlightVdevId !== null &&
    highlightVdevId !== undefined &&
    node.id === highlightVdevId &&
    node.type !== 'root';

  const allocNum = Number(node.alloc);
  const spaceNum = Number(node.space);
  const pct =
    Number.isFinite(allocNum) && Number.isFinite(spaceNum) && spaceNum > 0
      ? Math.min(100, (allocNum / spaceNum) * 100)
      : null;

  return (
    <div>
      <div className={`vdev-node ${isHighlighted ? 'highlighted' : ''}`}>
        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'space-between',
            gap: 12,
            flexWrap: 'wrap',
          }}
        >
          <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
            {vdevIcon(node.type, node.is_leaf)}
            <span className="mono" style={{ fontWeight: 700, fontSize: 13.5 }}>
              {node.type}[{node.id}]
            </span>
            <span className={`badge ${stateBadgeClass(node.state_name)}`}>
              {node.state_name}
            </span>
            {node.role !== 'root' && node.role !== 'data' && (
              <span className="badge badge-purple">{node.role.toUpperCase()}</span>
            )}
            {node.is_log && <span className="badge badge-warning">LOG</span>}
            {node.is_spare && <span className="badge badge-info">SPARE</span>}
            {node.is_l2cache && <span className="badge badge-info">L2CACHE</span>}
            {node.ashift > 0 && (
              <span className="badge badge-neutral">
                ashift={node.ashift} ({1 << node.ashift}B)
              </span>
            )}
          </div>

          <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
            {node.metaslab_count !== '0' && node.type !== 'root' && (
              <Link
                to={`/pools/${encodeURIComponent(poolName)}/vdevs/${encodeURIComponent(node.id)}/metaslabs`}
                className="btn btn-sm"
                style={{ textDecoration: 'none' }}
              >
                <Grid2x2 size={12} />
                <span>Metaslabs ({node.metaslab_count})</span>
              </Link>
            )}
            {node.is_leaf && node.path && (
              <Link
                to={`/pools/${encodeURIComponent(poolName)}/labels?path=${encodeURIComponent(node.path)}`}
                className="btn btn-sm"
                style={{ textDecoration: 'none' }}
              >
                <Tag size={12} />
                <span>Inspect Labels (L0–L3)</span>
              </Link>
            )}
          </div>
        </div>

        {/* Metadata row */}
        <div
          className="mono"
          style={{
            display: 'flex',
            gap: 16,
            flexWrap: 'wrap',
            marginTop: 8,
            fontSize: 12,
            color: 'var(--text-secondary)',
          }}
        >
          <span>
            GUID: <strong style={{ color: 'var(--text-primary)' }}>{node.guid}</strong> ({node.guid_hex})
          </span>
          {node.path && (
            <span>
              Path: <strong style={{ color: 'var(--text-primary)' }}>{node.path}</strong>
            </span>
          )}
          {node.asize !== '0' && (
            <span>
              asize: <strong style={{ color: 'var(--text-primary)' }}>{formatBytes(node.asize)}</strong> ({node.asize})
            </span>
          )}
          {node.create_txg !== '0' && <span>create_txg: {node.create_txg}</span>}
          {node.metaslab_array !== '0' && (
            <span>
              metaslabs: {node.metaslab_count} (array{' '}
              <Link
                to={`/pools/${encodeURIComponent(poolName)}/objsets/0/objects/${encodeURIComponent(node.metaslab_array)}`}
              >
                obj {node.metaslab_array}
              </Link>
              , shift {node.metaslab_shift})
            </span>
          )}
          {node.root_zap !== '0' && (
            <span>
              root_zap:{' '}
              <Link
                to={`/pools/${encodeURIComponent(poolName)}/objsets/0/objects/${encodeURIComponent(node.root_zap)}`}
              >
                {node.root_zap}
              </Link>
            </span>
          )}
          {node.top_zap !== '0' && (
            <span>
              top_zap:{' '}
              <Link
                to={`/pools/${encodeURIComponent(poolName)}/objsets/0/objects/${encodeURIComponent(node.top_zap)}`}
              >
                {node.top_zap}
              </Link>
            </span>
          )}
          {node.leaf_zap !== '0' && (
            <span>
              leaf_zap:{' '}
              <Link
                to={`/pools/${encodeURIComponent(poolName)}/objsets/0/objects/${encodeURIComponent(node.leaf_zap)}`}
              >
                {node.leaf_zap}
              </Link>
            </span>
          )}
          <span>
            errors R/W/C: {node.read_errors}/{node.write_errors}/{node.checksum_errors}
          </span>
        </div>

        {/* Allocation bar */}
        {pct !== null && (
          <div style={{ marginTop: 8 }}>
            <div
              style={{
                display: 'flex',
                justifyContent: 'space-between',
                fontSize: 11,
                color: 'var(--text-muted)',
                marginBottom: 3,
              }}
            >
              <span>
                Allocated: {formatBytes(node.alloc)} / {formatBytes(node.space)}
              </span>
              <span className="mono">{pct.toFixed(1)}%</span>
            </div>
            <div
              style={{
                height: 5,
                borderRadius: 999,
                background: 'var(--bg-canvas)',
                overflow: 'hidden',
              }}
            >
              <div
                style={{
                  width: `${pct}%`,
                  height: '100%',
                  background: pct > 85 ? 'var(--warning)' : 'var(--accent)',
                }}
              />
            </div>
          </div>
        )}
      </div>

      {node.children.length > 0 && (
        <div className="vdev-children">
          {node.children.map((child) => (
            <VdevTopologyTree
              key={`${child.type}-${child.id}-${child.guid}`}
              node={child}
              poolName={poolName}
              highlightVdevId={highlightVdevId}
            />
          ))}
        </div>
      )}
    </div>
  );
}
