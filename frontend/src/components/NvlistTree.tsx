import { useState } from 'react';
import { ChevronDown, ChevronRight, Search } from 'lucide-react';

interface NvlistTreeProps {
  data: unknown;
  title?: string;
  defaultExpandDepth?: number;
}

function isDecimalUint64(val: string): boolean {
  return /^\d{1,20}$/.test(val);
}

function toHexIfLargeGuid(key: string, val: string): string | null {
  if (!isDecimalUint64(val)) return null;
  if (key.includes('guid') || key === 'hostid') {
    try {
      return `0x${BigInt(val).toString(16)}`;
    } catch {
      return null;
    }
  }
  return null;
}

function matchesSearch(key: string, val: unknown, q: string): boolean {
  if (!q) return true;
  const lower = q.toLowerCase();
  if (key.toLowerCase().includes(lower)) return true;
  if (val === null || val === undefined) return false;
  if (typeof val !== 'object') {
    return String(val).toLowerCase().includes(lower);
  }
  if (Array.isArray(val)) {
    return val.some((item, idx) => matchesSearch(`[${idx}]`, item, lower));
  }
  return Object.entries(val as Record<string, unknown>).some(([k, v]) =>
    matchesSearch(k, v, lower)
  );
}

interface TreeNodeProps {
  name: string;
  value: unknown;
  depth: number;
  defaultExpandDepth: number;
  search: string;
}

function TreeNode({ name, value, depth, defaultExpandDepth, search }: TreeNodeProps) {
  const [expanded, setExpanded] = useState(depth < defaultExpandDepth);
  const forceOpen = search.length > 0;
  const isOpen = forceOpen || expanded;

  if (!matchesSearch(name, value, search)) {
    return null;
  }

  if (value !== null && typeof value === 'object') {
    const isArr = Array.isArray(value);
    const entries: [string, unknown][] = isArr
      ? (value as unknown[]).map((v, i) => [`[${i}]`, v])
      : Object.entries(value as Record<string, unknown>);

    return (
      <div>
        <div
          className="nv-row"
          style={{ cursor: 'pointer', paddingLeft: depth * 16 + 4 }}
          onClick={() => setExpanded((e) => !e)}
        >
          {isOpen ? (
            <ChevronDown size={13} style={{ color: 'var(--text-muted)', flexShrink: 0 }} />
          ) : (
            <ChevronRight size={13} style={{ color: 'var(--text-muted)', flexShrink: 0 }} />
          )}
          <span className="nv-key">{name}</span>
          <span style={{ color: 'var(--text-muted)', fontSize: 11 }}>
            {isArr ? `nvlist[${entries.length}]` : `{${entries.length}}`}
          </span>
        </div>
        {isOpen && (
          <div>
            {entries.map(([k, v]) => (
              <TreeNode
                key={k}
                name={k}
                value={v}
                depth={depth + 1}
                defaultExpandDepth={defaultExpandDepth}
                search={search}
              />
            ))}
          </div>
        )}
      </div>
    );
  }

  let rendered: React.ReactNode;
  if (value === null || value === undefined) {
    rendered = <span className="nv-null">null</span>;
  } else if (typeof value === 'boolean') {
    rendered = <span className="nv-bool">{String(value)}</span>;
  } else if (typeof value === 'number') {
    rendered = <span className="nv-num">{value}</span>;
  } else if (typeof value === 'string') {
    const hex = toHexIfLargeGuid(name, value);
    rendered = (
      <span>
        <span className={isDecimalUint64(value) ? 'nv-num' : 'nv-str'}>
          {isDecimalUint64(value) ? value : `'${value}'`}
        </span>
        {hex && (
          <span style={{ color: 'var(--text-muted)', marginLeft: 8, fontSize: 11 }}>
            ({hex})
          </span>
        )}
      </span>
    );
  } else {
    rendered = <span>{String(value)}</span>;
  }

  return (
    <div className="nv-row" style={{ paddingLeft: depth * 16 + 21 }}>
      <span className="nv-key">{name}:</span>
      {rendered}
    </div>
  );
}

export function NvlistTree({ data, title, defaultExpandDepth = 3 }: NvlistTreeProps) {
  const [search, setSearch] = useState('');
  const [expandDepth, setExpandDepth] = useState(defaultExpandDepth);
  const [resetKey, setResetKey] = useState(0);

  if (!data || typeof data !== 'object') {
    return <div className="empty-state">No nvlist data available.</div>;
  }

  const entries = Object.entries(data as Record<string, unknown>);

  return (
    <div>
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: 10,
          marginBottom: 10,
          flexWrap: 'wrap',
        }}
      >
        {title ? <div style={{ fontWeight: 600, fontSize: 13 }}>{title}</div> : <div />}
        <div style={{ display: 'flex', alignItems: 'center', gap: 6 }}>
          <div style={{ position: 'relative', width: 220 }}>
            <Search
              size={13}
              style={{
                position: 'absolute',
                left: 9,
                top: '50%',
                transform: 'translateY(-50%)',
                color: 'var(--text-muted)',
              }}
            />
            <input
              className="input"
              placeholder="Filter keys or values…"
              value={search}
              onChange={(e) => setSearch(e.target.value)}
              style={{ paddingLeft: 28, paddingTop: 4, paddingBottom: 4, fontSize: 12 }}
            />
          </div>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => {
              setExpandDepth(99);
              setResetKey((k) => k + 1);
            }}
          >
            Expand All
          </button>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => {
              setExpandDepth(0);
              setResetKey((k) => k + 1);
            }}
          >
            Collapse
          </button>
        </div>
      </div>

      <div
        key={resetKey}
        className="nv-tree"
        style={{
          background: 'var(--bg-canvas)',
          border: '1px solid var(--border)',
          borderRadius: 8,
          padding: '10px 8px',
          maxHeight: 540,
          overflowY: 'auto',
        }}
      >
        {entries.map(([k, v]) => (
          <TreeNode
            key={k}
            name={k}
            value={v}
            depth={0}
            defaultExpandDepth={expandDepth}
            search={search}
          />
        ))}
      </div>
    </div>
  );
}
