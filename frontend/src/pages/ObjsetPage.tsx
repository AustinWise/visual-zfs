import { useEffect, useState } from 'react';
import { Link, useNavigate, useParams, useSearchParams } from 'react-router-dom';
import {
  ArrowRight,
  ChevronLeft,
  ChevronRight,
  Cpu,
  FileSearch,
  Filter,
  FolderTree,
  Search,
} from 'lucide-react';
import {
  formatBytes,
  useObjsetObjects,
  useResolvePath,
} from '../api/client';
import type { DnodeSummary } from '../api/types';
import { BlkptrCard } from '../components/BlkptrCard';
import { ObjectLink } from '../components/ObjectLink';

const MOS_QUICK_FILTERS = [
  'DSL directory',
  'DSL dataset',
  'zap',
  'SPA space map',
  'bpobj',
  'object directory',
];

const ZPL_QUICK_FILTERS = [
  'ZFS directory',
  'ZFS plain file',
  'ZFS master node',
  'SA',
];

function ObjectRow({
  pool,
  objsetId,
  obj,
}: {
  pool: string;
  objsetId: string;
  obj: DnodeSummary;
}) {
  return (
    <tr className={obj.is_special ? 'row-active' : ''}>
      <td className="mono" style={{ fontWeight: 700 }}>
        <ObjectLink
          pool={pool}
          objsetId={objsetId}
          objId={obj.display_id}
          label={obj.display_id}
        />
      </td>
      <td className="mono">{obj.indirection}</td>
      <td className="mono">{formatBytes(obj.metadata_block_size)}</td>
      <td className="mono">{formatBytes(obj.data_block_size)}</td>
      <td className="mono">{formatBytes(obj.dsize)}</td>
      <td className="mono">{obj.dnode_size}</td>
      <td className="mono">{formatBytes(obj.lsize)}</td>
      <td className="mono">{obj.percent_full.toFixed(2)}%</td>
      <td>
        <span className={`badge ${obj.is_metadata ? 'badge-purple' : 'badge-info'}`}>
          {obj.type_name}
        </span>
      </td>
      <td className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
        {obj.bonus_type_id !== 0 ? `${obj.bonus_type_name} (${obj.bonus_size}B)` : '—'}
      </td>
      <td className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
        {obj.max_birth_txg !== '0' ? obj.max_birth_txg : '—'}
      </td>
    </tr>
  );
}

