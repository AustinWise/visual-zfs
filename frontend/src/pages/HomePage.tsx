import { useState } from 'react';
import { useNavigate } from 'react-router-dom';
import { ArrowRight, Database, Disc, FolderOpen, HardDrive } from 'lucide-react';
import { useOpenPool, usePools } from '../api/client';

export function HomePage() {
  const navigate = useNavigate();
  const poolsQuery = usePools();
  const openPool = useOpenPool();

  const [manualName, setManualName] = useState('');
  const [manualDir, setManualDir] = useState('');
  const [manualCache, setManualCache] = useState('');
  const [labelPath, setLabelPath] = useState('');
  const [openError, setOpenError] = useState<string | null>(null);

  const handleOpen = async (
    name: string,
    searchDir?: string | null,
    cachefile?: string | null
  ) => {
    setOpenError(null);
    try {
      await openPool.mutateAsync({
        name,
        search_dir: searchDir || undefined,
        cachefile: cachefile || undefined,
      });
      navigate(`/pools/${encodeURIComponent(name)}`);
    } catch (err) {
      setOpenError((err as Error).message);
    }
  };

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

      {openError && <div className="error-banner">{openError}</div>}

      {/* Discovered Pools */}
      <div className="card">
        <div className="card-header">
          <h3 className="card-title">
            <Database size={16} style={{ color: 'var(--accent)' }} />
            <span>Discovered Pools</span>
          </h3>
          {poolsQuery.data && (
            <span className="badge badge-neutral">
              {poolsQuery.data.pools.length} pool{poolsQuery.data.pools.length === 1 ? '' : 's'}
            </span>
          )}
        </div>

        {poolsQuery.isLoading ? (
          <div className="empty-state">Scanning configured image directories…</div>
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
                        disabled={openPool.isPending}
                        onClick={() => handleOpen(p.name, p.search_dir, p.cachefile)}
                      >
                        <span>{p.is_open ? 'Inspect' : 'Open Read-Only'}</span>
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
            No pools discovered in configured image directories. Use the form below to open a pool by
            name or inspect a vdev image label directly.
          </div>
        )}
      </div>

      {/* Manual Open & Standalone Label Inspector */}
      <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fit, minmax(340px, 1fr))', gap: 16 }}>
        <div className="card">
          <div className="card-header">
            <h3 className="card-title">
              <FolderOpen size={16} style={{ color: 'var(--accent)' }} />
              <span>Open Pool by Name / Source</span>
            </h3>
          </div>
          <form
            onSubmit={(e) => {
              e.preventDefault();
              if (manualName.trim()) {
                handleOpen(manualName.trim(), manualDir.trim(), manualCache.trim());
              }
            }}
            style={{ display: 'flex', flexDirection: 'column', gap: 10 }}
          >
            <div>
              <div className="metric-label">Pool Name</div>
              <input
                className="input"
                placeholder="e.g. test-pool"
                value={manualName}
                onChange={(e) => setManualName(e.target.value)}
                required
              />
            </div>
            <div>
              <div className="metric-label">Image Directory (optional, zdb -e -p)</div>
              <input
                className="input"
                placeholder="/path/to/pool-images"
                value={manualDir}
                onChange={(e) => setManualDir(e.target.value)}
              />
            </div>
            <div>
              <div className="metric-label">Cachefile (optional)</div>
              <input
                className="input"
                placeholder="/etc/zfs/zpool.cache"
                value={manualCache}
                onChange={(e) => setManualCache(e.target.value)}
              />
            </div>
            <div>
              <button type="submit" className="btn btn-primary" disabled={openPool.isPending}>
                <span>Open Pool</span>
                <ArrowRight size={14} />
              </button>
            </div>
          </form>
        </div>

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
      </div>
    </>
  );
}
