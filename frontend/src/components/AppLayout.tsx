import { Link, NavLink, Outlet, useNavigate, useParams } from 'react-router-dom';
import {
  Binary,
  Database,
  Disc,
  FolderTree,
  Grid2x2,
  HardDrive,
  Layers,
  Network,
  Tag,
} from 'lucide-react';
import { usePools } from '../api/client';
import { DatasetSidebarTree } from './DatasetSidebarTree';

export function AppLayout() {
  const { pool } = useParams<{ pool?: string }>();
  const navigate = useNavigate();

  const poolsQuery = usePools();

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
          </div>

          {poolsQuery.isLoading && (
            <div style={{ color: 'var(--text-muted)', fontSize: 12, padding: '4px 2px' }}>
              Loading pools…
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
                  onClick={() => navigate(`/pools/${encodeURIComponent(p.name)}`)}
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
                </button>
              );
            })}
            {poolsQuery.data && poolsQuery.data.pools.length === 0 && (
              <div style={{ color: 'var(--text-muted)', fontSize: 12, padding: '4px 2px' }}>
                No pools loaded.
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
