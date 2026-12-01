import { useState } from 'react';
import { Link, useParams } from 'react-router-dom';
import {
  Bookmark,
  Camera,
  ChevronDown,
  ChevronRight,
  Cpu,
  Folder,
  HardDrive,
} from 'lucide-react';
import { usePoolDatasets } from '../api/client';
import type { DslDirNode } from '../api/types';

interface DatasetSidebarTreeProps {
  pool: string;
}

function DirTreeBranch({
  pool,
  node,
  activeObjsetId,
  showInternal,
  depth,
}: {
  pool: string;
  node: DslDirNode;
  activeObjsetId: string | undefined;
  showInternal: boolean;
  depth: number;
}) {
  const [expanded, setExpanded] = useState(depth < 2);

  if (node.is_internal && !showInternal) {
    return null;
  }

  const visibleChildren = node.children.filter((c) => showInternal || !c.is_internal);
  const hasChildren =
    visibleChildren.length > 0 || node.snapshots.length > 0 || node.bookmarks.length > 0;
  const head = node.head_dataset;
  const headHasObjset = Boolean(head?.has_objset);
  const isHeadActive = headHasObjset && head != null && activeObjsetId === head.id;
  const isZvol = head?.objset_type === 'ZVOL';

  const targetUrl =
    head && head.has_objset
      ? `/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(head.id)}`
      : `/pools/${encodeURIComponent(pool)}/objsets/0/objects/${encodeURIComponent(node.id)}`;

  return (
    <div>
      <div
        className={`ds-tree-row ${isHeadActive ? 'active' : ''}`}
        style={{ paddingLeft: 6 + depth * 12 }}
      >
        <button
          type="button"
          className="ds-tree-toggle"
          onClick={() => setExpanded((v) => !v)}
          style={{ visibility: hasChildren ? 'visible' : 'hidden' }}
          aria-label={expanded ? 'Collapse' : 'Expand'}
        >
          {expanded ? <ChevronDown size={12} /> : <ChevronRight size={12} />}
        </button>

        <Link to={targetUrl} className="ds-tree-link" title={node.full_name}>
          {isZvol ? (
            <HardDrive size={13} style={{ color: 'var(--purple)', flexShrink: 0 }} />
          ) : (
            <Folder
              size={13}
              style={{
                color: node.is_internal ? 'var(--text-muted)' : 'var(--accent)',
                flexShrink: 0,
              }}
            />
          )}
          <span className="ds-tree-name mono">{node.name}</span>
          {head && (
            <span className="ds-tree-meta mono">
              {head.has_objset ? head.objset_type : 'MOS'}
            </span>
          )}
        </Link>
      </div>

      {expanded && hasChildren && (
        <div>
          {node.snapshots.map((snap) => {
            const isSnapActive = snap.has_objset && activeObjsetId === snap.id;
            const snapUrl = snap.has_objset
              ? `/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(snap.id)}`
              : `/pools/${encodeURIComponent(pool)}/objsets/0/objects/${encodeURIComponent(snap.id)}`;
            return (
              <div
                key={snap.id}
                className={`ds-tree-row ${isSnapActive ? 'active' : ''}`}
                style={{ paddingLeft: 18 + (depth + 1) * 12 }}
              >
                <Link
                  to={snapUrl}
                  className="ds-tree-link"
                  title={
                    snap.has_objset
                      ? snap.name
                      : `${snap.name} (internal MOS dataset — no objset)`
                  }
                >
                  <Camera size={12} style={{ color: 'var(--warning)', flexShrink: 0 }} />
                  <span className="ds-tree-name mono">@{snap.short_name}</span>
                  <span className="ds-tree-meta mono">
                    {snap.has_objset ? `#${snap.id}` : 'MOS'}
                  </span>
                </Link>
              </div>
            );
          })}

          {node.bookmarks.map((bm) => (
            <div
              key={bm.full_name}
              className="ds-tree-row"
              style={{ paddingLeft: 18 + (depth + 1) * 12, opacity: 0.8 }}
            >
              <Link
                to={`/pools/${encodeURIComponent(pool)}/datasets`}
                className="ds-tree-link"
                title={bm.full_name}
              >
                <Bookmark size={12} style={{ color: 'var(--success)', flexShrink: 0 }} />
                <span className="ds-tree-name mono">#{bm.name}</span>
              </Link>
            </div>
          ))}

          {visibleChildren.map((child) => (
            <DirTreeBranch
              key={child.id}
              pool={pool}
              node={child}
              activeObjsetId={activeObjsetId}
              showInternal={showInternal}
              depth={depth + 1}
            />
          ))}
        </div>
      )}
    </div>
  );
}

export function DatasetSidebarTree({ pool }: DatasetSidebarTreeProps) {
  const { objsetId } = useParams<{ objsetId?: string }>();
  const [showInternal, setShowInternal] = useState(false);
  const datasetsQuery = usePoolDatasets(pool);

  const mos = datasetsQuery.data?.mos;
  const rootDir = datasetsQuery.data?.root_dir;

  return (
    <div>
      <div className="sidebar-section-title">
        <span>MOS &amp; Datasets</span>
        <button
          type="button"
          className="btn btn-sm"
          style={{ padding: '1px 6px', fontSize: 10 }}
          onClick={() => setShowInternal((v) => !v)}
          title="Toggle internal $MOS / $FREE / $ORIGIN DSL dirs"
        >
          {showInternal ? 'Hide $' : 'Show $'}
        </button>
      </div>

      {datasetsQuery.isLoading && (
        <div style={{ color: 'var(--text-muted)', fontSize: 12, padding: '4px 2px' }}>
          Loading DSL tree…
        </div>
      )}

      {datasetsQuery.error && (
        <div style={{ color: 'var(--danger)', fontSize: 11.5, padding: '4px 2px' }}>
          Failed to load datasets
        </div>
      )}

      {datasetsQuery.data && (
        <div className="ds-tree">
          {/* Instant jump to MOS (Objset 0) */}
          <div className={`ds-tree-row ${objsetId === '0' ? 'active' : ''}`} style={{ paddingLeft: 6 }}>
            <Link
              to={`/pools/${encodeURIComponent(pool)}/objsets/0`}
              className="ds-tree-link"
              title="Meta Object Set (Objset 0)"
            >
              <Cpu size={13} style={{ color: 'var(--success)', flexShrink: 0 }} />
              <span className="ds-tree-name mono" style={{ fontWeight: 600 }}>
                MOS (objset 0)
              </span>
              {mos && (
                <span className="ds-tree-meta mono">{mos.used_objects} obj</span>
              )}
            </Link>
          </div>

          {rootDir && (
            <DirTreeBranch
              pool={pool}
              node={rootDir}
              activeObjsetId={objsetId}
              showInternal={showInternal}
              depth={0}
            />
          )}
        </div>
      )}
    </div>
  );
}
