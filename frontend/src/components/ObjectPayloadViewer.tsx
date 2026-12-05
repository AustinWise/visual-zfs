import { useMemo, useState } from 'react';
import {
  Binary,
  Box,
  ChevronDown,
  ChevronRight,
  File,
  FileJson,
  Folder,
  KeyRound,
  Layers,
  Link2,
  List,
  ShieldAlert,
  Table2,
} from 'lucide-react';
import { formatBytes } from '../api/client';
import type { ObjectPayload, ZapStats } from '../api/types';
import { BlkptrCard } from './BlkptrCard';
import { HexViewer } from './HexViewer';
import { NvlistTree } from './NvlistTree';
import { ObjectLink } from './ObjectLink';

interface ObjectPayloadViewerProps {
  pool: string;
  objsetId: string;
  typeName: string;
  payload: ObjectPayload;
}

function ZapStatsBar({ stats }: { stats: ZapStats | null }) {
  const [showFatDetails, setShowFatDetails] = useState(false);
  if (!stats) return null;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: 8, marginBottom: 12 }}>
      <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
        <span className={`badge ${stats.is_microzap ? 'badge-info' : 'badge-purple'}`}>
          {stats.is_microzap ? 'MicroZAP' : 'Fat ZAP'}
        </span>
        <span className="badge badge-neutral">{stats.num_entries} entries</span>
        <span className="badge badge-neutral">blk {formatBytes(stats.block_size)}</span>
        {!stats.is_microzap && (
          <>
            <span className="badge badge-neutral">{stats.num_leafs} leafs</span>
            <span className="badge badge-neutral">{stats.num_blocks} blocks</span>
            <span className="badge badge-neutral">ptrtbl {stats.ptrtbl_len}</span>
            <button
              type="button"
              className="btn btn-sm"
              style={{ padding: '2px 7px', fontSize: 11 }}
              onClick={() => setShowFatDetails((v) => !v)}
            >
              {showFatDetails ? <ChevronDown size={11} /> : <ChevronRight size={11} />}
              <span>Fat ZAP header</span>
            </button>
          </>
        )}
      </div>

      {!stats.is_microzap && showFatDetails && (
        <div className="kv-grid">
          <div className="kv-item">
            <span className="kv-label">zap_magic / block_type</span>
            <span className="mono" style={{ fontSize: 12 }}>
              {stats.magic} · {stats.block_type}
            </span>
          </div>
          <div className="kv-item">
            <span className="kv-label">zap_salt</span>
            <span className="mono" style={{ fontSize: 12 }}>
              {stats.salt}
            </span>
          </div>
          <div className="kv-item">
            <span className="kv-label">ptrtbl (blk / numblks / shift)</span>
            <span className="mono" style={{ fontSize: 12 }}>
              zt_blk={stats.ptrtbl_zt_blk} · numblks={stats.ptrtbl_zt_numblks} · shift=
              {stats.ptrtbl_zt_shift}
            </span>
          </div>
        </div>
      )}
    </div>
  );
}

function DirentIcon({ direntType }: { direntType: string }) {
  if (direntType === 'Directory') {
    return <Folder size={14} style={{ color: 'var(--accent)', flexShrink: 0 }} />;
  }
  if (direntType === 'Symbolic Link') {
    return <Link2 size={14} style={{ color: 'var(--purple)', flexShrink: 0 }} />;
  }
  return <File size={14} style={{ color: 'var(--text-secondary)', flexShrink: 0 }} />;
}

