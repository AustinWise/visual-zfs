import { useState } from 'react';
import {
  ChevronDown,
  ChevronRight,
  Link2,
  ShieldAlert,
  Table2,
  Tags,
} from 'lucide-react';
import { formatBytes, formatUtcTimestamp } from '../api/client';
import type { SaBonus, SaTimestamp } from '../api/types';
import { ObjectLink } from './ObjectLink';

interface SaBonusCardProps {
  pool: string;
  objsetId: string;
  bonus: SaBonus;
}

function formatSaTimestamp(ts: SaTimestamp | null): string {
  if (!ts) return '—';
  const base = formatUtcTimestamp(ts.sec);
  if (base === '—') return `${ts.sec}.${ts.nsec.padStart(9, '0')}`;
  const nsec = ts.nsec.padStart(9, '0');
  return base.replace(' UTC', `.${nsec} UTC`);
}

export function SaBonusCard({ pool, objsetId, bonus }: SaBonusCardProps) {
  const hasZplSummary =
    bonus.mode !== null ||
    bonus.size !== null ||
    bonus.uid !== null ||
    bonus.gid !== null ||
    bonus.parent !== null ||
    bonus.links !== null ||
    bonus.gen !== null ||
    bonus.pflags !== null;

  const [showLayoutAttrs, setShowLayoutAttrs] = useState(!hasZplSummary);

  const bonusAttrCount = bonus.attributes.filter((a) => a.location === 'bonus').length;
  const spillAttrCount = bonus.attributes.filter((a) => a.location === 'spill').length;

  return (
    <div className="card">
      <div className="card-header" style={{ flexWrap: 'wrap' }}>
        <h3 className="card-title">
          <Tags size={16} style={{ color: 'var(--accent)' }} />
          <span>System Attributes Bonus (DMU_OT_SA)</span>
        </h3>

        <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
          <span className="badge badge-info">layout #{bonus.layout_num}</span>
          <span className="badge badge-neutral">hdr {bonus.hdr_size} B</span>
          <span className="badge badge-neutral">magic {bonus.magic}</span>
          {bonus.has_spill_sa && bonus.spill_layout_num !== null && (
            <span className="badge badge-purple">
              spill layout #{bonus.spill_layout_num}
              {bonus.spill_size ? ` (${formatBytes(bonus.spill_size)})` : ''}
            </span>
          )}
          {bonus.sa_master_obj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId={objsetId}
              objId={bonus.sa_master_obj}
              label={`SA Master #${bonus.sa_master_obj}`}
            />
          )}
          {bonus.sa_registry_obj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId={objsetId}
              objId={bonus.sa_registry_obj}
              label={`Registry #${bonus.sa_registry_obj}`}
            />
          )}
          {bonus.sa_layouts_obj !== '0' && (
            <ObjectLink
              pool={pool}
              objsetId={objsetId}
              objId={bonus.sa_layouts_obj}
              label={`Layouts #${bonus.sa_layouts_obj}`}
            />
          )}
        </div>
      </div>

      {/* Resolved POSIX Path / Symlink Target Banner */}
      {(bonus.path !== null || bonus.on_delete_queue || bonus.symlink_target !== null) && (
        <div
          style={{
            display: 'flex',
            flexDirection: 'column',
            gap: 6,
            padding: '10px 12px',
            marginBottom: 14,
            background: 'var(--bg-elevated)',
            border: '1px solid var(--border)',
            borderRadius: 8,
          }}
        >
          {(bonus.path !== null || bonus.on_delete_queue) && (
            <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
              <span className="kv-label" style={{ margin: 0 }}>
                path
              </span>
              {bonus.path !== null && (
                <span className="mono" style={{ fontSize: 13, fontWeight: 600, wordBreak: 'break-all' }}>
                  {bonus.path}
                </span>
              )}
              {bonus.on_delete_queue && (
                <span className="badge badge-warning">
                  <ShieldAlert size={11} /> On Delete Queue
                </span>
              )}
            </div>
          )}
          {bonus.symlink_target !== null && (
            <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
              <Link2 size={13} style={{ color: 'var(--purple)', flexShrink: 0 }} />
              <span className="kv-label" style={{ margin: 0 }}>
                symlink target
              </span>
              <span className="mono" style={{ fontSize: 13, color: 'var(--purple)', wordBreak: 'break-all' }}>
                {bonus.symlink_target}
              </span>
            </div>
          )}
        </div>
      )}

      {/* Decoded ZPL Znode Metadata */}
      {hasZplSummary && (
        <div className="kv-grid" style={{ marginBottom: 14 }}>
          {bonus.mode !== null && (
            <div className="kv-item">
              <span className="kv-label">mode</span>
              <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
                <span className="mono" style={{ fontWeight: 600 }}>
                  {bonus.mode_string ?? bonus.mode}
                </span>
                {bonus.mode_octal && (
                  <span className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                    ({bonus.mode_octal})
                  </span>
                )}
                {bonus.file_type && (
                  <span className="badge badge-neutral" style={{ fontSize: 10.5 }}>
                    {bonus.file_type}
                  </span>
                )}
              </div>
            </div>
          )}

          {bonus.size !== null && (
            <div className="kv-item">
              <span className="kv-label">size</span>
              <span className="mono">
                {formatBytes(bonus.size)}{' '}
                <span style={{ color: 'var(--text-muted)', fontSize: 12 }}>({bonus.size} B)</span>
              </span>
            </div>
          )}

          {(bonus.uid !== null || bonus.gid !== null) && (
            <div className="kv-item">
              <span className="kv-label">uid / gid</span>
              <span className="mono" style={{ fontSize: 12.5 }}>
                {bonus.uid ?? '—'}
                {bonus.uid_fuid ? ` [${bonus.uid_fuid}]` : ''} / {bonus.gid ?? '—'}
                {bonus.gid_fuid ? ` [${bonus.gid_fuid}]` : ''}
              </span>
            </div>
          )}

          {bonus.parent !== null && (
            <div className="kv-item">
              <span className="kv-label">parent</span>
              <ObjectLink
                pool={pool}
                objsetId={objsetId}
                objId={bonus.parent}
                label={`znode #${bonus.parent}`}
                zeroText="0 (none)"
              />
            </div>
          )}

          {(bonus.links !== null || bonus.gen !== null) && (
            <div className="kv-item">
              <span className="kv-label">links / gen (cr_txg)</span>
              <span className="mono">
                {bonus.links ?? '—'} links · gen {bonus.gen ?? '—'}
              </span>
            </div>
          )}

          {bonus.projid !== null && (
            <div className="kv-item">
              <span className="kv-label">projid</span>
              <span className="mono">{bonus.projid}</span>
            </div>
          )}

          {bonus.xattr !== null && (
            <div className="kv-item">
              <span className="kv-label">xattr dir (ZPL_XATTR)</span>
              <ObjectLink
                pool={pool}
                objsetId={objsetId}
                objId={bonus.xattr}
                label={`xattr dir #${bonus.xattr}`}
                zeroText="0 (none)"
              />
            </div>
          )}

          {bonus.rdev !== null && (
            <div className="kv-item">
              <span className="kv-label">rdev</span>
              <span className="mono" style={{ fontSize: 12.5 }}>
                {bonus.rdev_hex ?? bonus.rdev}
              </span>
            </div>
          )}

          {bonus.dacl_count !== null && (
            <div className="kv-item">
              <span className="kv-label">dacl_count</span>
              <span className="mono">{bonus.dacl_count}</span>
            </div>
          )}

          {bonus.scanstamp_hex !== null && (
            <div className="kv-item">
              <span className="kv-label">scanstamp</span>
              <span className="mono" style={{ fontSize: 11.5, wordBreak: 'break-all' }}>
                0x{bonus.scanstamp_hex}
              </span>
            </div>
          )}

          {bonus.atime && (
            <div className="kv-item">
              <span className="kv-label">atime</span>
              <span className="mono" style={{ fontSize: 12 }}>
                {formatSaTimestamp(bonus.atime)}
              </span>
            </div>
          )}

          {bonus.mtime && (
            <div className="kv-item">
              <span className="kv-label">mtime</span>
              <span className="mono" style={{ fontSize: 12 }}>
                {formatSaTimestamp(bonus.mtime)}
              </span>
            </div>
          )}

          {bonus.ctime && (
            <div className="kv-item">
              <span className="kv-label">ctime</span>
              <span className="mono" style={{ fontSize: 12 }}>
                {formatSaTimestamp(bonus.ctime)}
              </span>
            </div>
          )}

          {bonus.crtime && (
            <div className="kv-item">
              <span className="kv-label">crtime</span>
              <span className="mono" style={{ fontSize: 12 }}>
                {formatSaTimestamp(bonus.crtime)}
              </span>
            </div>
          )}
        </div>
      )}

      {/* Persistent Znode Flags (pflags) */}
      {bonus.pflags !== null && (
        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            gap: 8,
            flexWrap: 'wrap',
            padding: '10px 12px',
            marginBottom: 14,
            background: 'var(--bg-elevated)',
            border: '1px solid var(--border)',
            borderRadius: 8,
          }}
        >
          <span className="kv-label" style={{ margin: 0 }}>
            pflags ({bonus.pflags_hex ?? bonus.pflags}):
          </span>
          {bonus.pflag_names.length > 0 ? (
            bonus.pflag_names.map((flag) => (
              <span key={flag} className="badge badge-neutral" style={{ fontSize: 11 }}>
                {flag}
              </span>
            ))
          ) : (
            <span className="mono" style={{ fontSize: 12, color: 'var(--text-muted)' }}>
              none
            </span>
          )}
        </div>
      )}

      {/* Inline SA Extended Attributes (ZPL_DXATTR) */}
      {bonus.sa_xattrs.length > 0 && (
        <div style={{ marginBottom: 14 }}>
          <div
            style={{
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              marginBottom: 8,
            }}
          >
            <span className="metric-label" style={{ margin: 0 }}>
              Inline SA Extended Attributes (ZPL_DXATTR · {bonus.sa_xattrs.length} entries ·{' '}
              {bonus.sa_xattr_bytes} B)
            </span>
          </div>
          <div className="table-wrap">
            <table>
              <thead>
                <tr>
                  <th>Name</th>
                  <th>Size</th>
                  <th>Value</th>
                </tr>
              </thead>
              <tbody>
                {bonus.sa_xattrs.map((xa) => (
                  <tr key={xa.name}>
                    <td className="mono" style={{ fontWeight: 600, wordBreak: 'break-all' }}>
                      {xa.name}
                    </td>
                    <td className="mono" style={{ whiteSpace: 'nowrap', color: 'var(--text-muted)' }}>
                      {xa.size} B
                    </td>
                    <td className="mono" style={{ fontSize: 12, wordBreak: 'break-all' }}>
                      {xa.is_printable && xa.string_value !== null ? (
                        <span className="nv-str">&quot;{xa.string_value}&quot;</span>
                      ) : (
                        <span style={{ color: 'var(--text-secondary)' }}>
                          0x{xa.hex_value}
                          {xa.truncated ? '…' : ''}
                        </span>
                      )}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>
      )}

      {/* Raw SA Layout Attributes Table (Bonus + Spill) */}
      {bonus.attributes.length > 0 && (
        <div>
          <div
            style={{
              display: 'flex',
              alignItems: 'center',
              justifyContent: 'space-between',
              gap: 10,
              flexWrap: 'wrap',
              marginBottom: showLayoutAttrs ? 10 : 0,
            }}
          >
            <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
              <Table2 size={14} style={{ color: 'var(--purple)' }} />
              <span className="metric-label" style={{ margin: 0 }}>
                SA Layout Attributes ({bonusAttrCount} in bonus
                {spillAttrCount > 0 ? `, ${spillAttrCount} in spill` : ''})
              </span>
            </div>
            <button
              type="button"
              className="btn btn-sm"
              onClick={() => setShowLayoutAttrs((v) => !v)}
            >
              {showLayoutAttrs ? <ChevronDown size={12} /> : <ChevronRight size={12} />}
              <span>{showLayoutAttrs ? 'Hide Layout Table' : 'Show Layout Table'}</span>
            </button>
          </div>

          {showLayoutAttrs && (
            <div className="table-wrap">
              <table>
                <thead>
                  <tr>
                    <th>Attr #</th>
                    <th>Name</th>
                    <th>Location</th>
                    <th>Offset</th>
                    <th>Length</th>
                    <th>Byteswap</th>
                    <th>Decoded Value</th>
                  </tr>
                </thead>
                <tbody>
                  {bonus.attributes.map((attr, idx) => (
                    <tr key={`${attr.location}-${attr.attr_num}-${idx}`}>
                      <td className="mono" style={{ fontWeight: 700 }}>
                        {attr.attr_num}
                      </td>
                      <td className="mono" style={{ fontWeight: 600 }}>
                        {attr.name}
                      </td>
                      <td>
                        <span
                          className={`badge ${
                            attr.location === 'spill' ? 'badge-purple' : 'badge-info'
                          }`}
                          style={{ fontSize: 10.5 }}
                        >
                          {attr.location}
                        </span>
                      </td>
                      <td className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                        +{attr.offset} (0x{attr.offset.toString(16)})
                      </td>
                      <td className="mono" style={{ fontSize: 12, whiteSpace: 'nowrap' }}>
                        {attr.length} B
                        {attr.is_variable && (
                          <span
                            className="badge badge-neutral"
                            style={{ marginLeft: 5, fontSize: 10 }}
                          >
                            var
                          </span>
                        )}
                      </td>
                      <td className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
                        {attr.byteswap}
                      </td>
                      <td className="mono" style={{ fontSize: 12, wordBreak: 'break-all' }}>
                        <div>{attr.value_summary}</div>
                        {attr.raw_hex && (
                          <div
                            style={{
                              fontSize: 11,
                              color: 'var(--text-muted)',
                              marginTop: 2,
                              wordBreak: 'break-all',
                            }}
                          >
                            0x{attr.raw_hex}
                            {attr.raw_truncated ? '…' : ''}
                          </div>
                        )}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
        </div>
      )}
    </div>
  );
}
