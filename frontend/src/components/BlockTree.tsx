import { useState } from 'react';
import {
  AlertTriangle,
  Binary,
  ChevronDown,
  ChevronRight,
  GitBranch,
  Layers,
  X,
} from 'lucide-react';
import {
  buildObjectBlockInspectUrl,
  formatBytes,
  useBlockRead,
  useObjectBlocks,
} from '../api/client';
import type { BlockTreeEntry } from '../api/types';
import { BlockInspectorPanel } from './BlockInspectorPanel';
import { DvaLink } from './DvaLink';

interface SelectedBlockTarget {
  level: number;
  blkid: string;
  isSpill?: boolean;
  label: string;
}

interface BlockTreeProps {
  pool: string;
  objsetId: string;
  objId: string;
}

function BlockTreeChildren({
  pool,
  objsetId,
  objId,
  parentLevel,
  parentBlkid,
  depth,
  includeHoles,
  onSelectBlock,
}: {
  pool: string;
  objsetId: string;
  objId: string;
  parentLevel: number;
  parentBlkid: string;
  depth: number;
  includeHoles: boolean;
  onSelectBlock: (target: SelectedBlockTarget) => void;
}) {
  const [slotOffset, setSlotOffset] = useState(0);
  const query = useObjectBlocks(pool, objsetId, objId, {
    level: parentLevel,
    blkid: parentBlkid,
    offset: slotOffset,
    limit: 128,
    includeHoles,
  });

  if (query.isLoading) {
    return (
      <div
        className="mono"
        style={{
          padding: '6px 12px',
          marginLeft: depth * 20,
          fontSize: 12,
          color: 'var(--text-muted)',
        }}
      >
        Loading L{parentLevel - 1} children of blkid {parentBlkid}…
      </div>
    );
  }

  if (query.error) {
    return (
      <div className="error-banner" style={{ marginLeft: depth * 20, marginTop: 4, padding: '8px 10px' }}>
        Failed to expand L{parentLevel} blkid {parentBlkid}: {(query.error as Error).message}
      </div>
    );
  }

  const data = query.data;
  if (!data) return null;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
      {data.fill_mismatch && (
        <div
          className="mono"
          style={{
            marginLeft: depth * 20,
            padding: '5px 10px',
            borderRadius: 6,
            background: 'var(--danger-soft)',
            color: 'var(--danger)',
            fontSize: 11.5,
            display: 'inline-flex',
            alignItems: 'center',
            gap: 6,
          }}
        >
          <AlertTriangle size={13} />
          <span>
            Fill count mismatch! Children sum={data.fill_sum}, parent fill={data.parent?.bp.fill}
          </span>
        </div>
      )}

      {data.entries.map((entry) => (
        <BlockTreeNodeRow
          key={`${entry.level}-${entry.blkid}`}
          pool={pool}
          objsetId={objsetId}
          objId={objId}
          entry={entry}
          depth={depth}
          includeHoles={includeHoles}
          onSelectBlock={onSelectBlock}
        />
      ))}

      {data.entries.length === 0 && (
        <div
          className="mono"
          style={{
            marginLeft: depth * 20,
            padding: '4px 10px',
            fontSize: 11.5,
            color: 'var(--text-muted)',
          }}
        >
          No non-empty child pointers in this window ({data.total_slots} total slots).
        </div>
      )}

      {(slotOffset > 0 || data.has_more) && (
        <div
          style={{
            marginLeft: depth * 20,
            display: 'flex',
            alignItems: 'center',
            gap: 8,
            padding: '4px 0',
          }}
        >
          <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
            Showing slots from {slotOffset} ({data.non_empty_slots} non-empty / {data.total_slots}{' '}
            total)
          </span>
          {slotOffset > 0 && (
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => setSlotOffset(0)}
            >
              Reset
            </button>
          )}
          {data.has_more && data.next_offset !== null && (
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => setSlotOffset(data.next_offset!)}
            >
              Next slots (from {data.next_offset}) →
            </button>
          )}
        </div>
      )}
    </div>
  );
}