export function ObjectPayloadViewer({
  pool,
  objsetId,
  typeName,
  payload,
}: ObjectPayloadViewerProps) {
  const [filter, setFilter] = useState('');

  const normFilter = filter.trim().toLowerCase();

  const sortedDirEntries = useMemo(() => {
    if (payload.kind !== 'zpl_dir') return [];
    const list = payload.entries.filter(
      (e) =>
        !normFilter ||
        e.name.toLowerCase().includes(normFilter) ||
        e.object_id.includes(normFilter) ||
        e.dirent_type.toLowerCase().includes(normFilter)
    );
    return [...list].sort((a, b) => {
      const aDir = a.dirent_type === 'Directory' ? 0 : 1;
      const bDir = b.dirent_type === 'Directory' ? 0 : 1;
      if (aDir !== bDir) return aDir - bDir;
      return a.name.localeCompare(b.name);
    });
  }, [payload, normFilter]);

  const filteredZapEntries = useMemo(() => {
    if (payload.kind !== 'zap') return [];
    const list = payload.entries.filter((e) => {
      if (!normFilter) return true;
      if (e.key.toLowerCase().includes(normFilter)) return true;
      if (e.string_value && e.string_value.toLowerCase().includes(normFilter)) return true;
      if (e.values.some((v) => v.toLowerCase().includes(normFilter))) return true;
      return false;
    });
    return [...list].sort((a, b) => a.key.localeCompare(b.key));
  }, [payload, normFilter]);

  if (payload.kind === 'none') {
    return null;
  }

  if (payload.kind === 'encrypted') {
    return (
      <div className="card">
        <div className="card-header" style={{ marginBottom: 0 }}>
          <h3 className="card-title">
            <ShieldAlert size={16} style={{ color: 'var(--danger)' }} />
            <span>Encrypted Object Data ({typeName})</span>
          </h3>
          <span className="badge badge-danger">KEY REQUIRED</span>
        </div>
        <p style={{ margin: '10px 0 0 0', fontSize: 13, color: 'var(--text-secondary)' }}>
          This object&apos;s primary data is encrypted. You can still inspect its raw on-disk blocks
          via the Block Tree below.
        </p>
      </div>
    );
  }

  /* ---- ZPL Directory Viewer ---- */
  if (payload.kind === 'zpl_dir') {
    return (
      <div className="card">
        <div className="card-header" style={{ flexWrap: 'wrap' }}>
          <h3 className="card-title">
            <Folder size={16} style={{ color: 'var(--accent)' }} />
            <span>ZPL Directory Entries ({payload.total_entries})</span>
          </h3>
          <input
            className="input"
            placeholder="Filter entries…"
            value={filter}
            onChange={(e) => setFilter(e.target.value)}
            style={{ width: 220, padding: '5px 9px', fontSize: 12 }}
          />
        </div>

        <ZapStatsBar stats={payload.stats} />

        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Name</th>
                <th>Type</th>
                <th>Target Znode</th>
                <th>Raw Dirent</th>
              </tr>
            </thead>
            <tbody>
              {sortedDirEntries.map((entry) => (
                <tr key={`${entry.name}-${entry.object_id}`}>
                  <td style={{ maxWidth: 480 }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 8, minWidth: 0 }}>
                      <DirentIcon direntType={entry.dirent_type} />
                      <ObjectLink
                        pool={pool}
                        objsetId={objsetId}
                        objId={entry.object_id}
                        label={entry.name}
                      />
                    </div>
                  </td>
                  <td>
                    <span
                      className={`badge ${
                        entry.dirent_type === 'Directory'
                          ? 'badge-info'
                          : entry.dirent_type === 'Symbolic Link'
                            ? 'badge-purple'
                            : 'badge-neutral'
                      }`}
                    >
                      {entry.dirent_type}
                    </span>
                  </td>
                  <td>
                    <ObjectLink
                      pool={pool}
                      objsetId={objsetId}
                      objId={entry.object_id}
                      label={`znode #${entry.object_id}`}
                    />
                  </td>
                  <td className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
                    {entry.raw_hex}
                  </td>
                </tr>
              ))}
              {sortedDirEntries.length === 0 && (
                <tr>
                  <td colSpan={4} className="empty-state">
                    {filter ? `No entries matching "${filter}".` : 'Directory is empty.'}
                  </td>
                </tr>
              )}
            </tbody>
          </table>
        </div>

        {payload.truncated && (
          <div className="mono" style={{ marginTop: 8, fontSize: 11.5, color: 'var(--warning)' }}>
            Showing first {payload.entries.length} of {payload.total_entries} directory entries.
          </div>
        )}
      </div>
    );
  }

  /* ---- Generic ZAP Viewer ---- */
  if (payload.kind === 'zap') {
    return (
      <div className="card">
        <div className="card-header" style={{ flexWrap: 'wrap' }}>
          <h3 className="card-title">
            <KeyRound size={16} style={{ color: 'var(--purple)' }} />
            <span>
              ZAP Key-Value Table — {typeName} ({payload.total_entries})
            </span>
          </h3>
          <input
            className="input"
            placeholder="Filter keys or values…"
            value={filter}
            onChange={(e) => setFilter(e.target.value)}
            style={{ width: 220, padding: '5px 9px', fontSize: 12 }}
          />
        </div>

        <ZapStatsBar stats={payload.stats} />

        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Key</th>
                <th>Format</th>
                <th>Value</th>
              </tr>
            </thead>
            <tbody>
              {filteredZapEntries.map((entry) => (
                <tr key={entry.key}>
                  <td className="mono" style={{ fontWeight: 600, wordBreak: 'break-all' }}>
                    {entry.key}
                    {entry.is_uint64_key && (
                      <span className="badge badge-neutral" style={{ marginLeft: 6, fontSize: 10 }}>
                        u64 key
                      </span>
                    )}
                  </td>
                  <td className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)', whiteSpace: 'nowrap' }}>
                    {entry.display_kind === 'string'
                      ? `str (${entry.num_integers} B)`
                      : entry.display_kind === 'hex'
                        ? `bytes[${entry.num_integers}]`
                        : entry.display_kind === 'empty'
                          ? 'empty'
                          : `u${entry.integer_length * 8}[${entry.num_integers}]`}
                  </td>
                  <td className="mono" style={{ fontSize: 12.5, wordBreak: 'break-all' }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                      {entry.link_objset_id !== null && entry.link_obj_id !== null && (
                        <ObjectLink
                          pool={pool}
                          objsetId={entry.link_objset_id}
                          objId={entry.link_obj_id}
                          label={
                            entry.link_objset_id === '0'
                              ? `MOS #${entry.link_obj_id}`
                              : `obj #${entry.link_obj_id}`
                          }
                        />
                      )}
                      {entry.display_kind === 'string' && (
                        <span className="nv-str">&quot;{entry.string_value ?? ''}&quot;</span>
                      )}
                      {entry.display_kind === 'hex' && (
                        <span style={{ color: 'var(--text-secondary)' }}>
                          0x{entry.hex_value}
                          {entry.values_truncated ? '…' : ''}
                        </span>
                      )}
                      {entry.display_kind === 'empty' && (
                        <span style={{ color: 'var(--text-muted)' }}>(empty)</span>
                      )}
                      {entry.display_kind === 'integers' && (
                        <span style={{ color: 'var(--text-primary)' }}>
                          {entry.values.length === 1
                            ? entry.values[0]
                            : `[${entry.values.join(', ')}${entry.values_truncated ? ', …' : ''}]`}
                        </span>
                      )}
                    </div>
                  </td>
                </tr>
              ))}
              {filteredZapEntries.length === 0 && (
                <tr>
                  <td colSpan={3} className="empty-state">
                    {filter ? `No entries matching "${filter}".` : 'ZAP object has no entries.'}
                  </td>
                </tr>
              )}
            </tbody>
          </table>
        </div>

        {payload.truncated && (
          <div className="mono" style={{ marginTop: 8, fontSize: 11.5, color: 'var(--warning)' }}>
            Showing first {payload.entries.length} of {payload.total_entries} ZAP entries.
          </div>
        )}
      </div>
    );
  }

  /* ---- SA Attribute Registration ---- */
  if (payload.kind === 'sa_attr_reg') {
    const sorted = [...payload.entries].sort((a, b) => a.attr_num - b.attr_num);
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Table2 size={16} style={{ color: 'var(--purple)' }} />
            <span>SA Attribute Registration ({payload.total_entries})</span>
          </h3>
        </div>
        <ZapStatsBar stats={payload.stats} />
        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Attr #</th>
                <th>Name</th>
                <th>Length</th>
                <th>Byteswap</th>
                <th>Encoded Value</th>
              </tr>
            </thead>
            <tbody>
              {sorted.map((entry) => (
                <tr key={entry.name}>
                  <td className="mono" style={{ fontWeight: 700 }}>
                    {entry.attr_num}
                  </td>
                  <td className="mono">{entry.name}</td>
                  <td className="mono">
                    {entry.length === 0 ? 'variable' : `${entry.length} B`}
                  </td>
                  <td className="mono">{entry.byteswap}</td>
                  <td className="mono" style={{ color: 'var(--text-muted)' }}>
                    {entry.raw_hex}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </div>
    );
  }

  /* ---- SA Attribute Layouts ---- */
  if (payload.kind === 'sa_attr_layouts') {
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Table2 size={16} style={{ color: 'var(--purple)' }} />
            <span>SA Attribute Layouts ({payload.total_entries})</span>
          </h3>
        </div>
        <ZapStatsBar stats={payload.stats} />
        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Layout ID</th>
                <th>Ordered Attribute IDs</th>
              </tr>
            </thead>
            <tbody>
              {payload.entries.map((entry) => (
                <tr key={entry.layout_id}>
                  <td className="mono" style={{ fontWeight: 700 }}>
                    {entry.layout_id}
                  </td>
                  <td>
                    <div style={{ display: 'flex', gap: 5, flexWrap: 'wrap' }}>
                      {entry.attrs.map((a, idx) => (
                        <span key={`${entry.layout_id}-${idx}`} className="badge badge-neutral">
                          {a}
                        </span>
                      ))}
                    </div>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </div>
    );
  }

  /* ---- Packed NVList ---- */
  if (payload.kind === 'packed_nvlist') {
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <FileJson size={16} style={{ color: 'var(--success)' }} />
            <span>Packed NVList ({formatBytes(payload.packed_size)})</span>
          </h3>
          <span className="badge badge-neutral">{payload.packed_size} B packed</span>
        </div>

        {payload.error && <div className="error-banner">{payload.error}</div>}
        {payload.value !== null && payload.value !== undefined && (
          <NvlistTree data={payload.value} />
        )}
      </div>
    );
  }

  /* ---- BPOBJ ---- */
  if (payload.kind === 'bpobj') {
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Layers size={16} style={{ color: 'var(--accent)' }} />
            <span>Block Pointer Object (BPOBJ) — {payload.total_blkptrs} blkptrs</span>
          </h3>
          {payload.subobjs_obj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={payload.subobjs_obj}
              label={`Subobjs #${payload.subobjs_obj} (${payload.num_subobjs})`}
            />
          )}
        </div>

        {payload.has_header && (
          <div className="metric-grid" style={{ marginBottom: 14 }}>
            <div className="metric-card" style={{ padding: '9px 12px' }}>
              <div className="metric-label">Block Pointers</div>
              <div className="metric-value">{payload.total_blkptrs}</div>
              <div className="metric-sub">freed: {payload.num_freed}</div>
            </div>
            <div className="metric-card" style={{ padding: '9px 12px' }}>
              <div className="metric-label">Allocated Bytes</div>
              <div className="metric-value">{formatBytes(payload.bytes)}</div>
              <div className="metric-sub">{payload.bytes} B</div>
            </div>
            <div className="metric-card" style={{ padding: '9px 12px' }}>
              <div className="metric-label">Compressed / Uncompressed</div>
              <div className="metric-value" style={{ fontSize: 13.5 }}>
                {formatBytes(payload.comp)} / {formatBytes(payload.uncomp)}
              </div>
            </div>
            <div className="metric-card" style={{ padding: '9px 12px' }}>
              <div className="metric-label">Sub-Objects</div>
              <div className="metric-value">{payload.num_subobjs}</div>
              <div className="metric-sub">
                {payload.subobjs_obj !== '0' ? (
                  <ObjectLink
                    pool={pool}
                    objsetId="0"
                    objId={payload.subobjs_obj}
                    label={`MOS #${payload.subobjs_obj}`}
                  />
                ) : (
                  'none'
                )}
              </div>
            </div>
          </div>
        )}

        {payload.blkptrs.length > 0 ? (
          <div style={{ display: 'flex', flexDirection: 'column', gap: 10 }}>
            {payload.blkptrs.map((bp, idx) => (
              <BlkptrCard
                key={idx}
                bp={bp}
                poolName={pool}
                title={`BPOBJ Entry [${idx}]`}
              />
            ))}
          </div>
        ) : (
          <div className="empty-state" style={{ padding: '18px 12px' }}>
            BPOBJ contains 0 block pointers.
          </div>
        )}

        {payload.truncated && (
          <div className="mono" style={{ marginTop: 8, fontSize: 11.5, color: 'var(--warning)' }}>
            Showing first {payload.blkptrs.length} of {payload.total_blkptrs} block pointers.
          </div>
        )}
      </div>
    );
  }

  /* ---- Object Array & BPOBJ Subobjs ---- */
  if (payload.kind === 'object_array' || payload.kind === 'bpobj_subobjs') {
    const targetOs = payload.kind === 'bpobj_subobjs' ? '0' : objsetId;
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <List size={16} style={{ color: 'var(--accent)' }} />
            <span>
              {payload.kind === 'bpobj_subobjs' ? 'BPOBJ Sub-Objects' : 'Object ID Array'} (
              {payload.total_count})
            </span>
          </h3>
        </div>

        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Index</th>
                <th>Object Reference</th>
                <th>Hex</th>
              </tr>
            </thead>
            <tbody>
              {payload.values.map((val, idx) => (
                <tr key={idx}>
                  <td className="mono">{idx}</td>
                  <td>
                    <ObjectLink
                      pool={pool}
                      objsetId={targetOs}
                      objId={val}
                      zeroText="0 (empty)"
                    />
                  </td>
                  <td className="mono" style={{ color: 'var(--text-muted)', fontSize: 12 }}>
                    {payload.values_hex[idx]}
                  </td>
                </tr>
              ))}
              {payload.values.length === 0 && (
                <tr>
                  <td colSpan={3} className="empty-state">
                    Array is empty.
                  </td>
                </tr>
              )}
            </tbody>
          </table>
        </div>
      </div>
    );
  }

  /* ---- Uint64 Array ---- */
  if (payload.kind === 'uint64_array') {
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Box size={16} style={{ color: 'var(--accent)' }} />
            <span>uint64 Array ({payload.total_count} elements)</span>
          </h3>
        </div>

        <div className="table-wrap" style={{ maxHeight: 380, overflowY: 'auto' }}>
          <table>
            <thead>
              <tr>
                <th>Index</th>
                <th>Decimal</th>
                <th>Hex</th>
              </tr>
            </thead>
            <tbody>
              {payload.values.map((val, idx) => (
                <tr key={idx}>
                  <td className="mono">{idx}</td>
                  <td className="mono">{val}</td>
                  <td className="mono" style={{ color: 'var(--text-muted)', fontSize: 12 }}>
                    {payload.values_hex[idx]}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>

        {payload.truncated && (
          <div className="mono" style={{ marginTop: 8, fontSize: 11.5, color: 'var(--warning)' }}>
            Showing first {payload.values.length} of {payload.total_count} uint64 entries.
          </div>
        )}
      </div>
    );
  }

  /* ---- Raw Byte Preview (Plain Files, ZVOL, SPA History, etc.) ---- */
  if (payload.kind === 'raw_preview') {
    return (
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Binary size={16} style={{ color: 'var(--accent)' }} />
            <span>Logical Data Preview — {typeName}</span>
          </h3>
          <span className="badge badge-neutral">
            showing {formatBytes(payload.preview_len)} of {formatBytes(payload.total_size)}
          </span>
        </div>

        <HexViewer
          hex={payload.hex}
          baseOffset={0}
          totalSize={Number(payload.total_size) || payload.preview_len}
          maxHeight={380}
        />
      </div>
    );
  }

  return null;
}
