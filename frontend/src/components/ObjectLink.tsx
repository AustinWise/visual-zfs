import { Link } from 'react-router-dom';
import { FileCode2, FolderTree } from 'lucide-react';

interface ObjectLinkProps {
  pool: string;
  objsetId: string;
  objId: string;
  label?: string;
  zeroText?: string;
}

export function ObjectLink({ pool, objsetId, objId, label, zeroText }: ObjectLinkProps) {
  if (objId === '0' && zeroText !== undefined) {
    return (
      <span className="mono" style={{ color: 'var(--text-muted)' }}>
        {zeroText}
      </span>
    );
  }

  return (
    <Link
      to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(objsetId)}/objects/${encodeURIComponent(objId)}`}
      className="obj-pill"
      title={`Inspect object ${objId} in objset ${objsetId}`}
    >
      <FileCode2 size={11} />
      <span>{label ?? `obj ${objId}`}</span>
    </Link>
  );
}

interface ObjsetLinkProps {
  pool: string;
  objsetId: string;
  label?: string;
}

export function ObjsetLink({ pool, objsetId, label }: ObjsetLinkProps) {
  return (
    <Link
      to={`/pools/${encodeURIComponent(pool)}/objsets/${encodeURIComponent(objsetId)}`}
      className="obj-pill obj-pill-purple"
      title={`Browse objset ${objsetId}`}
    >
      <FolderTree size={11} />
      <span>{label ?? (objsetId === '0' ? 'MOS (objset 0)' : `objset ${objsetId}`)}</span>
    </Link>
  );
}
