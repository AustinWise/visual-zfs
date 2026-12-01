import { useState } from 'react';
import { Link, NavLink, Outlet, useNavigate, useParams } from 'react-router-dom';
import {
  Binary,
  Database,
  Disc,
  FolderOpen,
  FolderTree,
  Grid2x2,
  HardDrive,
  Layers,
  Network,
  RefreshCw,
  Tag,
  X,
} from 'lucide-react';
import { useClosePool, useOpenPool, usePools } from '../api/client';
import { DatasetSidebarTree } from './DatasetSidebarTree';

export function AppLayout() {
  const { pool } = useParams<{ pool?: string }>();
  const navigate = useNavigate();
  const [searchDir, setSearchDir] = useState('');
  const [cachefile, setCachefile] = useState('');
  const [showSourceForm, setShowSourceForm] = useState(false);

  const poolsQuery = usePools(searchDir || undefined, cachefile || undefined);
  const openPool = useOpenPool();
  const closePool = useClosePool();

  const handleSelectPool = async (
    name: string,
    poolSearchDir: string | null,
    poolCachefile: string | null
  ) => {
    try {
      await openPool.mutateAsync({
        name,
        search_dir: poolSearchDir ?? undefined,
        cachefile: poolCachefile ?? undefined,
      });
      navigate(`/pools/${encodeURIComponent(name)}`);
    } catch {
      navigate(`/pools/${encodeURIComponent(name)}`);
    }
  };

  const handleClosePool = async (e: React.MouseEvent, name: string) => {
    e.stopPropagation();
    await closePool.mutateAsync(name);
    if (pool === name) {
      navigate('/');
    }
  };

  return (
    <div className="app-shell">
      <aside className="sidebar">
        <Link to="/" className="brand" style={{ textDecoration: 'none' }}>
          <div className="brand-icon">
            <Database size={18} />
          </div>
          <div>
            <h1>Visual ZFS</h1>
            <span>Low-Level Pool Explorer</span>
          </div>
        </Link>

        {/* Pool Switcher */}
        <div>
          <div className="sidebar-section-title">
            <span>Pools</span>
            <div style={{ display: 'flex', gap: 4 }}>
              <button
                type="button"
                className="btn btn-sm"
                title="Configure image dir / cachefile"
                onClick={() => setShowSourceForm((v) => !v)}
                style={{ padding: '2px 6px' }}
              >
                <FolderOpen size={12} />
              </button>
              <button
                type="button"
                className="btn btn-sm"
                title="Refresh discovered pools"
                onClick={() => poolsQuery.refetch()}
                style={{ padding: '2px 6px' }}
              >
                <RefreshCw size={12} />
              </button>
            </div>
          </div>

          {showSourceForm && (
            <div
              style={{
                display: 'flex',
                flexDirection: 'column',
                gap: 6,
                marginBottom: 10,
                padding: 8,
                borderRadius: 7,
                background: 'var(--bg-elevated)',
                border: '1px solid var(--border)',
              }}
            >
              <input
                className="input"
                placeholder="Image dir (zdb -e -p)"
                value={searchDir}
                onChange={(e) => setSearchDir(e.target.value)}
                style={{ fontSize: 11, padding: '5px 8px' }}
              />
              <input
                className="input"
                placeholder="Cachefile (e.g. /etc/zfs/zpool.cache)"
                value={cachefile}
                onChange={(e) => setCachefile(e.target.value)}
                style={{ fontSize: 11, padding: '5px 8px' }}
              />
            </div>
          )}

          {poolsQuery.isLoading && (
            <div style={{ color: 'var(--text-muted)', fontSize: 12, padding: '4px 2px' }}>
              Scanning pools…
            </div>
          )}

          {poolsQuery.error && (
            <div className="error-banner" style={{ padding: '8px 10px', fontSize: 12 }}>
              {(poolsQuery.error as Error).message}
            </div>
          )}

          <div className="nav-list">
            {poolsQuery.data?.pools.map((p) => {
              const isSelected = pool === p.name;
              return (
                <button
                  key={p.name}
                  type="button"
                  className={`pool-item ${isSelected ? 'active' : ''}`}
                  onClick={() => handleSelectPool(p.name, p.search_dir, p.cachefile)}
                >
                  <div style={{ display: 'flex', alignItems: 'center', gap: 8, minWidth: 0 }}>
                    <HardDrive size={14} style={{ flexShrink: 0, color: 'var(--accent)' }} />
                    <div style={{ minWidth: 0 }}>
                      <div
                        className="mono"
                        style={{
                          fontSize: 13,
                          fontWeight: 600,
                          overflow: 'hidden',
                          textOverflow: 'ellipsis',
                        }}
                      >
                        {p.name}
                      </div>
                      <div style={{ fontSize: 11, color: 'var(--text-muted)' }}>
                        TXG {p.txg ?? '—'} · {p.state_name}
                      </div>
                    </div>
                  </div>
                  <div style={{ display: 'flex', alignItems: 'center', gap: 4 }}>
                    {p.is_open && (
                      <span
                        title="Close open pool session"
                        onClick={(e) => handleClosePool(e, p.name)}
                        style={{
                          padding: 2,
                          borderRadius: 4,
                          color: 'var(--text-muted)',
                          display: 'inline-flex',
                        }}
                      >
                        <X size={13} />
                      </span>
                    )}
                  </div>
                </button>
              );
            })}
            {poolsQuery.data && poolsQuery.data.pools.length === 0 && (
              <div style={{ color: 'var(--text-muted)', fontSize: 12, padding: '4px 2px' }}>
                No pools discovered yet.
              </div>
            )}
          </div>
        </div>

        {/* Active Pool Navigation */}
        {pool && (
          <div>
            <div className="sidebar-section-title">
              <span>Pool: {pool}</span>
            </div>
            <nav className="nav-list">
              <NavLink
                to={`/pools/${encodeURIComponent(pool)}`}
                end
                className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
              >
                <Layers size={15} />
                <span>Overview &amp; Uberblock</span>
              </NavLink>
              <NavLink
                to={`/pools/${encodeURIComponent(pool)}/vdevs`}
                className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
              >
                <Network size={15} />
                <span>Vdev Topology &amp; Config</span>
              </NavLink>
              <NavLink
                to={`/pools/${encodeURIComponent(pool)}/labels`}
                className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
              >
                <Tag size={15} />
                <span>Labels &amp; Uberblock Ring</span>
              </NavLink>
              <NavLink
                to={`/pools/${encodeURIComponent(pool)}/datasets`}
                className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
              >
                <FolderTree size={15} />
                <span>Datasets &amp; Features</span>
              </NavLink>
              <NavLink
                to={`/pools/${encodeURIComponent(pool)}/blocks`}
                className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
              >
                <Binary size={15} />
                <span>Block Inspector (zdb -R)</span>
              </NavLink>
              <NavLink
                to={`/pools/${encodeURIComponent(pool)}/metaslabs`}
                className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
              >
                <Grid2x2 size={15} />
                <span>Metaslabs &amp; Space Maps</span>
              </NavLink>
            </nav>
          </div>
        )}

        {/* Dataset & Snapshot Tree Sidebar */}
        {pool && <DatasetSidebarTree pool={pool} />}

        {/* Standalone Tools */}
        <div>
          <div className="sidebar-section-title">
            <span>Standalone Tools</span>
          </div>
          <nav className="nav-list">
            <NavLink
              to="/labels"
              className={({ isActive }) => `nav-item ${isActive ? 'active' : ''}`}
            >
              <Disc size={15} />
              <span>Label Inspector (zdb -l)</span>
            </NavLink>
          </nav>
        </div>

        <div
          style={{
            marginTop: 'auto',
            paddingTop: 12,
            borderTop: '1px solid var(--border)',
            fontSize: 11,
            color: 'var(--text-muted)',
          }}
        >
          <div>Mode: Strictly Read-Only (SPA_MODE_READ)</div>
          {poolsQuery.data?.image_dirs.length ? (
            <div className="mono" style={{ marginTop: 4, wordBreak: 'break-all' }}>
              Dirs: {poolsQuery.data.image_dirs.join(', ')}
            </div>
          ) : null}
        </div>
      </aside>

      <main className="main-content">
        <Outlet />
      </main>
    </div>
  );
}
