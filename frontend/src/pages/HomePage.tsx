import { useState } from 'react';
import { useNavigate } from 'react-router-dom';
import { ArrowRight, Database, Disc, HardDrive } from 'lucide-react';
import { usePools } from '../api/client';

export function HomePage() {
  const navigate = useNavigate();
  const poolsQuery = usePools();

  const [labelPath, setLabelPath] = useState('');

  return (
    <>
      <div className="page-header">
        <div>
          <h2>Visual ZFS Explorer</h2>
          <p className="page-subtitle">
            Inspect ZFS pool topology, MOS configuration nvlists, vdev labels (L0–L3),
            and uberblock rings strictly read-only via libzpool.
          </p>
        </div>
      </div>

      {/* Loaded Pools */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Database size={16} style={{ color: 'var(--accent)' }} />
            <span>Loaded Pools</span>
          </h3>
          {poolsQuery.data && (
            <span className="badge badge-neutral">
              {poolsQuery.data.pools.length} pool{poolsQuery.data.pools.length === 1 ? '' : 's'}
            </span>
          )}
        </div>

        {poolsQuery.isLoading ? (
          <div className="empty-state">Loading pools…</div>
        ) : poolsQuery.data && poolsQuery.data.pools.length > 0 ? (
          <div className="table-wrap">
            <table>
              <thead>
                <tr>
                  <th>Pool</th>
                  <th>GUID</th>
                  <th>State</th>
                  <th>Version</th>
                  <th>TXG</th>
                  <th>Source</th>
                  <th></th>
                </tr>
              </thead>
              <tbody>
                {poolsQuery.data.pools.map((p) => (
                  <tr key={p.name}>
                    <td className="mono" style={{ fontWeight: 700 }}>
                      <span style={{ display: 'inline-flex', alignItems: 'center', gap: 8 }}>
                        <HardDrive size={14} style={{ color: 'var(--accent)' }} />
                        {p.name}
                      </span>
                    </td>
                    <td className="mono" style={{ fontSize: 12 }}>
                      <div>{p.guid}</div>
                      <div style={{ color: 'var(--text-muted)' }}>{p.guid_hex}</div>
                    </td>
                    <td>
                      <span className="badge badge-success">{p.state_name}</span>
                    </td>
                    <td className="mono">{p.version ?? '—'}</td>
                    <td className="mono">{p.txg ?? '—'}</td>
                    <td className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                      {p.search_dir ?? p.cachefile ?? p.source}
                    </td>
                    <td style={{ textAlign: 'right' }}>
                      <button
                        type="button"
                        className="btn btn-primary btn-sm"
                        onClick={() => navigate(`/pools/${encodeURIComponent(p.name)}`)}
                      >
                        <span>Inspect</span>
                        <ArrowRight size={13} />
                      </button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        ) : (
          <div className="empty-state">
            No pools were loaded at startup. Configure pools via <code>--image-dir</code> or{' '}
            <code>--cachefile</code> when starting the server, or inspect a vdev image label directly
            below.
          </div>
        )}
      </div>

      {/* Standalone Label Inspector */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Disc size={16} style={{ color: 'var(--purple)' }} />
            <span>Standalone Vdev Label Inspector (zdb -lu)</span>
          </h3>
        </div>
        <p style={{ marginTop: 0, color: 'var(--text-secondary)', fontSize: 13 }}>
          Read all 4 vdev labels (L0–L3), packed config nvlists, and all 128 uberblock slots
          directly from a vdev image file or device without importing a pool.
        </p>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            if (labelPath.trim()) {
              navigate(`/labels?path=${encodeURIComponent(labelPath.trim())}`);
            }
          }}
          style={{ display: 'flex', flexDirection: 'column', gap: 10 }}
        >
          <div>
            <div className="metric-label">Vdev Image or Device Path</div>
            <input
              className="input"
              placeholder={
                poolsQuery.data?.image_dirs[0]
                  ? `${poolsQuery.data.image_dirs[0]}/simple-pool/vdev.zfs`
                  : '/path/to/vdev.img'
              }
              value={labelPath}
              onChange={(e) => setLabelPath(e.target.value)}
              required
            />
          </div>
          <div>
            <button type="submit" className="btn">
              <Disc size={14} />
              <span>Inspect Labels</span>
            </button>
          </div>
        </form>
      </div>
    </>
  );
}
