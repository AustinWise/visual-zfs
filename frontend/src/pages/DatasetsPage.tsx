import { useMemo, useState } from 'react';
import { Link, useParams } from 'react-router-dom';
import {
  ArrowRight,
  Bookmark,
  Camera,
  CheckCircle2,
  Cpu,
  Folder,
  FolderTree,
  GitBranch,
  HardDrive,
  ShieldCheck,
} from 'lucide-react';
import { formatBytes, formatUtcTimestamp, usePoolDatasets } from '../api/client';
import type { DslDirNode } from '../api/types';
import { BlkptrCard } from '../components/BlkptrCard';
import { ObjectLink, ObjsetLink } from '../components/ObjectLink';

function DslDirCard({
  pool,
  node,
  showInternal,
}: {
  pool: string;
  node: DslDirNode;
  showInternal: boolean;
}) {
  if (node.is_internal && !showInternal) return null;

  const head = node.head_dataset;
  const visibleChildren = node.children.filter((c) => showInternal || !c.is_internal);

  return (
    <div>
      <div className="vdev-node">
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
            {head?.objset_type === 'ZVOL' ? (
              <HardDrive size={15} style={{ color: 'var(--purple)' }} />
            ) : (
              <Folder
                size={15}
                style={{ color: node.is_internal ? 'var(--text-muted)' : 'var(--accent)' }}
              />
            )}
            <span className="mono" style={{ fontWeight: 700, fontSize: 13.5 }}>
              {node.full_name}
            </span>
            {head && (
              <span
                className={`badge ${
                  head.objset_type === 'ZPL'
                    ? 'badge-info'
                    : head.objset_type === 'ZVOL'
                      ? 'badge-purple'
                      : 'badge-neutral'
                }`}
              >
                {head.objset_type}
              </span>
            )}
            {node.is_internal && <span className="badge badge-neutral">INTERNAL</span>}
            {head?.encrypted && <span className="badge badge-danger">ENCRYPTED</span>}
            {head?.inconsistent && <span className="badge badge-warning">INCONSISTENT</span>}
            {node.origin_name && (
              <span className="badge badge-warning">
                <GitBranch size={11} />
                clone of {node.origin_name}
              </span>
            )}
          </div>

          <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
            <ObjectLink pool={pool} objsetId="0" objId={node.id} label={`dsl_dir #${node.id}`} />
            {head && (
              <>
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={head.id}
                  label={`dsl_dataset #${head.id}`}
                />
                {head.has_objset ? (
                  <Link
                    to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(head.id)}`}
                    className="btn btn-primary btn-sm"
                    style={{ textDecoration: 'none' }}
                  >
                    <span>Browse Objset ({head.used_objects} obj)</span>
                    <ArrowRight size={12} />
                  </Link>
                ) : (
                  <span
                    className="badge badge-neutral"
                    title="Internal $ORIGIN DSL dataset has no on-disk objset; inspect via MOS dsl_dataset dnode"
                  >
                    No Objset (MOS only)
                  </span>
                )}
              </>
            )}
          </div>
        </div>

        {/* Metadata */}
        <div
          className="mono"
          style={{
            display: 'flex',
            gap: 14,
            flexWrap: 'wrap',
            marginTop: 8,
            fontSize: 12,
            color: 'var(--text-secondary)',
          }}
        >
          <span>
            used: <strong style={{ color: 'var(--text-primary)' }}>{formatBytes(node.used_bytes)}</strong>
          </span>
          {head && (
            <>
              <span>
                referenced:{' '}
                <strong style={{ color: 'var(--text-primary)' }}>
                  {formatBytes(head.referenced_bytes)}
                </strong>
              </span>
              <span>cr_txg: {head.creation_txg}</span>
              <span>guid: {head.guid}</span>
            </>
          )}
          {node.quota !== '0' && <span>quota: {formatBytes(node.quota)}</span>}
          {node.reserved !== '0' && <span>reserved: {formatBytes(node.reserved)}</span>}
        </div>

        {/* MOS internal object pointers */}
        <div
          style={{
            display: 'flex',
            gap: 6,
            flexWrap: 'wrap',
            alignItems: 'center',
            marginTop: 8,
            fontSize: 11.5,
          }}
        >
          <span style={{ color: 'var(--text-muted)' }}>MOS refs:</span>
          {node.child_dir_zapobj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={node.child_dir_zapobj}
              label={`child_map #${node.child_dir_zapobj}`}
            />
          )}
          {node.props_zapobj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={node.props_zapobj}
              label={`props #${node.props_zapobj}`}
            />
          )}
          {head && head.snapnames_zapobj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={head.snapnames_zapobj}
              label={`snapmap #${head.snapnames_zapobj}`}
            />
          )}
          {head && head.deadlist_obj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={head.deadlist_obj}
              label={`deadlist #${head.deadlist_obj}`}
            />
          )}
          {node.origin_obj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={node.origin_obj}
              label={`origin #${node.origin_obj}`}
            />
          )}
          {node.clones.map((cl) => (
            <ObjsetLink key={cl.id} pool={pool} objsetId={cl.id} label={`clone ${cl.name}`} />
          ))}
        </div>

        {/* Snapshots */}
        {node.snapshots.length > 0 && (
          <div style={{ marginTop: 10, paddingTop: 8, borderTop: '1px solid var(--border)' }}>
            <div className="metric-label" style={{ display: 'flex', alignItems: 'center', gap: 5 }}>
              <Camera size={12} style={{ color: 'var(--warning)' }} />
              <span>Snapshots ({node.snapshots.length})</span>
            </div>
            <div style={{ display: 'flex', flexDirection: 'column', gap: 6 }}>
              {node.snapshots.map((snap) => (
                <div
                  key={snap.id}
                  style={{
                    display: 'flex',
                    alignItems: 'center',
                    justifyContent: 'space-between',
                    gap: 8,
                    flexWrap: 'wrap',
                    padding: '6px 10px',
                    borderRadius: 6,
                    background: 'var(--bg-surface)',
                    border: '1px solid var(--border)',
                    fontSize: 12,
                  }}
                >
                  <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                    <span className="mono" style={{ fontWeight: 600, color: 'var(--warning)' }}>
                      @{snap.short_name}
                    </span>
                    <span className="badge badge-neutral">{snap.objset_type}</span>
                    <span className="mono" style={{ color: 'var(--text-secondary)' }}>
                      cr_txg {snap.creation_txg} · ref {formatBytes(snap.referenced_bytes)} · uniq{' '}
                      {formatBytes(snap.unique_bytes)} · {snap.used_objects} obj
                    </span>
                    <span className="mono" style={{ color: 'var(--text-muted)', fontSize: 11 }}>
                      {formatUtcTimestamp(snap.creation_time)}
                    </span>
                  </div>
                  <div style={{ display: 'flex', gap: 6, alignItems: 'center' }}>
                    <ObjectLink
                      pool={pool}
                      objsetId="0"
                      objId={snap.id}
                      label={`MOS #${snap.id}`}
                    />
                    {snap.has_objset ? (
                      <ObjsetLink
                        pool={pool}
                        objsetId={snap.id}
                        label={`Open Snapshot`}
                      />
                    ) : (
                      <span
                        className="badge badge-neutral"
                        title="Internal $ORIGIN snapshot has no on-disk objset; inspect via MOS dnode"
                      >
                        No Objset
                      </span>
                    )}
                  </div>
                </div>
              ))}
            </div>
          </div>
        )}

        {/* Bookmarks */}
        {node.bookmarks.length > 0 && (
          <div style={{ marginTop: 10, paddingTop: 8, borderTop: '1px solid var(--border)' }}>
            <div className="metric-label" style={{ display: 'flex', alignItems: 'center', gap: 5 }}>
              <Bookmark size={12} style={{ color: 'var(--success)' }} />
              <span>Bookmarks ({node.bookmarks.length})</span>
            </div>
            <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
              {node.bookmarks.map((bm) => (
                <div
                  key={bm.full_name}
                  className="mono"
                  style={{
                    display: 'flex',
                    alignItems: 'center',
                    gap: 10,
                    flexWrap: 'wrap',
                    padding: '5px 10px',
                    borderRadius: 6,
                    background: 'var(--bg-surface)',
                    border: '1px solid var(--border)',
                    fontSize: 12,
                  }}
                >
                  <span style={{ color: 'var(--success)', fontWeight: 600 }}>#{bm.name}</span>
                  <span style={{ color: 'var(--text-secondary)' }}>
                    cr_txg {bm.creation_txg} · guid {bm.guid}
                  </span>
                  {bm.redaction_obj !== '0' && (
                    <ObjectLink
                      pool={pool}
                      objsetId="0"
                      objId={bm.redaction_obj}
                      label={`redaction_list #${bm.redaction_obj}`}
                    />
                  )}
                </div>
              ))}
            </div>
          </div>
        )}
      </div>

      {visibleChildren.length > 0 && (
        <div className="vdev-children">
          {visibleChildren.map((child) => (
            <DslDirCard
              key={child.id}
              pool={pool}
              node={child}
              showInternal={showInternal}
            />
          ))}
        </div>
      )}
    </div>
  );
}

