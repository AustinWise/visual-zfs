import { useState } from 'react';
import { Link, useNavigate, useParams } from 'react-router-dom';
import {
  ArrowRight,
  Box,
  Cpu,
  Database,
  FileCode2,
  FolderTree,
  Layers,
  ShieldAlert,
} from 'lucide-react';
import { formatBytes, formatUtcTimestamp, useObjsetObject } from '../api/client';
import { BlkptrCard } from '../components/BlkptrCard';
import { BlockTree } from '../components/BlockTree';
import { HexViewer } from '../components/HexViewer';
import { ObjectLink, ObjsetLink } from '../components/ObjectLink';
import { ObjectPayloadViewer } from '../components/ObjectPayloadViewer';
import { SaBonusCard } from '../components/SaBonusCard';

export function ObjectViewPage() {
  const { pool, objsetId, objId } = useParams<{
    pool: string;
    objsetId: string;
    objId: string;
  }>();
  const navigate = useNavigate();
  const [jumpId, setJumpId] = useState('');
  const [showRawBonus, setShowRawBonus] = useState(false);

  const objectQuery = useObjsetObject(pool, objsetId, objId);

  if (objectQuery.isLoading) {
    return (
      <div className="card empty-state">
        Loading dnode {objId} in objset {objsetId}…
      </div>
    );
  }

  if (objectQuery.error) {
    return (
      <div className="error-banner">
        Failed to load object {objId} in objset {objsetId}:{' '}
        {(objectQuery.error as Error).message}
      </div>
    );
  }

  const data = objectQuery.data;
  if (!data || !pool || objsetId === undefined) return null;

  const os = data.objset;
  const obj = data.object;

  return (
    <>
      {/* Breadcrumb */}
      <div className="breadcrumb mono">
        <Link to={`/pools/${encodeURIComponent(pool)}`}>{pool}</Link>
        <span>/</span>
        <Link to={`/pools/${encodeURIComponent(pool)}/datasets`}>datasets</Link>
        <span>/</span>
        <Link to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(os.id)}`}>
          {os.name} (objset {os.id})
        </Link>
        <span>/</span>
        <span style={{ color: 'var(--text-primary)' }}>object {obj.display_id}</span>
      </div>

      {/* Header */}
      <div className="page-header">
        <div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            <FileCode2 size={20} style={{ color: 'var(--accent)' }} />
            <h2 className="mono">Object {obj.display_id}</h2>
            <span className={`badge ${obj.is_metadata ? 'badge-purple' : 'badge-info'}`}>
              {obj.type_name} (DMU_OT={obj.type_id})
            </span>
            {obj.is_special && <span className="badge badge-warning">SPECIAL</span>}
            {obj.bonus_type_id !== 0 && (
              <span className="badge badge-neutral">
                bonus: {obj.bonus_type_name} ({obj.bonus_size} B)
              </span>
            )}
            {obj.is_encrypted && <span className="badge badge-danger">ENCRYPTED</span>}
          </div>
          <p className="page-subtitle mono">
            Objset {os.name} [{os.objset_type}] ID {os.id}
            {obj.display_id !== obj.id ? ` · raw u64=${obj.id}` : ''} · zdb -dddd
          </p>
        </div>

        <div style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap' }}>
          {obj.dsl_dataset_bonus && obj.dsl_dataset_bonus.has_objset && (
            <Link
              to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(obj.id)}`}
              className="btn btn-primary"
              style={{ textDecoration: 'none' }}
            >
              <FolderTree size={14} />
              <span>Open Dataset Objset #{obj.id}</span>
              <ArrowRight size={13} />
            </Link>
          )}
          {obj.dsl_dir_bonus &&
            obj.dsl_dir_bonus.head_dataset_obj !== '0' &&
            obj.dsl_dir_bonus.head_has_objset && (
              <Link
                to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(obj.dsl_dir_bonus.head_dataset_obj)}`}
                className="btn btn-primary"
                style={{ textDecoration: 'none' }}
              >
                <FolderTree size={14} />
                <span>Open Head Dataset #{obj.dsl_dir_bonus.head_dataset_obj}</span>
                <ArrowRight size={13} />
              </Link>
            )}
          <form
            onSubmit={(e) => {
              e.preventDefault();
              if (jumpId.trim()) {
                navigate(
                  `/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(os.id)}/objects/${encodeURIComponent(jumpId.trim())}`
                );
                setJumpId('');
              }
            }}
            style={{ display: 'flex', gap: 6 }}
          >
            <input
              className="input"
              placeholder="Jump to obj ID…"
              value={jumpId}
              onChange={(e) => setJumpId(e.target.value)}
              style={{ width: 140, padding: '5px 8px', fontSize: 12 }}
            />
            <button type="submit" className="btn btn-sm">
              Go
            </button>
          </form>
        </div>
      </div>

      {/* Dnode Summary Metrics */}
      <div className="metric-grid">
        <div className="metric-card">
          <div className="metric-label">Block Geometry</div>
          <div className="metric-value">
            L{obj.indirection} · dblk {formatBytes(obj.data_block_size)}
          </div>
          <div className="metric-sub">
            iblk {formatBytes(obj.metadata_block_size)} (shift {obj.indblkshift}) · nblkptr=
            {obj.nblkptr}
          </div>
        </div>

        <div className="metric-card">
          <div className="metric-label">Logical / Disk Size</div>
          <div className="metric-value">
            {formatBytes(obj.lsize)} / {formatBytes(obj.dsize)}
          </div>
          <div className="metric-sub">
            maxblkid={obj.max_blkid} · used={obj.used_bytes} B
          </div>
        </div>

        <div className="metric-card">
          <div className="metric-label">Fill &amp; Dnode Slots</div>
          <div className="metric-value">
            {obj.percent_full.toFixed(2)}% ({obj.fill_count} blk)
          </div>
          <div className="metric-sub">
            dnsize={obj.dnode_size} B (extra_slots={obj.extra_slots})
          </div>
        </div>

        <div className="metric-card">
          <div className="metric-label">Birth TXG (Root Blkptrs)</div>
          <div className="metric-value">
            {obj.max_birth_txg === '0'
              ? '—'
              : obj.min_birth_txg === obj.max_birth_txg
                ? obj.max_birth_txg
                : `${obj.min_birth_txg} .. ${obj.max_birth_txg}`}
          </div>
          <div className="metric-sub">
            {obj.dsl_dataset_bonus
              ? `ds cr_txg=${obj.dsl_dataset_bonus.creation_txg}`
              : 'from dn_blkptr[]'}
          </div>
        </div>

        <div className="metric-card">
          <div className="metric-label">Compression / Checksum</div>
          <div className="metric-value">
            {obj.effective_compress_name} / {obj.effective_checksum_name}
          </div>
          <div className="metric-sub">
            policy: Z={obj.compress_name}, K={obj.checksum_name}
          </div>
        </div>

        <div className="metric-card">
          <div className="metric-label">Bonus Buffer</div>
          <div className="metric-value">
            {obj.bonus_type_id !== 0 ? obj.bonus_type_name : 'None'}
          </div>
          <div className="metric-sub">
            {obj.bonus_size} B
            {obj.sa_bonus ? ` · layout #${obj.sa_bonus.layout_num}` : ''} · spill=
            {obj.has_spill ? 'yes' : 'no'}
          </div>
        </div>
      </div>

      {/* Dnode Flags */}
      <div
        className="card"
        style={{
          padding: '12px 16px',
          display: 'flex',
          alignItems: 'center',
          gap: 10,
          flexWrap: 'wrap',
        }}
      >
        <span className="metric-label" style={{ margin: 0 }}>
          Dnode Flags (0x{obj.flags.toString(16)}):
        </span>
        {obj.flag_names.length > 0 ? (
          obj.flag_names.map((flag) => (
            <span key={flag} className="badge badge-neutral">
              {flag}
            </span>
          ))
        ) : (
          <span className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
            none
          </span>
        )}
        {obj.encrypted_bonus && (
          <span className="badge badge-danger">
            <ShieldAlert size={11} /> Bonus Encrypted
          </span>
        )}
      </div>

      {/* Decoded System Attributes Bonus (DMU_OT_SA) */}
      {obj.sa_bonus && (
        <SaBonusCard pool={pool} objsetId={os.id} bonus={obj.sa_bonus} />
      )}

      {/* Primary Dnode Typed Payload Viewer */}
      <ObjectPayloadViewer
        pool={pool}
        objsetId={os.id}
        typeName={obj.type_name}
        payload={obj.payload}
      />

      {/* Decoded DSL Directory Bonus (MOS) */}
      {obj.dsl_dir_bonus && (
        <div className="card">
          <div className="card-header">
            <h3 className="card-title">
              <Database size={16} style={{ color: 'var(--accent)' }} />
              <span>DSL Directory Bonus (dsl_dir_phys_t)</span>
            </h3>
            {obj.dsl_dir_bonus.head_dataset_obj !== '0' &&
              (obj.dsl_dir_bonus.head_has_objset ? (
                <ObjsetLink
                  pool={pool}
                  objsetId={obj.dsl_dir_bonus.head_dataset_obj}
                  label={`Open Head Dataset Objset #${obj.dsl_dir_bonus.head_dataset_obj}`}
                />
              ) : (
                <span className="badge badge-neutral">Internal $ORIGIN (no objset)</span>
              ))}
          </div>

          <div className="kv-grid">
            <div className="kv-item">
              <span className="kv-label">head_dataset_obj</span>
              <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', alignItems: 'center' }}>
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={obj.dsl_dir_bonus.head_dataset_obj}
                  zeroText="0 (none)"
                />
                {obj.dsl_dir_bonus.head_dataset_obj !== '0' &&
                  obj.dsl_dir_bonus.head_has_objset && (
                    <ObjsetLink
                      pool={pool}
                      objsetId={obj.dsl_dir_bonus.head_dataset_obj}
                      label="Browse Objset"
                    />
                  )}
              </div>
            </div>
            <div className="kv-item">
              <span className="kv-label">parent_dir_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dir_bonus.parent_dir_obj}
                zeroText="0 (pool root)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">origin_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dir_bonus.origin_obj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">child_dir_zapobj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dir_bonus.child_dir_zapobj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">props_zapobj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dir_bonus.props_zapobj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">deleg_zapobj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dir_bonus.deleg_zapobj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">clones_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dir_bonus.clones_obj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">creation_time</span>
              <span className="mono">{formatUtcTimestamp(obj.dsl_dir_bonus.creation_time)}</span>
            </div>
            <div className="kv-item">
              <span className="kv-label">used / comp / uncomp</span>
              <span className="mono">
                {formatBytes(obj.dsl_dir_bonus.used_bytes)} /{' '}
                {formatBytes(obj.dsl_dir_bonus.compressed_bytes)} /{' '}
                {formatBytes(obj.dsl_dir_bonus.uncompressed_bytes)}
              </span>
            </div>
            <div className="kv-item">
              <span className="kv-label">quota / reserved</span>
              <span className="mono">
                {formatBytes(obj.dsl_dir_bonus.quota)} / {formatBytes(obj.dsl_dir_bonus.reserved)}
              </span>
            </div>
            <div className="kv-item">
              <span className="kv-label">used_breakdown</span>
              <span className="mono" style={{ fontSize: 12 }}>
                HEAD={formatBytes(obj.dsl_dir_bonus.used_breakdown.head)} · SNAP=
                {formatBytes(obj.dsl_dir_bonus.used_breakdown.snap)} · CHILD=
                {formatBytes(obj.dsl_dir_bonus.used_breakdown.child)} · CHILD_RSRV=
                {formatBytes(obj.dsl_dir_bonus.used_breakdown.child_rsrv)} · REFRSRV=
                {formatBytes(obj.dsl_dir_bonus.used_breakdown.refrsrv)}
              </span>
            </div>
          </div>
        </div>
      )}

      {/* Decoded DSL Dataset Bonus (MOS) */}
      {obj.dsl_dataset_bonus && (
        <div className="card">
          <div className="card-header">
            <h3 className="card-title">
              <Cpu size={16} style={{ color: 'var(--purple)' }} />
              <span>DSL Dataset Bonus (dsl_dataset_phys_t)</span>
            </h3>
            {obj.dsl_dataset_bonus.has_objset ? (
              <ObjsetLink
                pool={pool}
                objsetId={obj.id}
                label={`Open Dataset Objset #${obj.id}`}
              />
            ) : (
              <span className="badge badge-neutral">Internal $ORIGIN (no objset)</span>
            )}
          </div>

          <div className="kv-grid" style={{ marginBottom: 14 }}>
            <div className="kv-item">
              <span className="kv-label">dir_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dataset_bonus.dir_obj}
                zeroText="0"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">prev_snap_obj (txg {obj.dsl_dataset_bonus.prev_snap_txg})</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dataset_bonus.prev_snap_obj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">next_snap_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dataset_bonus.next_snap_obj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">snapnames_zapobj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dataset_bonus.snapnames_zapobj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">deadlist_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dataset_bonus.deadlist_obj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">next_clones_obj</span>
              <ObjectLink
                pool={pool}
                objsetId="0"
                objId={obj.dsl_dataset_bonus.next_clones_obj}
                zeroText="0 (none)"
              />
            </div>
            <div className="kv-item">
              <span className="kv-label">props_obj / userrefs_obj</span>
              <div style={{ display: 'flex', gap: 6 }}>
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={obj.dsl_dataset_bonus.props_obj}
                  zeroText="props:0"
                />
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={obj.dsl_dataset_bonus.userrefs_obj}
                  zeroText="userrefs:0"
                />
              </div>
            </div>
            <div className="kv-item">
              <span className="kv-label">creation_txg / time</span>
              <span className="mono">
                TXG {obj.dsl_dataset_bonus.creation_txg} ·{' '}
                {formatUtcTimestamp(obj.dsl_dataset_bonus.creation_time)}
              </span>
            </div>
            <div className="kv-item">
              <span className="kv-label">referenced / unique</span>
              <span className="mono">
                {formatBytes(obj.dsl_dataset_bonus.referenced_bytes)} /{' '}
                {formatBytes(obj.dsl_dataset_bonus.unique_bytes)}
              </span>
            </div>
            <div className="kv-item">
              <span className="kv-label">guid / fsid_guid</span>
              <span className="mono" style={{ fontSize: 12 }}>
                {obj.dsl_dataset_bonus.guid} ({obj.dsl_dataset_bonus.guid_hex}) · fsid{' '}
                {obj.dsl_dataset_bonus.fsid_guid}
              </span>
            </div>
          </div>

          <BlkptrCard
            bp={obj.dsl_dataset_bonus.bp}
            poolName={pool}
            title="Dataset Root Block Pointer (ds_bp)"
            objsetLink={
              obj.dsl_dataset_bonus.has_objset
                ? { pool, objsetId: obj.id, label: `Browse Objset #${obj.id}` }
                : undefined
            }
          />
        </div>
      )}

      {/* Interactive Expandable Block Tree (zdb -ddddd) */}
      <BlockTree pool={pool} objsetId={os.id} objId={obj.display_id} />

      {/* Root Block Pointers (dn_blkptr[]) */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Layers size={16} style={{ color: 'var(--accent)' }} />
            <span>Dnode Root Block Pointers (dn_blkptr[0..{obj.blkptrs.length}])</span>
          </h3>
        </div>

        <div style={{ display: 'flex', flexDirection: 'column', gap: 12 }}>
          {obj.blkptrs.map((bp, idx) => (
            <BlkptrCard
              key={idx}
              bp={bp}
              poolName={pool}
              title={`dn_blkptr[${idx}]`}
              objectBlockRef={{
                objsetId: os.id,
                objId: obj.display_id,
                level: Math.max(0, obj.indirection - 1),
                blkid: String(idx),
              }}
            />
          ))}
          {obj.spill_blkptr && (
            <BlkptrCard
              bp={obj.spill_blkptr}
              poolName={pool}
              title="Spill Block Pointer (dn_spill)"
              objectBlockRef={{
                objsetId: os.id,
                objId: obj.display_id,
                isSpill: true,
              }}
            />
          )}
          {obj.blkptrs.length === 0 && (
            <div className="empty-state">No root block pointers present in this dnode.</div>
          )}
        </div>
      </div>

      {/* Raw Bonus Hex Preview */}
      {obj.bonus_hex && (
        <div className="card">
          <div className="card-header" style={{ marginBottom: showRawBonus ? 12 : 0 }}>
            <h3 className="card-title">
              <Box size={16} style={{ color: 'var(--text-secondary)' }} />
              <span>Raw Bonus Buffer ({obj.bonus_size} bytes)</span>
            </h3>
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => setShowRawBonus((v) => !v)}
            >
              {showRawBonus ? 'Hide Hex' : 'Show Hex'}
            </button>
          </div>
          {showRawBonus && (
            <HexViewer
              hex={obj.bonus_hex}
              baseOffset={0}
              totalSize={Number(obj.bonus_size) || obj.bonus_hex.length / 2}
              maxHeight={320}
            />
          )}
        </div>
      )}
    </>
  );
}