function BlockTreeNodeRow({
  pool,
  objsetId,
  objId,
  entry,
  depth,
  includeHoles,
  onSelectBlock,
}: {
  pool: string;
  objsetId: string;
  objId: string;
  entry: BlockTreeEntry;
  depth: number;
  includeHoles: boolean;
  onSelectBlock: (target: SelectedBlockTarget) => void;
}) {
  const [expanded, setExpanded] = useState(false);
  const bp = entry.bp;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 4 }}>
      <div
        className={`block-tree-row ${bp.is_hole ? 'block-tree-hole' : ''}`}
        style={{ marginLeft: depth * 20 }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, minWidth: 0, flexWrap: 'wrap' }}>
          {entry.has_children ? (
            <button
              type="button"
              className="btn btn-sm"
              style={{ padding: '2px 5px' }}
              onClick={() => setExpanded((v) => !v)}
              title={expanded ? 'Collapse children' : `Expand L${entry.level - 1} children`}
            >
              {expanded ? <ChevronDown size={13} /> : <ChevronRight size={13} />}
            </button>
          ) : (
            <span style={{ width: 25, display: 'inline-block' }} />
          )}

          <span className={`badge ${entry.level > 0 ? 'badge-purple' : 'badge-info'}`}>
            L{entry.level}
          </span>

          <span className="mono" style={{ fontSize: 12, fontWeight: 600 }} title={`blkid ${entry.blkid}, slot ${entry.index}`}>
            {entry.logical_offset_hex}
          </span>

          <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
            blkid {entry.blkid}
          </span>

          {bp.is_hole ? (
            <span className="badge badge-warning">
              HOLE {bp.logical_birth !== '0' ? `B=${bp.logical_birth}` : '(zero)'}
            </span>
          ) : bp.is_embedded ? (
            <span className="badge badge-purple">
              EMBEDDED {bp.lsize}L/{bp.psize}P ({bp.compress_name})
            </span>
          ) : (
            <>
              <div style={{ display: 'inline-flex', gap: 6, flexWrap: 'wrap' }}>
                {bp.dvas.map((dva, idx) => (
                  <DvaLink
                    key={idx}
                    dva={dva}
                    index={bp.dvas.length > 1 ? idx : undefined}
                    onInspectDva={() =>
                      onSelectBlock({
                        level: entry.level,
                        blkid: entry.blkid,
                        label: `L${entry.level} blkid ${entry.blkid} (${entry.logical_offset_hex})`,
                      })
                    }
                  />
                ))}
              </div>
              <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-secondary)' }}>
                {formatBytes(bp.lsize)}L/{formatBytes(bp.psize)}P · {bp.compress_name} ·{' '}
                {bp.checksum_name} · F={bp.fill} · B={bp.logical_birth}
              </span>
              {bp.is_gang && <span className="badge badge-warning">GANG</span>}
              {bp.is_encrypted && <span className="badge badge-danger">ENC</span>}
            </>
          )}
        </div>

        <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexShrink: 0 }}>
          {!bp.is_hole && (
            <button
              type="button"
              className="btn btn-sm"
              onClick={() =>
                onSelectBlock({
                  level: entry.level,
                  blkid: entry.blkid,
                  label: `L${entry.level} blkid ${entry.blkid} (${entry.logical_offset_hex})`,
                })
              }
            >
              <Binary size={12} />
              <span>Inspect</span>
            </button>
          )}
        </div>
      </div>

      {expanded && entry.has_children && (
        <BlockTreeChildren
          pool={pool}
          objsetId={objsetId}
          objId={objId}
          parentLevel={entry.level}
          parentBlkid={entry.blkid}
          depth={depth + 1}
          includeHoles={includeHoles}
          onSelectBlock={onSelectBlock}
        />
      )}
    </div>
  );
}