export function DatasetsPage() {
  const { pool } = useParams<{ pool: string }>();
  const datasetsQuery = usePoolDatasets(pool);

  const [showInternal, setShowInternal] = useState(true);
  const [featureFilter, setFeatureFilter] = useState<'all' | 'active' | 'enabled' | 'disabled'>(
    'all'
  );
  const [featureSearch, setFeatureSearch] = useState('');

  const filteredFeatures = useMemo(() => {
    const feats = datasetsQuery.data?.features ?? [];
    const q = featureSearch.trim().toLowerCase();
    return feats.filter((f) => {
      if (featureFilter !== 'all' && f.state !== featureFilter) return false;
      if (
        q &&
        !f.name.toLowerCase().includes(q) &&
        !f.guid.toLowerCase().includes(q) &&
        !f.description.toLowerCase().includes(q)
      ) {
        return false;
      }
      return true;
    });
  }, [datasetsQuery.data?.features, featureFilter, featureSearch]);

  const featureCounts = useMemo(() => {
    const feats = datasetsQuery.data?.features ?? [];
    return {
      total: feats.length,
      active: feats.filter((f) => f.state === 'active').length,
      enabled: feats.filter((f) => f.state === 'enabled').length,
      disabled: feats.filter((f) => f.state === 'disabled').length,
    };
  }, [datasetsQuery.data?.features]);

  if (datasetsQuery.isLoading) {
    return <div className="card empty-state">Loading MOS, DSL hierarchy, and features for {pool}…</div>;
  }

  if (datasetsQuery.error) {
    return (
      <div className="error-banner">
        Failed to load datasets for '{pool}': {(datasetsQuery.error as Error).message}
      </div>
    );
  }

  const data = datasetsQuery.data;
  if (!data || !pool) return null;

  return (
    <>
      <div className="page-header">
        <div>
          <h2>MOS, DSL Hierarchy &amp; Feature Flags</h2>
          <p className="page-subtitle mono">
            Pool {data.pool} · GUID {data.guid} · zdb -d / -dd
          </p>
        </div>
        <Link
          to={`/pools/${encodeURIComponent(pool)}/objsets/0`}
          className="btn btn-primary"
          style={{ textDecoration: 'none' }}
        >
          <Cpu size={14} />
          <span>Browse MOS (Objset 0)</span>
        </Link>
      </div>

      {/* MOS Summary */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Cpu size={16} style={{ color: 'var(--success)' }} />
            <span>Meta Object Set (MOS — Objset 0)</span>
          </h3>
          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap' }}>
            <ObjectLink pool={pool} objsetId="0" objId="1" label="Object Dir #1" />
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={data.mos.root_dir_obj}
              label={`Root dsl_dir #${data.mos.root_dir_obj}`}
            />
            {data.mos.mos_dir_obj !== '0' && (
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={data.mos.mos_dir_obj}
                label={`$MOS #${data.mos.mos_dir_obj}`}
              />
            )}
            {data.mos.free_dir_obj !== '0' && (
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={data.mos.free_dir_obj}
                label={`$FREE #${data.mos.free_dir_obj}`}
              />
            )}
            {data.mos.origin_snap_obj !== '0' && (
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={data.mos.origin_snap_obj}
                label={`$ORIGIN snap #${data.mos.origin_snap_obj}`}
              />
            )}
          </div>
        </div>

        <div className="metric-grid" style={{ marginBottom: 14 }}>
          <div className="metric-card">
            <div className="metric-label">MOS Objects</div>
            <div className="metric-value">{data.mos.used_objects}</div>
            <div className="metric-sub">objset ID 0 [META]</div>
          </div>
          <div className="metric-card">
            <div className="metric-label">MOS Used Space</div>
            <div className="metric-value">{formatBytes(data.mos.used_bytes)}</div>
            <div className="metric-sub">
              comp {formatBytes(data.mos.compressed_bytes)} / uncomp{' '}
              {formatBytes(data.mos.uncompressed_bytes)}
            </div>
          </div>
          <div className="metric-card">
            <div className="metric-label">Creation TXG</div>
            <div className="metric-value">{data.mos.creation_txg}</div>
          </div>
          <div className="metric-card">
            <div className="metric-label">Root DSL Dir</div>
            <div className="metric-value">
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={data.mos.root_dir_obj}
                label={`obj ${data.mos.root_dir_obj}`}
              />
            </div>
          </div>
        </div>

        <BlkptrCard
          bp={data.mos.rootbp}
          poolName={pool}
          title="MOS Root Block Pointer (os_rootbp)"
          objsetLink={{ pool, objsetId: '0', label: 'Browse MOS Objects' }}
        />
      </div>

      {/* DSL Hierarchy Tree */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <FolderTree size={16} style={{ color: 'var(--accent)' }} />
            <span>DSL Dataset &amp; Snapshot Hierarchy</span>
          </h3>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => setShowInternal((v) => !v)}
          >
            {showInternal ? 'Hide Internal ($MOS/$FREE/$ORIGIN)' : 'Show Internal Dirs'}
          </button>
        </div>

        {data.root_dir ? (
          <DslDirCard pool={pool} node={data.root_dir} showInternal={showInternal} />
        ) : (
          <div className="empty-state">No root DSL directory available.</div>
        )}
      </div>

      {/* Pool Feature Flags */}
      <div className="card">
        <div className="card-header" style={{ flexWrap: 'wrap' }}>
          <h3 className="card-title">
            <ShieldCheck size={16} style={{ color: 'var(--success)' }} />
            <span>Pool Feature Flags</span>
          </h3>
          <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
            <div style={{ display: 'flex', gap: 4 }}>
              {(
                [
                  ['all', `All (${featureCounts.total})`],
                  ['active', `Active (${featureCounts.active})`],
                  ['enabled', `Enabled (${featureCounts.enabled})`],
                  ['disabled', `Disabled (${featureCounts.disabled})`],
                ] as const
              ).map(([key, label]) => (
                <button
                  key={key}
                  type="button"
                  className={`tab-btn ${featureFilter === key ? 'active' : ''}`}
                  style={{ padding: '4px 10px', fontSize: 12 }}
                  onClick={() => setFeatureFilter(key)}
                >
                  {label}
                </button>
              ))}
            </div>
            <input
              className="input"
              placeholder="Filter features…"
              value={featureSearch}
              onChange={(e) => setFeatureSearch(e.target.value)}
              style={{ width: 200, padding: '5px 8px', fontSize: 12 }}
            />
          </div>
        </div>

        <div className="table-wrap" style={{ maxHeight: 460, overflowY: 'auto' }}>
          <table>
            <thead>
              <tr>
                <th>Feature</th>
                <th>State</th>
                <th>Refcount</th>
                <th>Enabled TXG</th>
                <th>Flags</th>
                <th>Description</th>
              </tr>
            </thead>
            <tbody>
              {filteredFeatures.map((feat) => (
                <tr key={feat.guid}>
                  <td className="mono">
                    <div style={{ fontWeight: 600 }}>{feat.name}</div>
                    <div style={{ fontSize: 11, color: 'var(--text-muted)' }}>{feat.guid}</div>
                  </td>
                  <td>
                    {feat.state === 'active' ? (
                      <span className="badge badge-success">
                        <CheckCircle2 size={11} /> active
                      </span>
                    ) : feat.state === 'enabled' ? (
                      <span className="badge badge-info">enabled</span>
                    ) : (
                      <span className="badge badge-neutral">disabled</span>
                    )}
                  </td>
                  <td className="mono">{feat.refcount ?? '—'}</td>
                  <td className="mono">{feat.enabled_txg ?? '—'}</td>
                  <td>
                    <div style={{ display: 'flex', gap: 4, flexWrap: 'wrap' }}>
                      {feat.readonly_compat && (
                        <span className="badge badge-neutral" style={{ fontSize: 10 }}>
                          ro_compat
                        </span>
                      )}
                      {feat.mos && (
                        <span className="badge badge-purple" style={{ fontSize: 10 }}>
                          mos
                        </span>
                      )}
                      {feat.per_dataset && (
                        <span className="badge badge-info" style={{ fontSize: 10 }}>
                          per_dataset
                        </span>
                      )}
                    </div>
                  </td>
                  <td style={{ fontSize: 12.5, color: 'var(--text-secondary)' }}>
                    {feat.description}
                  </td>
                </tr>
              ))}
              {filteredFeatures.length === 0 && (
                <tr>
                  <td colSpan={6} className="empty-state">
                    No features match the current filter.
                  </td>
                </tr>
              )}
            </tbody>
          </table>
        </div>
      </div>
    </>
  );
}
