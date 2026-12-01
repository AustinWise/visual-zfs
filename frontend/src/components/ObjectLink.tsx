import { Link } from 'react-router-dom';
import { FileCode2, FolderTree } from 'lucide-react';

interface ObjectLinkProps {
  pool: string;
  objsetId: string;
  objId: string;
  label?: string;
  zeroText?: string;
  maxWidth?: number | string;
}

export function ObjectLink({
  pool,
  objsetId,
  objId,
  label,
  zeroText,
  maxWidth,
}: ObjectLinkProps) {
  if (objId === '0' && zeroText !== undefined) {
    return (
      <span className="mono" style={{ color: 'var(--text-muted)' }}>
        {zeroText}
      </span>
    );
  }

  const displayLabel = label ?? `obj ${objId}`;
  const tooltip = label
    ? `${label} — Inspect object ${objId} in objset ${objsetId}`
    : `Inspect object ${objId} in objset ${objsetId}`;

  return (
    <Link
      to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(objsetId)}/objects/${encodeURIComponent(objId)}`}
      className="obj-pill"
      style={maxWidth !== undefined ? { maxWidth } : undefined}
      title={tooltip}
    >
      <FileCode2 size={11} />
      <span className="obj-pill-label">{displayLabel}</span>
    </Link>
  );
}

interface ObjsetLinkProps {
  pool: string;
  objsetId: string;
  label?: string;
  maxWidth?: number | string;
}

export function ObjsetLink({ pool, objsetId, label, maxWidth }: ObjsetLinkProps) {
  const displayLabel = label ?? (objsetId === '0' ? 'MOS (objset 0)' : `objset ${objsetId}`);
  const tooltip = label
    ? `${label} — Browse objset ${objsetId}`
    : `Browse objset ${objsetId}`;

  return (
    <Link
      to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(objsetId)}`}
      className="obj-pill obj-pill-purple"
      style={maxWidth !== undefined ? { maxWidth } : undefined}
      title={tooltip}
    >
      <FolderTree size={11} />
      <span className="obj-pill-label">{displayLabel}</span>
    </Link>
  );
}