export function BlockTree({ pool, objsetId, objId }: BlockTreeProps) {
  const [includeHoles, setIncludeHoles] = useState(false);
  const [selected, setSelected] = useState<SelectedBlockTarget | null>(null);
  const [viewOffset, setViewOffset] = useState(0);

  const rootQuery = useObjectBlocks(pool, objsetId, objId, {
    includeHoles,
  });

  const readReq = selected
    ? {
        objset_id: objsetId,
        object_id: objId,
        level: selected.level,
        blkid: selected.blkid,
        is_spill: Boolean(selected.isSpill),
        parse_indirect: selected.level > 0,
        view_offset: String(viewOffset),
        view_len: 65536,
      }
    : null;

  const blockReadQuery = useBlockRead(pool, readReq);

  const handleSelectBlock = (target: SelectedBlockTarget) => {
    setViewOffset(0);
    setSelected(target);
  };

  return (
    <div className="card">
      <div className="card-header" style={{ flexWrap: 'wrap' }}>
        <h3 className="card-title">
          <GitBranch size={16} style={{ color: 'var(--accent)' }} />
          <span>Interactive Block Tree (zdb -ddddd)</span>
          {rootQuery.data && (
            <span className="badge badge-neutral">
              {rootQuery.data.nlevels} level{rootQuery.data.nlevels === 1 ? '' : 's'} · epb=
              {rootQuery.data.epb} · maxblkid={rootQuery.data.max_blkid}
            </span>
          )}
        </h3>

        <label
          style={{
            display: 'inline-flex',
            alignItems: 'center',
            gap: 6,
            fontSize: 12,
            color: 'var(--text-secondary)',
            cursor: 'pointer',
          }}
        >
          <input
            type="checkbox"
            checked={includeHoles}
            onChange={(e) => setIncludeHoles(e.target.checked)}
          />
          <span>Show zero holes</span>
        </label>
      </div>

      {rootQuery.isLoading && (
        <div className="empty-state" style={{ padding: '20px 12px' }}>
          Loading root block pointers…
        </div>
      )}

      {rootQuery.error && (
        <div className="error-banner">
          Failed to load block tree: {(rootQuery.error as Error).message}
        </div>
      )}

      {rootQuery.data && (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 6 }}>
          {rootQuery.data.entries.map((entry) => (
            <BlockTreeNodeRow
              key={`${entry.level}-${entry.blkid}`}
              pool={pool}
              objsetId={objsetId}
              objId={objId}
              entry={entry}
              depth={0}
              includeHoles={includeHoles}
              onSelectBlock={handleSelectBlock}
            />
          ))}

          {rootQuery.data.spill_blkptr && (
            <div className="block-tree-row">
              <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                <span style={{ width: 25, display: 'inline-block' }} />
                <span className="badge badge-purple">SPILL</span>
                <span className="mono" style={{ fontSize: 12 }}>
                  dn_spill · {formatBytes(rootQuery.data.spill_blkptr.lsize)}L/
                  {formatBytes(rootQuery.data.spill_blkptr.psize)}P ·{' '}
                  {rootQuery.data.spill_blkptr.compress_name}
                </span>
              </div>
              {!rootQuery.data.spill_blkptr.is_hole && (
                <button
                  type="button"
                  className="btn btn-sm"
                  onClick={() =>
                    handleSelectBlock({
                      level: 0,
                      blkid: '0',
                      isSpill: true,
                      label: 'Spill Block (dn_spill)',
                    })
                  }
                >
                  <Binary size={12} />
                  <span>Inspect</span>
                </button>
              )}
            </div>
          )}

          {rootQuery.data.entries.length === 0 && (
            <div className="empty-state" style={{ padding: '18px 12px' }}>
              No block pointers present on this dnode.
            </div>
          )}
        </div>
      )}

      {/* Inline Block Inspector Drawer / Panel */}
      {selected && (
        <div className="inline-inspector-panel">
          <div
            style={{
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              gap: 10,
              marginBottom: 12,
              paddingBottom: 10,
              borderBottom: '1px solid var(--border)',
            }}
          >
            <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
              <Layers size={15} style={{ color: 'var(--accent)' }} />
              <span style={{ fontWeight: 600, fontSize: 13.5 }}>
                Block Inspector — {selected.label}
              </span>
            </div>
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => setSelected(null)}
            >
              <X size={13} />
              <span>Close</span>
            </button>
          </div>

          {blockReadQuery.isLoading && (
            <div className="empty-state" style={{ padding: '20px 12px' }}>
              Reading block and verifying checksum…
            </div>
          )}

          {blockReadQuery.error && (
            <div className="error-banner">
              Failed to read block: {(blockReadQuery.error as Error).message}
            </div>
          )}

          {blockReadQuery.data && (
            <BlockInspectorPanel
              pool={pool}
              data={blockReadQuery.data}
              onChangeViewOffset={setViewOffset}
              fullPageUrl={buildObjectBlockInspectUrl(pool, objsetId, objId, {
                level: selected.level,
                blkid: selected.blkid,
                isSpill: selected.isSpill,
              })}
            />
          )}
        </div>
      )}
    </div>
  );
}