export function ObjsetPage() {
  const { pool, objsetId } = useParams<{ pool: string; objsetId: string }>();
  const navigate = useNavigate();
  const [searchParams, setSearchParams] = useSearchParams();

  const urlAfter = searchParams.get('after') ?? undefined;
  const urlType = searchParams.get('type') ?? '';
  const urlLimit = Number(searchParams.get('limit') ?? '50') || 50;

  const [typeInput, setTypeInput] = useState(urlType);
  const [jumpObjId, setJumpObjId] = useState('');
  const [cursorHistory, setCursorHistory] = useState<(string | undefined)[]>([]);
  const [showRootBp, setShowRootBp] = useState(false);

  // POSIX Path Lookup state (zdb -O)
  const [pathInput, setPathInput] = useState('');
  const [submittedPath, setSubmittedPath] = useState<string | undefined>(undefined);

  // Reset pagination & path state when switching objsets
  useEffect(() => {
    setTypeInput(urlType);
    setCursorHistory([]);
    setPathInput('');
    setSubmittedPath(undefined);
    setShowRootBp(false);
  }, [pool, objsetId]);

  const objectsQuery = useObjsetObjects(pool, objsetId, {
    after: urlAfter,
    limit: urlLimit,
    type: urlType || undefined,
  });

  const resolveQuery = useResolvePath(pool, objsetId, submittedPath);

  if (objectsQuery.isLoading) {
    return (
      <div className="card empty-state">
        Loading objects in objset {objsetId} of pool {pool}…
      </div>
    );
  }

  if (objectsQuery.error) {
    return (
      <div className="error-banner" style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 12, flexWrap: 'wrap' }}>
        <span>
          Failed to load objset {objsetId}: {(objectsQuery.error as Error).message}
        </span>
        {pool && objsetId && objsetId !== '0' && (
          <ObjectLink
            pool={pool}
            objsetId="0"
            objId={objsetId}
            label={`Inspect MOS dnode #${objsetId}`}
          />
        )}
      </div>
    );
  }

  const data = objectsQuery.data;
  if (!data || !pool || objsetId === undefined) return null;
  const os = data.objset;

  const updateParams = (next: { after?: string; type?: string; limit?: number }) => {
    const params = new URLSearchParams();
    if (next.after) params.set('after', next.after);
    if (next.type && next.type.trim()) params.set('type', next.type.trim());
    if (next.limit && next.limit !== 50) params.set('limit', String(next.limit));
    setSearchParams(params);
  };

  const handleApplyFilter = (nextType: string) => {
    setTypeInput(nextType);
    setCursorHistory([]);
    updateParams({ after: undefined, type: nextType, limit: urlLimit });
  };

  const handleNextPage = () => {
    if (!data.next_cursor) return;
    setCursorHistory((prev) => [...prev, urlAfter]);
    updateParams({ after: data.next_cursor, type: urlType, limit: urlLimit });
  };

  const handlePrevPage = () => {
    if (cursorHistory.length > 0) {
      const prevCursor = cursorHistory[cursorHistory.length - 1];
      setCursorHistory((prev) => prev.slice(0, -1));
      updateParams({ after: prevCursor, type: urlType, limit: urlLimit });
    } else {
      updateParams({ after: undefined, type: urlType, limit: urlLimit });
    }
  };

  const handleFirstPage = () => {
    setCursorHistory([]);
    updateParams({ after: undefined, type: urlType, limit: urlLimit });
  };

  const quickFilters = os.is_mos
    ? MOS_QUICK_FILTERS
    : os.objset_type === 'ZPL'
      ? ZPL_QUICK_FILTERS
      : [];

  return (
    <>
      {/* Breadcrumb */}
      <div className="breadcrumb mono">
        <Link to={`/pools/${encodeURIComponent(pool)}`}>{pool}</Link>
        <span>/</span>
        <Link to={`/pools/${encodeURIComponent(pool)}/datasets`}>datasets</Link>
        <span>/</span>
        <span style={{ color: 'var(--text-primary)' }}>
          {os.name} (objset {os.id})
        </span>
      </div>

      {/* Header */}
      <div className="page-header">
        <div>
          <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
            {os.is_mos ? (
              <Cpu size={20} style={{ color: 'var(--success)' }} />
            ) : (
              <FolderTree size={20} style={{ color: 'var(--accent)' }} />
            )}
            <h2 className="mono">{os.name}</h2>
            <span className="badge badge-info">{os.objset_type}</span>
            <span className="badge badge-neutral">ID {os.id}</span>
            {os.is_snapshot && <span className="badge badge-warning">SNAPSHOT</span>}
            {os.encrypted && <span className="badge badge-danger">ENCRYPTED</span>}
            {os.inconsistent && <span className="badge badge-warning">INCONSISTENT</span>}
          </div>
          <p className="page-subtitle mono">
            cr_txg {os.creation_txg} · {formatBytes(os.referenced_bytes)} referenced ·{' '}
            {os.used_objects} objects
          </p>
        </div>

        <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', alignItems: 'center' }}>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => setShowRootBp((v) => !v)}
          >
            {showRootBp ? 'Hide Root Blkptr' : 'Show Root Blkptr'}
          </button>
          {!os.is_mos && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={os.id}
              label={`MOS dsl_dataset #${os.id}`}
            />
          )}
          {!os.is_mos && os.dir_obj && (
            <ObjectLink
              pool={pool}
              objsetId="0"
              objId={os.dir_obj}
              label={`MOS dsl_dir #${os.dir_obj}`}
            />
          )}
        </div>
      </div>

      {/* Quick Jump Landmarks */}
      <div
        className="card"
        style={{
          padding: '12px 16px',
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: 12,
          flexWrap: 'wrap',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          <span className="metric-label" style={{ margin: 0 }}>
            Key Objects:
          </span>
          <ObjectLink pool={pool} objsetId={os.id} objId="0" label="Meta Dnode #0" />
          {os.is_mos && (
            <>
              <ObjectLink pool={pool} objsetId="0" objId="1" label="Object Directory #1" />
              {os.mos_root_dir_obj && os.mos_root_dir_obj !== '0' && (
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={os.mos_root_dir_obj}
                  label={`Root dsl_dir #${os.mos_root_dir_obj}`}
                />
              )}
              {os.mos_dir_obj && os.mos_dir_obj !== '0' && (
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={os.mos_dir_obj}
                  label={`$MOS #${os.mos_dir_obj}`}
                />
              )}
              {os.free_dir_obj && os.free_dir_obj !== '0' && (
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={os.free_dir_obj}
                  label={`$FREE #${os.free_dir_obj}`}
                />
              )}
              {os.origin_snap_obj && os.origin_snap_obj !== '0' && (
                <ObjectLink
                  pool={pool}
                  objsetId="0"
                  objId={os.origin_snap_obj}
                  label={`$ORIGIN snap #${os.origin_snap_obj}`}
                />
              )}
            </>
          )}
          {!os.is_mos && os.objset_type === 'ZPL' && (
            <>
              <ObjectLink pool={pool} objsetId={os.id} objId="1" label="ZFS Master Node #1" />
              {os.root_znode_obj && (
                <ObjectLink
                  pool={pool}
                  objsetId={os.id}
                  objId={os.root_znode_obj}
                  label={`Root Dir Znode #${os.root_znode_obj}`}
                />
              )}
            </>
          )}
        </div>

        {/* Direct Object ID Jump */}
        <form
          onSubmit={(e) => {
            e.preventDefault();
            if (jumpObjId.trim()) {
              navigate(
                `/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(os.id)}/objects/${encodeURIComponent(jumpObjId.trim())}`
              );
            }
          }}
          style={{ display: 'flex', gap: 6, alignItems: 'center' }}
        >
          <input
            className="input"
            placeholder="Jump to obj ID (e.g. 34, -1)…"
            value={jumpObjId}
            onChange={(e) => setJumpObjId(e.target.value)}
            style={{ width: 200, padding: '5px 8px', fontSize: 12 }}
          />
          <button type="submit" className="btn btn-sm">
            Go
          </button>
        </form>
      </div>

      {/* Optional Root Blkptr Card */}
      {showRootBp && (
        <div className="card">
          <BlkptrCard
            bp={os.rootbp}
            poolName={pool}
            title={`Objset ${os.id} Root Block Pointer (os_rootbp)`}
          />
        </div>
      )}

      {/* POSIX Path Lookup Bar (zdb -O) for ZPL datasets */}
      {os.objset_type === 'ZPL' && !os.encrypted && (
        <div className="card">
          <div className="card-header" style={{ marginBottom: 10 }}>
            <h3 className="card-title">
              <FileSearch size={16} style={{ color: 'var(--accent)' }} />
              <span>POSIX Path Resolver (zdb -O)</span>
            </h3>
            <span className="mono" style={{ fontSize: 11.5, color: 'var(--text-muted)' }}>
              Walks MASTER_NODE ROOT -&gt; ZAP directory entries
            </span>
          </div>

          <form
            onSubmit={(e) => {
              e.preventDefault();
              const trimmed = pathInput.trim();
              setSubmittedPath(trimmed.length > 0 ? trimmed : '/');
            }}
            style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap' }}
          >
            <input
              className="input"
              placeholder="Enter POSIX path inside dataset (e.g. /sub.txt, test-dir/1.txt, /)…"
              value={pathInput}
              onChange={(e) => setPathInput(e.target.value)}
              style={{ flex: 1, minWidth: 260 }}
            />
            <button type="submit" className="btn btn-primary">
              <Search size={14} />
              <span>Resolve Path</span>
            </button>
            <button
              type="button"
              className="btn"
              onClick={() => {
                setPathInput('/');
                setSubmittedPath('/');
              }}
            >
              Root (/)
            </button>
          </form>

          {resolveQuery.isFetching && (
            <div style={{ marginTop: 10, fontSize: 12.5, color: 'var(--text-muted)' }}>
              Resolving {submittedPath}…
            </div>
          )}

          {resolveQuery.error && (
            <div className="error-banner" style={{ marginTop: 10 }}>
              {(resolveQuery.error as Error).message}
            </div>
          )}

          {resolveQuery.data && (
            <div
              style={{
                marginTop: 12,
                padding: 12,
                borderRadius: 8,
                background: 'var(--bg-elevated)',
                border: '1px solid var(--border-strong)',
                display: 'flex',
                flexDirection: 'column',
                gap: 10,
              }}
            >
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
                  <span className="badge badge-success">RESOLVED</span>
                  <span className="mono" style={{ fontWeight: 700 }}>
                    {resolveQuery.data.normalized_path}
                  </span>
                  <span style={{ color: 'var(--text-muted)' }}>→</span>
                  <ObjectLink
                    pool={pool}
                    objsetId={os.id}
                    objId={resolveQuery.data.object_id}
                    label={`znode #${resolveQuery.data.object_id}`}
                  />
                  <span className="badge badge-info">
                    {resolveQuery.data.object.type_name}
                  </span>
                  <span className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
                    lsize {formatBytes(resolveQuery.data.object.lsize)} · dsize{' '}
                    {formatBytes(resolveQuery.data.object.dsize)} · lvl{' '}
                    {resolveQuery.data.object.indirection}
                  </span>
                </div>

                <Link
                  to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(os.id)}/objects/${encodeURIComponent(resolveQuery.data.object_id)}`}
                  className="btn btn-primary btn-sm"
                  style={{ textDecoration: 'none' }}
                >
                  <span>Inspect Dnode</span>
                  <ArrowRight size={13} />
                </Link>
              </div>

              {/* Traversal steps */}
              <div
                style={{
                  display: 'flex',
                  alignItems: 'center',
                  gap: 6,
                  flexWrap: 'wrap',
                  fontSize: 12,
                }}
              >
                <span style={{ color: 'var(--text-muted)' }}>Traversal:</span>
                {resolveQuery.data.steps.map((step, idx) => (
                  <span
                    key={`${step.object_id}-${idx}`}
                    style={{ display: 'inline-flex', alignItems: 'center', gap: 6 }}
                  >
                    {idx > 0 && <span style={{ color: 'var(--text-muted)' }}>→</span>}
                    <ObjectLink
                      pool={pool}
                      objsetId={os.id}
                      objId={step.object_id}
                      label={`${step.name} (#${step.object_id})`}
                    />
                  </span>
                ))}
              </div>
            </div>
          )}
        </div>
      )}

      {/* Paginated, Type-Filterable Object Table */}
      <div className="card">
        <div className="card-header" style={{ flexWrap: 'wrap' }}>
          <h3 className="card-title">
            <Filter size={16} style={{ color: 'var(--accent)' }} />
            <span>
              Objects (zdb -ddd) — {os.used_objects} total
            </span>
          </h3>

          <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
            <form
              onSubmit={(e) => {
                e.preventDefault();
                handleApplyFilter(typeInput);
              }}
              style={{ display: 'flex', gap: 6 }}
            >
              <input
                className="input"
                placeholder="Filter by DMU type…"
                value={typeInput}
                onChange={(e) => setTypeInput(e.target.value)}
                style={{ width: 200, padding: '5px 8px', fontSize: 12 }}
              />
              <button type="submit" className="btn btn-sm">
                Filter
              </button>
              {urlType && (
                <button
                  type="button"
                  className="btn btn-sm"
                  onClick={() => handleApplyFilter('')}
                >
                  Clear
                </button>
              )}
            </form>

            <select
              className="input"
              value={urlLimit}
              onChange={(e) => {
                const nextLimit = Number(e.target.value) || 50;
                setCursorHistory([]);
                updateParams({ after: undefined, type: urlType, limit: nextLimit });
              }}
              style={{ width: 105, padding: '5px 8px', fontSize: 12 }}
              aria-label="Page size"
            >
              <option value={25}>25 / page</option>
              <option value={50}>50 / page</option>
              <option value={100}>100 / page</option>
              <option value={250}>250 / page</option>
            </select>
          </div>
        </div>

        {/* Quick type filter chips */}
        {quickFilters.length > 0 && (
          <div style={{ display: 'flex', gap: 6, flexWrap: 'wrap', marginBottom: 12 }}>
            <button
              type="button"
              className={`tab-btn ${!urlType ? 'active' : ''}`}
              style={{ padding: '3px 9px', fontSize: 11.5 }}
              onClick={() => handleApplyFilter('')}
            >
              All Types
            </button>
            {quickFilters.map((qf) => (
              <button
                key={qf}
                type="button"
                className={`tab-btn ${urlType.toLowerCase() === qf.toLowerCase() ? 'active' : ''}`}
                style={{ padding: '3px 9px', fontSize: 11.5 }}
                onClick={() => handleApplyFilter(qf)}
              >
                {qf}
              </button>
            ))}
          </div>
        )}

        <div className="table-wrap">
          <table>
            <thead>
              <tr>
                <th>Object</th>
                <th>lvl</th>
                <th>iblk</th>
                <th>dblk</th>
                <th>dsize</th>
                <th>dnsize</th>
                <th>lsize</th>
                <th>%full</th>
                <th>Type</th>
                <th>Bonus</th>
                <th>Birth TXG</th>
              </tr>
            </thead>
            <tbody>
              {data.special_objects.map((sp) => (
                <ObjectRow key={`sp-${sp.id}`} pool={pool} objsetId={os.id} obj={sp} />
              ))}
              {data.objects.map((obj) => (
                <ObjectRow key={obj.id} pool={pool} objsetId={os.id} obj={obj} />
              ))}
              {data.special_objects.length === 0 && data.objects.length === 0 && (
                <tr>
                  <td colSpan={11} className="empty-state">
                    {urlType
                      ? `No objects matching type "${urlType}" in this page.`
                      : 'No objects found in this objset.'}
                  </td>
                </tr>
              )}
            </tbody>
          </table>
        </div>

        {/* Cursor pagination footer */}
        <div
          style={{
            display: 'flex',
            alignItems: 'center',
            justifyContent: 'space-between',
            marginTop: 12,
            gap: 10,
            flexWrap: 'wrap',
          }}
        >
          <div className="mono" style={{ fontSize: 12, color: 'var(--text-secondary)' }}>
            Showing {data.special_objects.length > 0 ? `${data.special_objects.length} special + ` : ''}
            {data.objects.length} object{data.objects.length === 1 ? '' : 's'}
            {urlAfter ? ` (after obj ${urlAfter})` : ' (page 1)'}
            {data.type_filter ? ` · filter="${data.type_filter}"` : ''}
          </div>

          <div style={{ display: 'flex', gap: 6 }}>
            <button
              type="button"
              className="btn btn-sm"
              disabled={!urlAfter}
              onClick={handleFirstPage}
            >
              First
            </button>
            <button
              type="button"
              className="btn btn-sm"
              disabled={!urlAfter}
              onClick={handlePrevPage}
            >
              <ChevronLeft size={13} />
              <span>Prev</span>
            </button>
            <button
              type="button"
              className="btn btn-sm"
              disabled={!data.has_more || !data.next_cursor}
              onClick={handleNextPage}
            >
              <span>Next</span>
              <ChevronRight size={13} />
            </button>
          </div>
        </div>
      </div>
    </>
  );
}
